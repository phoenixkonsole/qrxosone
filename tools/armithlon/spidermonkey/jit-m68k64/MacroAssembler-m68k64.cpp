/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "jit/m68k64/MacroAssembler-m68k64.h"

#include "mozilla/MathAlgorithms.h"

#include "jit/Bailouts.h"
#include "jit/BaselineFrame.h"
#include "jit/JitFrames.h"
#include "jit/JitRuntime.h"
#include "jit/MacroAssembler.h"
#include "jit/MoveEmitter.h"
#include "util/Memory.h"
#include "vm/JitActivation.h"  // js::jit::JitActivation
#include "vm/JSContext.h"

#include "jit/MacroAssembler-inl.h"

using namespace js;
using namespace js::jit;

namespace enc = js::jit::m68k64enc;
using Ea = enc::Ea;
using Sz = enc::Size;
using AluOp = enc::AluOp;
using ShiftOp = enc::ShiftOp;
using UnOp = enc::UnOp;
using FFmt = enc::FFmt;

static constexpr Register D6 = ScratchReg2;
static constexpr Register D7 = ScratchReg3;

static unsigned SizeBytes(Sz s) { return unsigned(s); }
static uint64_t SizeMask(Sz s) {
  return s == Sz::Q ? UINT64_MAX : (uint64_t(1) << (8 * SizeBytes(s))) - 1;
}

MacroAssembler& MacroAssemblerM68k64::asMasm() { return *static_cast<MacroAssembler*>(this); }
const MacroAssembler& MacroAssemblerM68k64::asMasm() const {
  return *static_cast<const MacroAssembler*>(this);
}

// ===============================================================
// Single operations. Each may clobber D6, D7 and A15, nothing else.

void MacroAssemblerM68k64::loadSized(Sz s, const Ea& src, Register dest, bool signExtend) {
  switch (s) {
    case Sz::Q:
      emit(enc::move(Sz::Q, src, Rq(dest)));  // MOVEA.Q for an address register
      return;
    case Sz::L:
      if (IsAddr(dest)) {
        if (signExtend) {
          emit(enc::move(Sz::L, src, Rq(dest)));  // MOVEA.L sign-extends
        } else {
          emit(enc::move(Sz::L, src, Rq(D6)));
          dfinish(dest);
        }
        return;
      }
      emit(enc::move(Sz::L, src, Rq(dest)));  // clears the upper half
      if (signExtend) {
        emit(enc::ext(Sz::Q, R(dest)));
      }
      return;
    case Sz::W:
    case Sz::B: {
      Register w = dwork(dest);
      emit(enc::move(s, src, Rq(w)));  // keeps the upper bits: extend after
      if (signExtend) {
        emit(enc::ext(Sz::L, R(w), s == Sz::B));  // EXTB.L or EXT.L: an int32
      } else {
        emit(enc::aluImm(AluOp::And, Sz::L, SizeMask(s), Rq(w)));
      }
      dfinish(dest);
      return;
    }
  }
}

void MacroAssemblerM68k64::storeSized(Sz s, Register src, const Ea& dest) {
  if (s == Sz::B && IsAddr(src)) {
    emit(enc::move(Sz::Q, Rq(src), Rq(D7)));
    src = D7;
  }
  emit(enc::move(s, Rq(src), dest));
}

void MacroAssemblerM68k64::storeImmSized(Sz s, uint64_t v, const Ea& dest) {
  v &= SizeMask(s);
  if (v == 0) {
    emit(enc::unary(UnOp::Clr, s, dest));
    return;
  }
  emit(enc::move(s, imm(v), dest));
}

// dest op= src for a data register destination; src is not an immediate.
static bool AluNeedsDataSource(AluOp op, Sz s, const Ea& src) {
  if (op == AluOp::Eor) {
    return src.kind != Ea::DReg;  // EOR Dn,<ea> only
  }
  return src.kind == Ea::AReg && (s == Sz::B || op == AluOp::And || op == AluOp::Or);
}

void MacroAssemblerM68k64::aluReg(AluOp op, Sz s, const Ea& src, Register dest) {
  MOZ_ASSERT(op != AluOp::Cmp, "cmpReg");
  if (src.kind == Ea::Imm) {
    aluImmReg(op, s, src.imm, dest);
    return;
  }
  if (IsAddr(dest) && s == Sz::Q && (op == AluOp::Add || op == AluOp::Sub)) {
    emit(enc::aluAddr(op, Sz::Q, src, R(dest)));  // ADDA.Q, SUBA.Q (no flags)
    return;
  }
  aluFlagsEa(op, s, src, dest);
}

void MacroAssemblerM68k64::aluFlagsEa(AluOp op, Sz s, const Ea& src, Register dest) {
  MOZ_ASSERT(op != AluOp::Cmp, "cmpReg");
  if (src.kind == Ea::Imm) {
    Register w = dwork(dest);
    if (w != dest) {
      emit(enc::move(Sz::Q, Rq(dest), Rq(w)));
    }
    emit(enc::aluImm(op, s, src.imm & SizeMask(s), Rq(w)));
    dfinish(dest);
    return;
  }
  Register w = dwork(dest);
  if (w != dest) {
    emit(enc::move(Sz::Q, Rq(dest), Rq(w)));
  }
  Ea from = src;
  if (AluNeedsDataSource(op, s, src)) {
    emit(enc::move(src.kind == Ea::AReg ? Sz::Q : s, src, Rq(D7)));
    from = Rq(D7);
  }
  if (op == AluOp::Eor) {
    emit(enc::aluToEa(AluOp::Eor, s, from.base, Rq(w)));
  } else {
    emit(enc::alu(op, s, from, R(w)));
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::aluImmReg(AluOp op, Sz s, uint64_t v, Register dest) {
  MOZ_ASSERT(op != AluOp::Cmp, "cmpImm");
  v &= SizeMask(s);
  if (IsAddr(dest) && s == Sz::Q && (op == AluOp::Add || op == AluOp::Sub)) {
    if (v == 0) {
      return;
    }
    int64_t d = op == AluOp::Add ? int64_t(v) : -int64_t(v);
    if (d == int64_t(int32_t(d))) {
      emit(enc::lea(Ea::disp32(R(dest), int32_t(d)), R(dest)));  // LEA (d,An),An
    } else {
      emit(enc::aluAddr(AluOp::Add, Sz::Q, imm(uint64_t(d)), R(dest)));
    }
    return;
  }
  Register w = dwork(dest);
  if (w != dest) {
    emit(enc::move(Sz::Q, Rq(dest), Rq(w)));
  }
  if ((op == AluOp::Add || op == AluOp::Sub) && v >= 1 && v <= 8) {
    emit(enc::addq(op == AluOp::Sub, s, unsigned(v), Rq(w)));  // ADDQ/SUBQ: .L clears the top
  } else {
    emit(enc::aluImm(op, s, v, Rq(w)));
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::aluToMem(AluOp op, Sz s, Register src, const Ea& dest) {
  if (IsAddr(src)) {
    emit(enc::move(Sz::Q, Rq(src), Rq(D7)));
    src = D7;
  }
  emit(enc::aluToEa(op, s, R(src), dest));
}

void MacroAssemblerM68k64::aluImmToMem(AluOp op, Sz s, uint64_t v, const Ea& dest) {
  v &= SizeMask(s);
  if ((op == AluOp::Add || op == AluOp::Sub) && v >= 1 && v <= 8) {
    emit(enc::addq(op == AluOp::Sub, s, unsigned(v), dest));
    return;
  }
  emit(enc::aluImm(op, s, v, dest));
}

void MacroAssemblerM68k64::cmpReg(Sz s, Register lhs, const Ea& rhs) {
  if (rhs.kind == Ea::Imm) {
    cmpImm(s, Rq(lhs), rhs.imm);
    return;
  }
  if (IsAddr(lhs)) {
    if (s == Sz::Q) {
      emit(enc::aluAddr(AluOp::Cmp, Sz::Q, rhs, R(lhs)));  // CMPA.Q
      return;
    }
    emit(enc::move(Sz::Q, Rq(lhs), Rq(D6)));
    lhs = D6;
  }
  Ea r = rhs;
  if (r.kind == Ea::AReg && s == Sz::B) {
    emit(enc::move(Sz::Q, rhs, Rq(D7)));
    r = Rq(D7);
  }
  emit(enc::alu(AluOp::Cmp, s, r, R(lhs)));
}

void MacroAssemblerM68k64::cmpImm(Sz s, const Ea& lhs, uint64_t v) {
  v &= SizeMask(s);
  if (lhs.kind == Ea::AReg) {
    if (s == Sz::Q) {
      emit(enc::aluAddr(AluOp::Cmp, Sz::Q, imm(v), lhs.base));
      return;
    }
    emit(enc::move(Sz::Q, lhs, Rq(D6)));
    cmpImm(s, Rq(D6), v);
    return;
  }
  if (v == 0) {
    emit(enc::unary(UnOp::Tst, s, lhs));  // the flags of a compare with 0
    return;
  }
  emit(enc::aluImm(AluOp::Cmp, s, v, lhs));
}

void MacroAssemblerM68k64::testReg(Sz s, Register lhs, const Ea& rhs) {
  if (rhs.kind == Ea::Imm) {
    testImm(s, Rq(lhs), rhs.imm);
    return;
  }
  if (rhs.kind != Ea::Imm && !IsAddr(lhs) && rhs.kind == Ea::DReg && rhs.base == R(lhs)) {
    emit(enc::unary(UnOp::Tst, s, Rq(lhs)));
    return;
  }
  if ((rhs.kind == Ea::AReg || rhs.kind == Ea::DReg) && rhs.base == R(lhs)) {
    emit(enc::move(s == Sz::B ? Sz::Q : s, Rq(lhs), Rq(D6)));
    if (s == Sz::B) {
      emit(enc::unary(UnOp::Tst, Sz::B, Rq(D6)));
    }
    return;
  }
  emit(enc::move(Sz::Q, Rq(lhs), Rq(D6)));
  Ea r = rhs;
  if (r.kind == Ea::AReg) {
    emit(enc::move(Sz::Q, rhs, Rq(D7)));
    r = Rq(D7);
  }
  emit(enc::alu(AluOp::And, s, r, R(D6)));
}

void MacroAssemblerM68k64::testImm(Sz s, const Ea& lhs, uint64_t v) {
  v &= SizeMask(s);
  if (v == SizeMask(s) && lhs.kind != Ea::AReg) {
    emit(enc::unary(UnOp::Tst, s, lhs));
    return;
  }
  emit(enc::move(lhs.kind == Ea::AReg ? Sz::Q : s, lhs, Rq(D6)));
  emit(enc::aluImm(AluOp::And, s, v, Rq(D6)));
}

void MacroAssemblerM68k64::unaryReg(UnOp op, Sz s, Register dest) {
  Register w = dwork(dest);
  if (w != dest) {
    emit(enc::move(Sz::Q, Rq(dest), Rq(w)));
  }
  emit(enc::unary(op, s, Rq(w)));
  if (s == Sz::L && op != UnOp::Tst) {
    // NEG.L, NOT.L and CLR.L write 32 bits: the upper half is cleared already
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::shiftByImm(ShiftOp op, bool left, Sz s, unsigned count, Register dest) {
  count &= s == Sz::Q ? 63 : 31;
  Register w = dwork(dest);
  if (w != dest) {
    emit(enc::move(Sz::Q, Rq(dest), Rq(w)));
  }
  if (count == 0) {
    if (s == Sz::L) {
      emit(enc::move(Sz::L, Rq(w), Rq(w)));  // an int32 result: upper half zero
    }
    dfinish(dest);
    return;
  }
  if (count > 16) {
    emit(enc::moveq(int8_t(count), R(D7)));
    emit(enc::shiftReg(op, left, s, R(D7), R(w)));
  } else {
    while (count > 0) {
      unsigned n = count > 8 ? 8 : count;
      emit(enc::shiftImm(op, left, s, n, R(w)));
      count -= n;
    }
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::shiftByReg(ShiftOp op, bool left, Sz s, Register count, Register dest) {
  Register w = dwork(dest);
  if (w != dest) {
    emit(enc::move(Sz::Q, Rq(dest), Rq(w)));
  }
  // register counts run to 63; JS and Wasm want the count modulo the operand size
  emit(enc::move(Sz::L, Rq(count), Rq(D7)));
  emit(enc::aluImm(AluOp::And, Sz::L, s == Sz::Q ? 63 : 31, Rq(D7)));
  emit(enc::shiftReg(op, left, s, R(D7), R(w)));
  if (s == Sz::L) {
    emit(enc::move(Sz::L, Rq(w), Rq(w)));  // a count of 0 leaves the register as it was
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::rotateBy(Register count, Register input, Register dest, bool left, Sz s) {
  // A rotate by a register goes modulo 64; for 32 bits that is modulo 32 as well.
  emit(enc::move(Sz::L, Rq(count), Rq(D7)));
  Register w = dwork(dest);
  emit(enc::move(s == Sz::Q ? Sz::Q : Sz::L, Rq(input), Rq(w)));
  emit(enc::shiftReg(ShiftOp::Ro, left, s, R(D7), R(w)));
  dfinish(dest);
}

void MacroAssemblerM68k64::setCC(Condition cond, Register dest) {
  Register w = dwork(dest);
  emit(enc::scc(enc::Cond(cond), Rq(w)));            // $FF or $00 in the low byte
  emit(enc::aluImm(AluOp::And, Sz::L, 1, Rq(w)));    // 0 or 1, upper bits cleared
  dfinish(dest);
}

void MacroAssemblerM68k64::setFCC(DoubleCondition cond, Register dest) {
  Register w = dwork(dest);
  emit(enc::fscc(enc::FCond(cond), Rq(w)));
  emit(enc::aluImm(AluOp::And, Sz::L, 1, Rq(w)));
  dfinish(dest);
}

void MacroAssemblerM68k64::extendTo(Register src, Register dest, Sz from, Sz to) {
  if (IsAddr(dest) && from == Sz::L && to == Sz::Q) {
    emit(enc::move(Sz::L, Rq(src), Rq(dest)));  // MOVEA.L sign-extends
    return;
  }
  Register w = dwork(dest);
  emit(enc::move(Sz::Q, Rq(src), Rq(w)));
  if (from == Sz::B) {
    emit(enc::ext(Sz::L, R(w), true));  // EXTB.L
  } else if (from == Sz::W) {
    emit(enc::ext(Sz::L, R(w)));        // EXT.L
  } else {
    MOZ_ASSERT(from == Sz::L && to == Sz::Q);
  }
  if (to == Sz::Q) {
    emit(enc::ext(Sz::Q, R(w)));        // EXT.L to .Q under W
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::byteSwap(Register reg, Sz s, bool signExtend) {
  Register w = dwork(reg);
  if (w != reg) {
    emit(enc::move(Sz::Q, Rq(reg), Rq(w)));
  }
  switch (s) {
    case Sz::W:
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(w)));  // ROR.W #8
      if (signExtend) {
        emit(enc::ext(Sz::L, R(w)));
      } else {
        emit(enc::aluImm(AluOp::And, Sz::L, 0xFFFF, Rq(w)));
      }
      break;
    case Sz::L:
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(w)));
      emit(enc::swapHalvesL(R(w)));                              // SWAP: clears bits 63-32
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(w)));
      break;
    case Sz::Q: {
      // the low half swapped into D7 and moved up; the high half swapped in place
      emit(enc::move(Sz::Q, Rq(w), Rq(D7)));
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(D7)));
      emit(enc::swapHalvesL(R(D7)));
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(D7)));
      emit(enc::swapHalves(R(D7)));                              // SWAP.Q: into the high half
      emit(enc::swapHalves(R(w)));
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(w)));
      emit(enc::swapHalvesL(R(w)));
      emit(enc::shiftImm(ShiftOp::Ro, false, Sz::W, 8, R(w)));
      emit(enc::alu(AluOp::Or, Sz::Q, Rq(D7), R(w)));
      break;
    }
    case Sz::B:
      MOZ_CRASH();
  }
  dfinish(reg);
}

CodeOffset MacroAssemblerM68k64::sub32FromStackPtrWithPatchImpl(Register dest) {
  // dest = SP + d32, the displacement in the last 4 bytes (patched to -imm)
  MOZ_ASSERT(IsAddr(dest) || true);
  Register a = IsAddr(dest) ? dest : ScratchAddrReg;
  unsigned n = a.code() & 15;
  if (n >= 8) {
    emit16(uint16_t(0xA000 | enc::PFX_R));
  }
  emit16(uint16_t(0x41C0 | (n & 7) << 9 | 0x30 | 7));  // LEA (bd32,A7),An: mode 6, reg 7
  emit16(0x0170);
  emit32(0);
  CodeOffset off(currentOffset());
  if (a != dest) {
    movq(a, dest);
  }
  return off;
}

void MacroAssemblerM68k64::patchSub32FromStackPtrImpl(CodeOffset offset, Imm32 imm) {
  WriteCode32(m_buffer.data() + offset.offset() - 4, uint32_t(-imm.value));
}

void MacroAssemblerM68k64::mulTo(bool isSigned, Sz s, const Ea& src, Register dest) {
  MOZ_ASSERT(s == Sz::L || s == Sz::Q);
  Ea from = src;
  if (src.kind == Ea::AReg) {
    emit(enc::move(Sz::Q, src, Rq(D7)));
    from = Rq(D7);
  }
  unsigned n = dest.code();
  if (!IsAddr(dest) && n < 8 && n != D6.code() && n != D7.code()) {
    emit(enc::mulLong(isSigned, s, from, R(dest)));
    return;
  }
  emit(enc::move(Sz::Q, Rq(dest), Rq(D6)));
  emit(enc::mulLong(isSigned, s, from, R(D6)));
  // back without touching V (branchMul32): MOVEA for an address register, EXG for D8-D15
  if (IsAddr(dest)) {
    emit(enc::move(Sz::Q, Rq(D6), Rq(dest)));
  } else {
    emit(enc::exg(R(D6), R(dest)));
  }
}

void MacroAssemblerM68k64::divTo(bool isSigned, Sz s, Register lhs, Register rhs, Register dest,
                                  bool remainder) {
  MOZ_ASSERT(s == Sz::L || s == Sz::Q);
  Ea divisor = Rq(rhs);
  if (IsAddr(rhs)) {
    emit(enc::move(Sz::Q, Rq(rhs), Rq(D7)));
    divisor = Rq(D7);
  }
  emit(enc::move(s, Rq(lhs), Rq(D6)));  // the dividend (.L: zero-extended)
  if (remainder) {
    // DIVSL Dr:Dq with the remainder in D7: the divisor must not be in D7 then
    if (divisor.kind == Ea::DReg && divisor.base == R(D7)) {
      push(D7);
      emit(enc::divLongRem(isSigned, s, Ea::disp32(R(StackPointer), s == Sz::Q ? 0 : 4), R(D6),
                           R(D7)));
      emit(enc::lea(Ea::disp32(R(StackPointer), 8), R(StackPointer)));
    } else {
      emit(enc::divLongRem(isSigned, s, divisor, R(D6), R(D7)));
    }
    if (s == Sz::L) {
      movl(D7, dest);
    } else {
      movq(D7, dest);
    }
    return;
  }
  emit(enc::divLong(isSigned, s, divisor, R(D6)));
  if (s == Sz::L) {
    movl(D6, dest);
  } else {
    movq(D6, dest);
  }
}

void MacroAssemblerM68k64::minMax(Sz s, Register lhs, const Ea& rhs, Register dest, bool isMax) {
  // dest = lhs; if (dest < rhs) == isMax: dest = rhs (signed)
  Label done;
  Register w = D6;
  emit(enc::move(Sz::Q, Rq(lhs), Rq(w)));
  if (rhs.kind == Ea::Imm) {
    cmpImm(s, Rq(w), rhs.imm);
  } else {
    cmpReg(s, w, rhs);
  }
  j(isMax ? GreaterThanOrEqual : LessThanOrEqual, &done);
  if (rhs.kind == Ea::Imm) {
    if (s == Sz::L) {
      movImm32(uint32_t(rhs.imm), w);
    } else {
      movImm64(rhs.imm, w);
    }
  } else {
    emit(enc::move(Sz::Q, rhs, Rq(w)));
  }
  bind(&done);
  if (s == Sz::L) {
    movl(w, dest);
  } else {
    movq(w, dest);
  }
}

void MacroAssemblerM68k64::minMaxFloat(FloatRegister other, FloatRegister srcDest, bool handleNaN,
                                       bool isMax) {
  // As x86's minMaxDouble: NaN wins when handleNaN; -0 < +0.
  Label done, nan, equal, returnSecond;
  compareFloat(srcDest, other);
  if (handleNaN) {
    fj(DoubleUnordered, &nan);
  }
  fj(DoubleEqual, &equal);
  fj(isMax ? DoubleLessThan : DoubleGreaterThan, &returnSecond);
  jump(&done);

  // Equal: +0 and -0. min: -0 if either is (OR of the sign bits); max: AND.
  bind(&equal);
  {
    moveFromDouble(srcDest, D6);
    moveFromDouble(other, D7);
    emit(enc::alu(isMax ? AluOp::And : AluOp::Or, Sz::Q, Rq(D7), R(D6)));
    moveToDouble(D6, srcDest);
    jump(&done);
  }

  if (handleNaN) {
    bind(&nan);
    // srcDest + other is NaN (whichever of them is)
    fop(enc::F_ADD, other, srcDest);
    jump(&done);
  }

  bind(&returnSecond);
  fmoveRR(other, srcDest);
  bind(&done);
}

void MacroAssemblerM68k64::countLeadingZeros(Register src, Register dest, Sz s, bool knownNotZero) {
  // BFFFO Dn{0:32},D6: the offset of the first 1 from bit 31, 32 for none (as clz)
  auto bfffo = [&](Register r) {
    unsigned n = r.code() & 15;
    MOZ_ASSERT(!IsAddr(r));
    if (n >= 8) {
      emit16(uint16_t(0xA000 | enc::PFX_B));
    }
    emit16(uint16_t(0xEDC0 | (n & 7)));
    emit16(uint16_t(D6.code() << 12));  // offset 0, width 32
  };
  if (s == Sz::L) {
    bfffo(dsrc(src));
    movl(D6, dest);
    return;
  }
  // 64 bits: the high half's, or 32 + the low half's (src may be D7)
  Label done;
  movq(src, D7);
  emit(enc::swapHalves(R(D7)));
  bfffo(D7);
  cmpImm(Sz::L, Rq(D6), 32);
  j(NotEqual, &done);
  emit(enc::swapHalves(R(D7)));
  bfffo(D7);
  emit(enc::aluImm(AluOp::Add, Sz::L, 32, Rq(D6)));
  bind(&done);
  movl(D6, dest);
}

void MacroAssemblerM68k64::countTrailingZeros(Register src, Register dest, Sz s, bool knownNotZero) {
  // the lowest set bit alone (x & -x), its leading zeros, 31 (63) minus those; 32 (64) for 0
  Label zero, done;
  Sz w = s == Sz::Q ? Sz::Q : Sz::L;
  emit(enc::move(w, Rq(src), Rq(D7)));
  if (!knownNotZero) {
    j(Zero, &zero);  // MOVE set Z
  }
  emit(enc::move(Sz::Q, Rq(D7), Rq(D6)));
  emit(enc::unary(UnOp::Neg, w, Rq(D6)));
  emit(enc::alu(AluOp::And, w, Rq(D6), R(D7)));
  countLeadingZeros(D7, D7, s, true);
  emit(enc::aluImm(AluOp::Eor, Sz::L, s == Sz::Q ? 63 : 31, Rq(D7)));
  movl(D7, dest);
  if (!knownNotZero) {
    jump(&done);
    bind(&zero);
    movImm32(s == Sz::Q ? 64 : 32, dest);
    bind(&done);
  }
}

void MacroAssemblerM68k64::popCount(Register input, Register output, Register tmp, Sz s) {
  // SWAR in D6 (the value) and D7 (the temporary), as Hacker's Delight
  Sz w = s == Sz::Q ? Sz::Q : Sz::L;
  auto andImm = [&](Register r, uint64_t m) { emit(enc::aluImm(AluOp::And, w, m, Rq(r))); };
  uint64_t m1 = 0x5555555555555555ull, m2 = 0x3333333333333333ull, m4 = 0x0F0F0F0F0F0F0F0Full;
  emit(enc::move(w, Rq(input), Rq(D6)));
  // x -= (x >> 1) & m1
  emit(enc::move(Sz::Q, Rq(D6), Rq(D7)));
  emit(enc::shiftImm(ShiftOp::Ls, false, w, 1, R(D7)));
  andImm(D7, m1);
  emit(enc::alu(AluOp::Sub, w, Rq(D7), R(D6)));
  // x = (x & m2) + ((x >> 2) & m2)
  emit(enc::move(Sz::Q, Rq(D6), Rq(D7)));
  emit(enc::shiftImm(ShiftOp::Ls, false, w, 2, R(D7)));
  andImm(D7, m2);
  andImm(D6, m2);
  emit(enc::alu(AluOp::Add, w, Rq(D7), R(D6)));
  // x = (x + (x >> 4)) & m4
  emit(enc::move(Sz::Q, Rq(D6), Rq(D7)));
  emit(enc::shiftImm(ShiftOp::Ls, false, w, 4, R(D7)));
  emit(enc::alu(AluOp::Add, w, Rq(D7), R(D6)));
  andImm(D6, m4);
  // the bytes summed into the top byte, shifted down
  emit(enc::mulLong(false, w, imm(0x0101010101010101ull & SizeMask(w)), R(D6)));
  emit(enc::moveq(int8_t(s == Sz::Q ? 56 : 24), R(D7)));
  emit(enc::shiftReg(ShiftOp::Ls, false, w, R(D7), R(D6)));
  movl(D6, output);
}

// The FPU's conversion to an integer saturates (68100EC64: a NaN gives 0). As on x86, a result at
// the edge of the range (which an exact value can be too) takes the slow path. A second FP register
// to compare the conversion back with is not to be had: ScratchDoubleScope is ScratchDoubleReg.
void MacroAssemblerM68k64::truncateDoubleToInt32(FloatRegister src, Register dest, Label* fail) {
  compareFloat(src, src);
  fj(DoubleUnordered, fail);                            // NaN
  ScratchDoubleScope scratch(asMasm());
  emit(enc::fopReg(enc::F_INTRZ, F(src), F(scratch)));
  Register w = D6;
  emit(enc::fstore(FFmt::L, F(scratch), Rq(w)));       // saturates; the upper half is clear
  cmpImm(Sz::L, Rq(w), uint32_t(INT32_MAX));
  j(Equal, fail);
  cmpImm(Sz::L, Rq(w), uint32_t(INT32_MIN));
  j(Equal, fail);
  movl(w, dest);
}

void MacroAssemblerM68k64::truncateDoubleModUint32(FloatRegister src, Register dest, Label* fail) {
  // ToInt32 for doubles within int64: the low 32 bits of the 64-bit truncation; NaN gives 0, as
  // ToInt32 wants. Larger values saturate and take the slow path.
  ScratchDoubleScope scratch(asMasm());
  emit(enc::fopReg(enc::F_INTRZ, F(src), F(scratch)));
  Register w = D6;
  emit(enc::fstore(FFmt::Q, F(scratch), Rq(w)));       // 64-bit integer, saturated
  cmpImm(Sz::Q, Rq(w), uint64_t(INT64_MAX));
  j(Equal, fail);
  cmpImm(Sz::Q, Rq(w), uint64_t(INT64_MIN));
  j(Equal, fail);
  movl(w, dest);
}

void MacroAssemblerM68k64::convertDoubleToInt32(FloatRegister src, Register dest, Label* fail,
                                                bool negativeZeroCheck) {
  // FMOVE.L rounds by FPCR (nearest): exact values only, compared back
  Register w = D6;
  emit(enc::fstore(FFmt::L, F(src), Rq(w)));
  emit(enc::fopEa(enc::F_MOVE, FFmt::L, Rq(w), F(ScratchDoubleReg)));
  compareFloat(ScratchDoubleReg, src);
  fj(DoubleNotEqualOrUnordered, fail);
  if (negativeZeroCheck) {
    Label notZero;
    emit(enc::unary(UnOp::Tst, Sz::L, Rq(w)));
    j(NonZero, &notZero);
    moveFromDouble(src, D7);  // -0.0 has the sign bit
    emit(enc::unary(UnOp::Tst, Sz::Q, Rq(D7)));
    j(Signed, fail);
    bind(&notZero);
  }
  movl(w, dest);
}

void MacroAssemblerM68k64::convertDoubleToPtr(FloatRegister src, Register dest, Label* fail,
                                              bool negativeZeroCheck) {
  Register w = D6;
  emit(enc::fstore(FFmt::Q, F(src), Rq(w)));
  emit(enc::fopEa(enc::F_MOVE, FFmt::Q, Rq(w), F(ScratchDoubleReg)));
  compareFloat(ScratchDoubleReg, src);
  fj(DoubleNotEqualOrUnordered, fail);
  if (negativeZeroCheck) {
    Label notZero;
    emit(enc::unary(UnOp::Tst, Sz::Q, Rq(w)));
    j(NonZero, &notZero);
    moveFromDouble(src, D7);
    emit(enc::unary(UnOp::Tst, Sz::Q, Rq(D7)));
    j(Signed, fail);
    bind(&notZero);
  }
  movq(w, dest);
}

void MacroAssemblerM68k64::loadConstantDouble(double d, FloatRegister dest) {
  uint64_t bits = mozilla::BitwiseCast<uint64_t>(d);
  emit(enc::fopEa(enc::F_MOVE, FFmt::D, imm(bits), F(dest)));
}

void MacroAssemblerM68k64::loadConstantFloat32(float f, FloatRegister dest) {
  uint32_t bits = mozilla::BitwiseCast<uint32_t>(f);
  emit(enc::fopEa(enc::F_MOVE, FFmt::S, imm(bits), F(dest)));
}

void MacroAssemblerM68k64::cmpPtr(Register lhs, ImmGCPtr rhs) {
  ScratchRegisterScope scratch(asMasm());
  MOZ_ASSERT(lhs != scratch);
  movePtr(rhs, scratch);
  cmpPtr(lhs, Register(scratch));
}

void MacroAssemblerM68k64::cmpPtr(const Address& lhs, ImmGCPtr rhs) {
  ScratchRegisterScope scratch(asMasm());
  movePtr(rhs, scratch);
  cmpPtr(lhs, Register(scratch));
}

void MacroAssemblerM68k64::computeEffectiveAddress(const Address& address, Register dest) {
  if (IsAddr(dest)) {
    emit(enc::lea(ea(address), R(dest)));
    return;
  }
  emit(enc::lea(ea(address), R(ScratchAddrReg)));
  movq(ScratchAddrReg, dest);
}

void MacroAssemblerM68k64::computeEffectiveAddress(const BaseIndex& address, Register dest) {
  Ea e = ea(address);
  if (IsAddr(dest)) {
    emit(enc::lea(e, R(dest)));
    return;
  }
  emit(enc::lea(e, R(ScratchAddrReg)));
  movq(ScratchAddrReg, dest);
}

void MacroAssemblerM68k64::checkStackAlignment() {
#ifdef DEBUG
  Label ok;
  testImm(Sz::Q, Rq(StackPointer), ABIStackAlignment - 1);
  j(Zero, &ok);
  breakpoint();
  bind(&ok);
#endif
}

void MacroAssemblerM68k64::retn(Imm32 n) {
  // pop the return address, drop n - 8 more bytes, return
  emit(enc::move(Sz::Q, Ea::postInc(R(StackPointer)), Rq(ScratchAddrReg)));
  int32_t extra = n.value - int32_t(sizeof(void*));
  if (extra) {
    emit(enc::lea(Ea::disp32(R(StackPointer), extra), R(StackPointer)));
  }
  emit(enc::jmp(Ea::ind(R(ScratchAddrReg))));
}

// ===============================================================
// Values

void MacroAssemblerM68k64::storePrivateValue(ImmGCPtr imm, const Address& dest) {
  storePtr(imm, dest);
}

void MacroAssemblerM68k64::boxValue(JSValueType type, Register src, Register dest) {
  MOZ_ASSERT(src != dest);
  // the payload (int32 and boolean: the zero-extended low half) OR the shifted tag
  JSValueShiftedTag tag = (JSValueShiftedTag)JSVAL_TYPE_TO_SHIFTED_TAG(type);
  Register w = dwork(dest);
  movImm64(uint64_t(tag), w);
  if (type == JSVAL_TYPE_INT32 || type == JSVAL_TYPE_BOOLEAN) {
    emit(enc::move(Sz::L, Rq(src), Rq(D7)));
    emit(enc::alu(AluOp::Or, Sz::Q, Rq(D7), R(w)));
  } else {
    aluFlagsEa(AluOp::Or, Sz::Q, Rq(src), w);
  }
  dfinish(dest);
}

void MacroAssemblerM68k64::boxValue(Register type, Register src, Register dest) {
  MOZ_ASSERT(src != dest);
#ifdef DEBUG
  Label ok, isNullOrUndefined, isBoolean;
  asMasm().branch32(Assembler::Equal, type, Imm32(JSVAL_TYPE_NULL), &isNullOrUndefined);
  asMasm().branch32(Assembler::Equal, type, Imm32(JSVAL_TYPE_UNDEFINED), &isNullOrUndefined);
  asMasm().jump(&ok);
  bind(&isNullOrUndefined);
  asMasm().branch32(Assembler::Equal, src, Imm32(0), &ok);
  asMasm().assumeUnreachable("Unexpected payload for null/undefined value");
  bind(&ok);
#endif
  // (JSVAL_TAG_MAX_DOUBLE | type) << 47 | payload
  Register w = dwork(dest);
  emit(enc::move(Sz::L, Rq(type), Rq(w)));
  emit(enc::aluImm(AluOp::Or, Sz::L, JSVAL_TAG_MAX_DOUBLE, Rq(w)));
  emit(enc::moveq(int8_t(JSVAL_TAG_SHIFT), R(D7)));
  emit(enc::shiftReg(ShiftOp::Ls, true, Sz::Q, R(D7), R(w)));
  aluFlagsEa(AluOp::Or, Sz::Q, Rq(src), w);
  dfinish(dest);
}

void MacroAssemblerM68k64::tagValue(JSValueType type, Register payload, ValueOperand dest) {
  MOZ_ASSERT(dest.valueReg() != ScratchReg);
  if (payload != dest.valueReg()) {
    boxValue(type, payload, dest.valueReg());
    return;
  }
  ScratchRegisterScope scratch(asMasm());
  movq(payload, scratch);
  boxValue(type, scratch, dest.valueReg());
}

void MacroAssemblerM68k64::splitTag(Register src, Register dest) {
  // bits 63-47: the halves swapped, then 15 more bits down (.L clears the upper half)
  Register w = dwork(dest);
  if (w != src) {
    emit(enc::move(Sz::Q, Rq(src), Rq(w)));
  }
  emit(enc::swapHalves(R(w)));
  emit(enc::shiftImm(ShiftOp::Ls, false, Sz::L, 8, R(w)));
  emit(enc::shiftImm(ShiftOp::Ls, false, Sz::L, 7, R(w)));
  dfinish(dest);
}

void MacroAssemblerM68k64::unboxNonDouble(const ValueOperand& src, Register dest,
                                          JSValueType type) {
  MOZ_ASSERT(type != JSVAL_TYPE_DOUBLE);
  if (type == JSVAL_TYPE_INT32 || type == JSVAL_TYPE_BOOLEAN) {
    movl(src.valueReg(), dest);
    return;
  }
  Register w = dwork(dest);
  movImm64(uint64_t(JSVAL_TYPE_TO_SHIFTED_TAG(type)), D7);
  if (w != src.valueReg()) {
    emit(enc::move(Sz::Q, Rq(src.valueReg()), Rq(w)));
  }
  emit(enc::aluToEa(AluOp::Eor, Sz::Q, R(D7), Rq(w)));
  dfinish(dest);
}

void MacroAssemblerM68k64::unboxNonDouble(const Address& src, Register dest, JSValueType type) {
  MOZ_ASSERT(type != JSVAL_TYPE_DOUBLE);
  if (type == JSVAL_TYPE_INT32 || type == JSVAL_TYPE_BOOLEAN) {
    unboxInt32(src, dest);
    return;
  }
  Register w = dwork(dest);
  emit(enc::move(Sz::Q, ea(src), Rq(w)));
  movImm64(uint64_t(JSVAL_TYPE_TO_SHIFTED_TAG(type)), D7);
  emit(enc::aluToEa(AluOp::Eor, Sz::Q, R(D7), Rq(w)));
  dfinish(dest);
}

void MacroAssemblerM68k64::unboxNonDouble(const BaseIndex& src, Register dest, JSValueType type) {
  MOZ_ASSERT(type != JSVAL_TYPE_DOUBLE);
  if (type == JSVAL_TYPE_INT32 || type == JSVAL_TYPE_BOOLEAN) {
    unboxInt32(src, dest);
    return;
  }
  Register w = dwork(dest);
  emit(enc::move(Sz::Q, ea(src), Rq(w)));
  movImm64(uint64_t(JSVAL_TYPE_TO_SHIFTED_TAG(type)), D7);
  emit(enc::aluToEa(AluOp::Eor, Sz::Q, R(D7), Rq(w)));
  dfinish(dest);
}

Assembler::Condition MacroAssemblerM68k64::testStringTruthy(bool truthy,
                                                            const ValueOperand& value) {
  ScratchRegisterScope scratch(asMasm());
  unboxString(value, scratch);
  cmpImm(Sz::L, ea(Address(scratch, JSString::offsetOfLength())), 0);
  return truthy ? Assembler::NotEqual : Assembler::Equal;
}

Assembler::Condition MacroAssemblerM68k64::testBigIntTruthy(bool truthy,
                                                            const ValueOperand& value) {
  ScratchRegisterScope scratch(asMasm());
  unboxBigInt(value, scratch);
  cmpImm(Sz::L, ea(Address(scratch, JS::BigInt::offsetOfDigitLength())), 0);
  return truthy ? Assembler::NotEqual : Assembler::Equal;
}

void MacroAssemblerM68k64::movePtr(wasm::SymbolicAddress imm, Register dest) {
  MOZ_CRASH("m68k64: no wasm");
}

void MacroAssemblerM68k64::loadPtr(wasm::SymbolicAddress address, Register dest) {
  MOZ_CRASH("m68k64: no wasm");
}

// ===============================================================
// Exceptions and the profiler

void MacroAssemblerM68k64::handleFailureWithHandlerTail(Label* profilerExitTail,
                                                         Label* bailoutTail,
                                                         uint32_t* returnValueCheckOffset) {
  // Room for the exception information, its address the argument.
  Register sp = StackPointer;
  emit(enc::lea(Ea::disp32(R(sp), -int32_t(sizeof(ResumeFromException))), R(sp)));
  movq(sp, a2);

  using Fn = void (*)(ResumeFromException* rfe);
  asMasm().setupUnalignedABICall(a3);
  asMasm().passABIArg(a2);
  asMasm().callWithABI<Fn, HandleException>(ABIType::General,
                                            CheckUnsafeCallWithABI::DontCheckHasExitFrame);

  *returnValueCheckOffset = asMasm().currentOffset();

  Label entryFrame, catch_, finally, returnBaseline, returnIon, bailout, wasmInterpEntry,
      wasmCatch;

  load32(Address(sp, ResumeFromException::offsetOfKind()), d0);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::EntryFrame), &entryFrame);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::Catch), &catch_);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::Finally), &finally);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::ForcedReturnBaseline),
                    &returnBaseline);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::ForcedReturnIon),
                    &returnIon);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::Bailout), &bailout);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::WasmInterpEntry),
                    &wasmInterpEntry);
  asMasm().branch32(Assembler::Equal, d0, Imm32(ExceptionResumeKind::WasmCatch), &wasmCatch);

  breakpoint();  // Invalid kind.

  // No exception handler: the error value, the entry frame's state, return.
  bind(&entryFrame);
  asMasm().moveValue(MagicValue(JS_ION_ERROR), JSReturnOperand);
  loadPtr(Address(sp, ResumeFromException::offsetOfFramePointer()), FramePointer);
  loadPtr(Address(sp, ResumeFromException::offsetOfStackPointer()), sp);
  ret();

  // A catch handler (a baseline frame): restore and jump to it.
  bind(&catch_);
  loadPtr(Address(sp, ResumeFromException::offsetOfTarget()), a2);
  loadPtr(Address(sp, ResumeFromException::offsetOfFramePointer()), FramePointer);
  loadPtr(Address(sp, ResumeFromException::offsetOfStackPointer()), sp);
  jump(a2);

  // A finally block: push the exception, the exception stack and true.
  bind(&finally);
  ValueOperand exception = ValueOperand(d1);
  loadValue(Address(sp, ResumeFromException::offsetOfException()), exception);
  ValueOperand exceptionStack = ValueOperand(d2);
  loadValue(Address(sp, ResumeFromException::offsetOfExceptionStack()), exceptionStack);
  loadPtr(Address(sp, ResumeFromException::offsetOfTarget()), a2);
  loadPtr(Address(sp, ResumeFromException::offsetOfFramePointer()), FramePointer);
  loadPtr(Address(sp, ResumeFromException::offsetOfStackPointer()), sp);
  pushValue(exception);
  pushValue(exceptionStack);
  pushValue(BooleanValue(true));
  jump(a2);

  // BaselineFrame->returnValue() to the caller (debug mode, GeneratorReturn).
  Label profilingInstrumentation;
  bind(&returnBaseline);
  loadPtr(Address(sp, ResumeFromException::offsetOfFramePointer()), FramePointer);
  loadPtr(Address(sp, ResumeFromException::offsetOfStackPointer()), sp);
  loadValue(Address(FramePointer, BaselineFrame::reverseOffsetOfReturnValue()), JSReturnOperand);
  jump(&profilingInstrumentation);

  // The given value to the caller.
  bind(&returnIon);
  loadValue(Address(sp, ResumeFromException::offsetOfException()), JSReturnOperand);
  loadPtr(Address(sp, ResumeFromException::offsetOfFramePointer()), FramePointer);
  loadPtr(Address(sp, ResumeFromException::offsetOfStackPointer()), sp);

  bind(&profilingInstrumentation);
  {
    Label skipProfilingInstrumentation;
    AbsoluteAddress addressOfEnabled(asMasm().runtime()->geckoProfiler().addressOfEnabled());
    asMasm().branch32(Assembler::Equal, addressOfEnabled, Imm32(0),
                      &skipProfilingInstrumentation);
    jump(profilerExitTail);
    bind(&skipProfilingInstrumentation);
  }

  movq(FramePointer, sp);
  pop(FramePointer);
  ret();

  // Bailing out to baseline for an exception: 1 (true) in ReturnReg, the bailout tail.
  bind(&bailout);
  loadPtr(Address(sp, ResumeFromException::offsetOfBailoutInfo()), a2);
  loadPtr(Address(sp, ResumeFromException::offsetOfStackPointer()), sp);
  move32(Imm32(1), ReturnReg);
  jump(bailoutTail);

  bind(&wasmInterpEntry);
  breakpoint();  // no wasm on m68k64

  bind(&wasmCatch);
  breakpoint();
}

bool MacroAssemblerM68k64::buildOOLFakeExitFrame(void* fakeReturnAddr) {
  asMasm().Push(FrameDescriptor(FrameType::IonJS));
  asMasm().Push(ImmPtr(fakeReturnAddr));
  asMasm().Push(FramePointer);
  return true;
}

void MacroAssemblerM68k64::profilerEnterFrame(Register framePtr, Register scratch) {
  asMasm().loadJSContext(scratch);
  loadPtr(Address(scratch, offsetof(JSContext, profilingActivation_)), scratch);
  storePtr(framePtr, Address(scratch, JitActivation::offsetOfLastProfilingFrame()));
  storePtr(ImmPtr(nullptr), Address(scratch, JitActivation::offsetOfLastProfilingCallSite()));
}

void MacroAssemblerM68k64::profilerExitFrame() {
  jump(asMasm().runtime()->jitRuntime()->getProfilerExitFrameTail());
}

//{{{ check_macroassembler_style
// ===============================================================
// MacroAssembler high-level usage.

void MacroAssembler::flush() {}

void MacroAssembler::comment(const char* msg) {}

// ===============================================================
// Stack manipulation functions.

size_t MacroAssembler::PushRegsInMaskSizeInBytes(LiveRegisterSet set) {
  FloatRegisterSet fpuSet(set.fpus().reduceSetForPush());
  return set.gprs().size() * sizeof(intptr_t) + fpuSet.getPushSizeInBytes();
}

void MacroAssembler::PushRegsInMask(LiveRegisterSet set) {
  mozilla::DebugOnly<size_t> framePushedInitial = framePushed();

  FloatRegisterSet fpuSet(set.fpus().reduceSetForPush());
  int32_t diffF = fpuSet.getPushSizeInBytes();

  for (GeneralRegisterBackwardIterator iter(set.gprs()); iter.more(); ++iter) {
    Push(*iter);
  }

  reserveStack(diffF);
  for (FloatRegisterBackwardIterator iter(fpuSet); iter.more(); ++iter) {
    FloatRegister reg = *iter;
    diffF -= sizeof(double);
    storeDouble(reg.asDouble(), Address(StackPointer, diffF));
  }
  MOZ_ASSERT(diffF == 0);
  MOZ_ASSERT(framePushed() - framePushedInitial == PushRegsInMaskSizeInBytes(set));
}

void MacroAssembler::storeRegsInMask(LiveRegisterSet set, Address dest, Register) {
  mozilla::DebugOnly<size_t> offsetInitial = dest.offset;

  FloatRegisterSet fpuSet(set.fpus().reduceSetForPush());
  int32_t diffF = fpuSet.getPushSizeInBytes();
  int32_t diffG = set.gprs().size() * sizeof(intptr_t);
  MOZ_ASSERT(dest.offset >= diffG + diffF);

  for (GeneralRegisterBackwardIterator iter(set.gprs()); iter.more(); ++iter) {
    dest.offset -= sizeof(intptr_t);
    storePtr(*iter, dest);
  }
  for (FloatRegisterBackwardIterator iter(fpuSet); iter.more(); ++iter) {
    dest.offset -= sizeof(double);
    storeDouble((*iter).asDouble(), dest);
  }
  MOZ_ASSERT(offsetInitial - dest.offset == PushRegsInMaskSizeInBytes(set));
}

void MacroAssembler::PopRegsInMaskIgnore(LiveRegisterSet set, LiveRegisterSet ignore) {
  mozilla::DebugOnly<size_t> framePushedInitial = framePushed();

  FloatRegisterSet fpuSet(set.fpus().reduceSetForPush());
  int32_t diffG = set.gprs().size() * sizeof(intptr_t);
  int32_t diffF = fpuSet.getPushSizeInBytes();
  const int32_t reservedG = diffG;
  const int32_t reservedF = diffF;

  for (FloatRegisterBackwardIterator iter(fpuSet); iter.more(); ++iter) {
    FloatRegister reg = *iter;
    diffF -= sizeof(double);
    if (ignore.has(reg)) {
      continue;
    }
    loadDouble(Address(StackPointer, diffF), reg.asDouble());
  }
  freeStack(reservedF);
  MOZ_ASSERT(diffF == 0);

  if (ignore.emptyGeneral()) {
    for (GeneralRegisterForwardIterator iter(set.gprs()); iter.more(); ++iter) {
      Pop(*iter);
    }
  } else {
    for (GeneralRegisterBackwardIterator iter(set.gprs()); iter.more(); ++iter) {
      diffG -= sizeof(intptr_t);
      if (!ignore.has(*iter)) {
        loadPtr(Address(StackPointer, diffG), *iter);
      }
    }
    freeStack(reservedG);
  }
  MOZ_ASSERT(framePushedInitial - framePushed() == PushRegsInMaskSizeInBytes(set));
}

void MacroAssembler::Push(Register reg) {
  push(reg);
  adjustFrame(sizeof(intptr_t));
}

void MacroAssembler::Push(const Imm32 imm) {
  push(imm);
  adjustFrame(sizeof(intptr_t));
}

void MacroAssembler::Push(const ImmWord imm) {
  push(imm);
  adjustFrame(sizeof(intptr_t));
}

void MacroAssembler::Push(const ImmPtr imm) { Push(ImmWord(uintptr_t(imm.value))); }

void MacroAssembler::Push(const ImmGCPtr ptr) {
  push(ptr);
  adjustFrame(sizeof(intptr_t));
}

void MacroAssembler::Push(FloatRegister f) {
  push(f.asDouble());
  adjustFrame(sizeof(double));
}

void MacroAssembler::PushBoxed(FloatRegister reg) {
  // the double's bits are the boxed Value
  push(reg.asDouble());
  adjustFrame(sizeof(double));
}

void MacroAssembler::Pop(Register reg) {
  pop(reg);
  implicitPop(sizeof(intptr_t));
}

void MacroAssembler::Pop(FloatRegister f) {
  pop(f.asDouble());
  implicitPop(sizeof(double));
}

void MacroAssembler::Pop(const ValueOperand& val) {
  popValue(val);
  implicitPop(sizeof(Value));
}

void MacroAssembler::PopStackPtr() {
  loadPtr(Address(StackPointer, 0), StackPointer);
  implicitPop(sizeof(intptr_t));
}

void MacroAssembler::freeStackTo(uint32_t framePushed) {
  MOZ_ASSERT(framePushed <= framePushed_);
  emit(enc::lea(Ea::disp32(R(FramePointer), -int32_t(framePushed)), R(StackPointer)));
  framePushed_ = framePushed;
}

void MacroAssembler::subFromStackPtr(Imm32 imm32) {
  if (imm32.value) {
    emit(enc::lea(Ea::disp32(R(StackPointer), -imm32.value), R(StackPointer)));
  }
}

// ===============================================================
// Simple call functions.

CodeOffset MacroAssembler::call(Register reg) {
  emit(enc::jsr(Ea::ind(R(asrc(reg)))));
  return CodeOffset(currentOffset());
}

CodeOffset MacroAssembler::call(Label* label) {
  callSrc(label);
  return CodeOffset(currentOffset());
}

CodeOffset MacroAssembler::call(const Address& addr) {
  loadSized(Sz::Q, ea(addr), ScratchAddrReg, false);
  emit(enc::jsr(Ea::ind(R(ScratchAddrReg))));
  return CodeOffset(currentOffset());
}

CodeOffset MacroAssembler::call(wasm::SymbolicAddress target) { MOZ_CRASH("m68k64: no wasm"); }

void MacroAssembler::call(ImmWord target) { call(ImmPtr((void*)target.value)); }

void MacroAssembler::call(ImmPtr target) { callTo(target, RelocationKind::HARDCODED); }

void MacroAssembler::call(JitCode* c) { callTo(ImmPtr(c->raw()), RelocationKind::JITCODE); }

CodeOffset MacroAssembler::callWithPatch() { return Assembler::callWithPatch(); }

void MacroAssembler::patchCall(uint32_t callerOffset, uint32_t calleeOffset) {
  Assembler::patchCall(callerOffset, calleeOffset);
}

CodeOffset MacroAssembler::farJumpWithPatch() { return Assembler::farJumpWithPatch(); }

void MacroAssembler::patchFarJump(CodeOffset farJump, uint32_t targetOffset) {
  Assembler::patchFarJump(farJump, targetOffset);
}

void MacroAssembler::patchFarJump(uint8_t* farJump, uint8_t* target) {
  Assembler::patchFarJump(farJump, target);
}

void MacroAssembler::callAndPushReturnAddress(Register reg) { call(reg); }

void MacroAssembler::callAndPushReturnAddress(Label* label) { call(label); }

CodeOffset MacroAssembler::nopPatchableToCall() {
  // three NOPs, the size of a BSR.L
  nop();
  nop();
  nop();
  return CodeOffset(currentOffset());
}

void MacroAssembler::patchNopToCall(uint8_t* callsite, uint8_t* target) {
  uint8_t* start = callsite - enc::kBranch32Bytes;
  WriteCode16(start, ToggleCallOp);
  SetRel32(callsite, target);
}

void MacroAssembler::patchCallToNop(uint8_t* callsite) {
  uint8_t* start = callsite - enc::kBranch32Bytes;
  for (int i = 0; i < 3; i++) {
    WriteCode16(start + 2 * i, 0x4E71);
  }
}

CodeOffset MacroAssembler::move32WithPatch(Register dest) {
  // MOVE.L #imm32,Dn (into D6 for an address register): the value in the last 4 bytes
  Register w = dwork(dest);
  emit(enc::move(Sz::L, imm(0xFFFFFFFF), Rq(w)));
  CodeOffset off(currentOffset());
  dfinish(dest);
  return off;
}

void MacroAssembler::patchMove32(CodeOffset offset, Imm32 n) {
  WriteCode32(m_buffer.data() + offset.offset() - 4, uint32_t(n.value));
}

void MacroAssembler::pushReturnAddress() { MOZ_CRASH("m68k64: the return address is on the stack"); }

void MacroAssembler::popReturnAddress() { MOZ_CRASH("m68k64: the return address is on the stack"); }

// ===============================================================
// ABI function calls.

void MacroAssembler::setupUnalignedABICall(Register scratch) {
  setupNativeABICall();
  dynamicAlignment_ = true;

  movq(StackPointer, scratch);
  aluImmReg(AluOp::And, Sz::Q, ~uint64_t(ABIStackAlignment - 1), StackPointer);
  push(scratch);
}

void MacroAssembler::callWithABIPre(uint32_t* stackAdjust, bool callFromWasm) {
  MOZ_ASSERT(inCall_);
  uint32_t stackForCall = abiArgs_.stackBytesConsumedSoFar();

  if (dynamicAlignment_) {
    stackForCall += ComputeByteAlignment(stackForCall + sizeof(intptr_t), ABIStackAlignment);
  } else {
    uint32_t alignmentAtPrologue = callFromWasm ? sizeof(wasm::Frame) : 0;
    stackForCall += ComputeByteAlignment(stackForCall + framePushed() + alignmentAtPrologue,
                                         ABIStackAlignment);
  }

  *stackAdjust = stackForCall;
  reserveStack(stackForCall);

  // Position all arguments.
  {
    enoughMemory_ &= moveResolver_.resolve();
    if (!enoughMemory_) {
      return;
    }
    MoveEmitter emitter(*this);
    emitter.emit(moveResolver_);
    emitter.finish();
  }

  assertStackAlignment(ABIStackAlignment);
}

void MacroAssembler::callWithABIPost(uint32_t stackAdjust, ABIType result) {
  // Soft float: a double result is in D0 as its bits, a float32 in D0's low half.
  if (result == ABIType::Float64) {
    moveToDouble(d0, ReturnDoubleReg);
  } else if (result == ABIType::Float32) {
    moveToFloat32(d0, ReturnFloat32Reg);
  } else if (result == ABIType::Int32) {
    // the C ABI leaves D0's upper half undefined; 32-bit values are zero-extended here
    movl(d0, d0);
  }

  freeStack(stackAdjust);
  if (dynamicAlignment_) {
    pop(StackPointer);
  }

#ifdef DEBUG
  MOZ_ASSERT(inCall_);
  inCall_ = false;
#endif
}

void MacroAssembler::callWithABINoProfiler(Register fun, ABIType result) {
  // No argument registers: the arguments' moves never clobber fun.
  uint32_t stackAdjust;
  callWithABIPre(&stackAdjust);
  call(fun);
  callWithABIPost(stackAdjust, result);
}

void MacroAssembler::callWithABINoProfiler(const Address& fun, ABIType result) {
  // The callee into A15 before the stack moves (fun may be SP-relative).
  loadPtr(fun, ScratchAddrReg);
  uint32_t stackAdjust;
  callWithABIPre(&stackAdjust);
  emit(enc::jsr(Ea::ind(R(ScratchAddrReg))));
  callWithABIPost(stackAdjust, result);
}

// ===============================================================
// Jit Frames.

uint32_t MacroAssembler::pushFakeReturnAddress(Register scratch) {
  CodeLabel cl;

  mov(&cl, scratch);
  Push(scratch);
  bind(&cl);
  uint32_t retAddr = currentOffset();

  addCodeLabel(cl);
  return retAddr;
}

// ===============================================================
// Move instructions

void MacroAssembler::moveValue(const ValueOperand& src, const ValueOperand& dest) {
  if (src == dest) {
    return;
  }
  movq(src.valueReg(), dest.valueReg());
}

void MacroAssembler::moveValue(const Value& src, const ValueOperand& dest) {
  if (!src.isGCThing()) {
    movePtr(ImmWord(src.asRawBits()), dest.valueReg());
    return;
  }
  movWithPatch(ImmWord(src.asRawBits()), dest.valueReg());
  writeDataRelocation(src);
}

// ===============================================================
// Branch functions

void MacroAssembler::loadStoreBuffer(Register ptr, Register buffer) {
  if (ptr != buffer) {
    movePtr(ptr, buffer);
  }
  andPtr(Imm32(int32_t(~gc::ChunkMask)), buffer);
  loadPtr(Address(buffer, gc::ChunkStoreBufferOffset), buffer);
}

void MacroAssembler::branchPtrInNurseryChunk(Condition cond, Register ptr, Register temp,
                                             Label* label) {
  MOZ_ASSERT(cond == Assembler::Equal || cond == Assembler::NotEqual);
  ScratchRegisterScope scratch(*this);
  MOZ_ASSERT(ptr != temp);
  MOZ_ASSERT(ptr != scratch);

  movePtr(ptr, scratch);
  andPtr(Imm32(int32_t(~gc::ChunkMask)), scratch);
  branchPtr(InvertCondition(cond), Address(scratch, gc::ChunkStoreBufferOffset), ImmWord(0),
            label);
}

template <typename T>
void MacroAssembler::branchValueIsNurseryCellImpl(Condition cond, const T& value, Register temp,
                                                  Label* label) {
  MOZ_ASSERT(cond == Assembler::Equal || cond == Assembler::NotEqual);
  MOZ_ASSERT(temp != InvalidReg);

  Label done;
  branchTestGCThing(Assembler::NotEqual, value, cond == Assembler::Equal ? &done : label);

  getGCThingValueChunk(value, temp);
  branchPtr(InvertCondition(cond), Address(temp, gc::ChunkStoreBufferOffset), ImmWord(0), label);

  bind(&done);
}

void MacroAssembler::branchValueIsNurseryCell(Condition cond, const Address& address,
                                              Register temp, Label* label) {
  branchValueIsNurseryCellImpl(cond, address, temp, label);
}

void MacroAssembler::branchValueIsNurseryCell(Condition cond, ValueOperand value, Register temp,
                                              Label* label) {
  branchValueIsNurseryCellImpl(cond, value, temp, label);
}

void MacroAssembler::branchTestValue(Condition cond, const ValueOperand& lhs, const Value& rhs,
                                     Label* label) {
  MOZ_ASSERT(cond == Equal || cond == NotEqual);
  MOZ_ASSERT(!rhs.isNaN());

  if (!rhs.isGCThing()) {
    cmpPtr(lhs.valueReg(), ImmWord(rhs.asRawBits()));
  } else {
    ScratchRegisterScope scratch(*this);
    MOZ_ASSERT(lhs.valueReg() != scratch);
    moveValue(rhs, ValueOperand(scratch));
    cmpPtr(lhs.valueReg(), Register(scratch));
  }
  j(cond, label);
}

void MacroAssembler::branchTestNaNValue(Condition cond, const ValueOperand& val, Register temp,
                                        Label* label) {
  MOZ_ASSERT(cond == Equal || cond == NotEqual);
  ScratchRegisterScope scratch(*this);

  // the sign bit does not matter
  movImm64(~mozilla::FloatingPoint<double>::kSignBit, scratch);
  aluReg(AluOp::And, Sz::Q, Rq(val.valueReg()), scratch);

  static_assert(JS::detail::CanonicalizedNaNSignBit == 0);
  moveValue(DoubleValue(JS::GenericNaN()), ValueOperand(temp));
  cmpPtr(scratch, temp);
  j(cond, label);
}

// ========================================================================
// Memory access primitives.

template <typename T>
void MacroAssembler::storeUnboxedValue(const ConstantOrRegister& value, MIRType valueType,
                                       const T& dest) {
  MOZ_ASSERT(valueType < MIRType::Value);

  if (valueType == MIRType::Double) {
    boxDouble(value.reg().typedReg().fpu(), dest);
    return;
  }

  if (value.constant()) {
    storeValue(value.value(), dest);
  } else {
    storeValue(ValueTypeFromMIRType(valueType), value.reg().typedReg().gpr(), dest);
  }
}

template void MacroAssembler::storeUnboxedValue(const ConstantOrRegister& value,
                                                MIRType valueType, const Address& dest);
template void MacroAssembler::storeUnboxedValue(const ConstantOrRegister& value,
                                                MIRType valueType,
                                                const BaseObjectElementIndex& dest);

// ===============================================================
// Code generation for the JIT's own needs

CodeOffset MacroAssembler::sub32FromMemAndBranchIfNegativeWithPatch(Address address,
                                                                    Label* label) {
  // SUBI.L #imm32,<ea>: the immediate follows the opcode (and the prefix)
  uint32_t start = currentOffset();
  enc::Insn i = enc::aluImm(AluOp::Sub, Sz::L, uint32_t(-128), ea(address));
  emit(i);
  unsigned pfx = (i.w[0] & 0xFFE0) == 0xA000 ? 2 : 0;
  CodeOffset patchPoint(start + pfx + 2 + 4);
  j(Signed, label);
  return patchPoint;
}

void MacroAssembler::patchSub32FromMemAndBranchIfNegative(CodeOffset offset, Imm32 imm) {
  int32_t val = imm.value;
  MOZ_RELEASE_ASSERT(val >= 1 && val <= 127);
  uint8_t* ptr = m_buffer.data() + offset.offset() - 4;
  MOZ_RELEASE_ASSERT(ReadCode32(ptr) == uint32_t(-128));
  WriteCode32(ptr, uint32_t(val));
}

void MacroAssembler::widenInt32(Register r) {
  // 32-bit values already have a zero upper half (x64's rule)
}

CodeOffset MacroAssembler::moveNearAddressWithPatch(Register dest) {
  // LEA (bd32,PC),An: the displacement counts from the extension word, 6 bytes before the end
  Register a = IsAddr(dest) ? dest : ScratchAddrReg;
  unsigned n = a.code() & 15;
  if (n >= 8) {
    emit16(uint16_t(0xA000 | enc::PFX_R));
  }
  emit16(uint16_t(0x41C0 | (n & 7) << 9 | 0x3B));
  emit16(0x0170);
  emit32(0);
  CodeOffset off(currentOffset());
  if (a != dest) {
    movq(a, dest);
    // the patch point stays the LEA's end: patchNearAddressMove writes there
  }
  return off;
}

void MacroAssembler::patchNearAddressMove(CodeLocationLabel loc, CodeLocationLabel target) {
  ptrdiff_t off = target.raw() - (loc.raw() - 6);
  MOZ_RELEASE_ASSERT(off == int32_t(off));
  WriteCode32(loc.raw() - 4, uint32_t(int32_t(off)));
}

void MacroAssembler::shiftIndex32AndAdd(Register indexTemp32, int shift, Register pointer) {
  if (IsShiftInScaleRange(shift)) {
    computeEffectiveAddress(BaseIndex(pointer, indexTemp32, ShiftToScale(shift)), pointer);
    return;
  }
  lshift32(Imm32(shift), indexTemp32);
  addPtr(indexTemp32, pointer);
}

void MacroAssembler::speculationBarrier() {
  // The 68100EC64 does not speculate past a branch.
}

void MacroAssembler::atomicPause() { nop(); }

// ===============================================================
// Conversions

void MacroAssembler::clampDoubleToUint8(FloatRegister input, Register output) {
  // round to nearest even (FPCR's default), saturate to 0..255; NaN gives 0
  Label done;
  Register w = D6;
  emit(enc::fstore(FFmt::L, F(input), Rq(w)));  // saturates to int32, NaN 0
  cmpImm(Sz::L, Rq(w), 255);
  j(BelowOrEqual, &done);
  emit(enc::unary(UnOp::Tst, Sz::L, Rq(w)));
  emit(enc::scc(enc::CC_PL, Rq(w)));
  emit(enc::aluImm(AluOp::And, Sz::L, 0xFF, Rq(w)));
  bind(&done);
  movl(w, output);
}

void MacroAssembler::convertUInt64ToFloat32(Register64 src, FloatRegister dest, Register temp) {
  // values with the top bit set: halve (keeping the low bit sticky), convert, double
  Label done, big;
  Register w = D6;
  movq(src.reg, w);
  emit(enc::unary(UnOp::Tst, Sz::Q, Rq(w)));
  j(Signed, &big);
  emit(enc::fopEa(enc::F_SMOVE, FFmt::Q, Rq(w), F(dest)));
  jump(&done);
  bind(&big);
  emit(enc::move(Sz::Q, Rq(w), Rq(D7)));
  emit(enc::aluImm(AluOp::And, Sz::Q, 1, Rq(D7)));
  emit(enc::shiftImm(ShiftOp::Ls, false, Sz::Q, 1, R(w)));
  emit(enc::alu(AluOp::Or, Sz::Q, Rq(D7), R(w)));
  emit(enc::fopEa(enc::F_SMOVE, FFmt::Q, Rq(w), F(dest)));  // rounded once, to single
  fop(enc::F_SADD, dest, dest);                               // doubling is exact
  bind(&done);
}

void MacroAssembler::convertInt64ToFloat32(Register64 src, FloatRegister dest) {
  emit(enc::fopEa(enc::F_SMOVE, FFmt::Q, Rq(dsrc(src.reg)), F(dest)));
}

bool MacroAssembler::convertUInt64ToDoubleNeedsTemp() { return false; }

void MacroAssembler::convertUInt64ToDouble(Register64 src, FloatRegister dest, Register temp) {
  Label done, big;
  Register w = D6;
  movq(src.reg, w);
  emit(enc::unary(UnOp::Tst, Sz::Q, Rq(w)));
  j(Signed, &big);
  emit(enc::fopEa(enc::F_MOVE, FFmt::Q, Rq(w), F(dest)));
  jump(&done);
  bind(&big);
  emit(enc::move(Sz::Q, Rq(w), Rq(D7)));
  emit(enc::aluImm(AluOp::And, Sz::Q, 1, Rq(D7)));
  emit(enc::shiftImm(ShiftOp::Ls, false, Sz::Q, 1, R(w)));
  emit(enc::alu(AluOp::Or, Sz::Q, Rq(D7), R(w)));
  emit(enc::fopEa(enc::F_MOVE, FFmt::Q, Rq(w), F(dest)));
  fop(enc::F_ADD, dest, dest);
  bind(&done);
}

void MacroAssembler::convertInt64ToDouble(Register64 src, FloatRegister dest) {
  emit(enc::fopEa(enc::F_MOVE, FFmt::Q, Rq(dsrc(src.reg)), F(dest)));
}

void MacroAssembler::convertIntPtrToDouble(Register src, FloatRegister dest) {
  convertInt64ToDouble(Register64(src), dest);
}

// FINT under a rounding mode: FPCR bits 5-4 (0 nearest, 1 zero, 2 minus, 3 plus), set for the one
// instruction and back to nearest, the mode JIT code runs in.
template <typename F>
static void WithRounding(MacroAssembler& masm, unsigned mode, F body) {
  masm.emit(enc::moveq(int8_t(mode << 4), Assembler::R(ScratchReg3)));
  masm.emit(enc::fmoveToFpcr(Assembler::R(ScratchReg3)));
  body();
  masm.emit(enc::moveq(0, Assembler::R(ScratchReg3)));
  masm.emit(enc::fmoveToFpcr(Assembler::R(ScratchReg3)));
}

// An integral double in FP7 to an int32: fails outside the int32 range, for NaN, and for a zero
// result from a negative input or -0 (the result would be -0).
static void IntegralToInt32(MacroAssembler& masm, FloatRegister src, Register dest, Label* fail) {
  auto R = [](Register r) { return Assembler::R(r); };
  uint8_t f7 = Assembler::F(ScratchDoubleReg);
  masm.emit(enc::fopEa(enc::F_CMP, FFmt::D, Ea::immediate(mozilla::BitwiseCast<uint64_t>(2147483647.0)), f7));
  masm.fj(Assembler::DoubleGreaterThanOrUnordered, fail);
  masm.emit(enc::fopEa(enc::F_CMP, FFmt::D, Ea::immediate(mozilla::BitwiseCast<uint64_t>(-2147483648.0)), f7));
  masm.fj(Assembler::DoubleLessThan, fail);
  masm.emit(enc::fstore(FFmt::L, f7, Ea::reg(R(ScratchReg2))));  // exact now
  Label nonZero;
  masm.emit(enc::unary(UnOp::Tst, Sz::L, Ea::reg(R(ScratchReg2))));
  masm.j(Assembler::NonZero, &nonZero);
  masm.moveFromDouble(src, ScratchReg3);
  masm.emit(enc::unary(UnOp::Tst, Sz::Q, Ea::reg(R(ScratchReg3))));
  masm.j(Assembler::Signed, fail);
  masm.bind(&nonZero);
  masm.movl(ScratchReg2, dest);
}

void MacroAssembler::floorFloat32ToInt32(FloatRegister src, Register dest, Label* fail) {
  floorDoubleToInt32(src, dest, fail);
}

void MacroAssembler::floorDoubleToInt32(FloatRegister src, Register dest, Label* fail) {
  ScratchDoubleScope scratch(*this);
  WithRounding(*this, 2, [&] { emit(enc::fopReg(enc::F_INT, F(src), F(scratch))); });
  IntegralToInt32(*this, src, dest, fail);
}

void MacroAssembler::ceilFloat32ToInt32(FloatRegister src, Register dest, Label* fail) {
  ceilDoubleToInt32(src, dest, fail);
}

void MacroAssembler::ceilDoubleToInt32(FloatRegister src, Register dest, Label* fail) {
  // ceil of a value in (-1, 0) is -0: IntegralToInt32's sign check fails it
  ScratchDoubleScope scratch(*this);
  WithRounding(*this, 3, [&] { emit(enc::fopReg(enc::F_INT, F(src), F(scratch))); });
  IntegralToInt32(*this, src, dest, fail);
}

void MacroAssembler::roundFloat32ToInt32(FloatRegister src, Register dest, FloatRegister temp,
                                         Label* fail) {
  roundDoubleToInt32(src, dest, temp, fail);
}

void MacroAssembler::roundDoubleToInt32(FloatRegister src, Register dest, FloatRegister temp,
                                        Label* fail) {
  // Math.round: floor(x), plus 1 when x - floor(x) >= 0.5 (x + 0.5 would round
  // 0.49999999999999994 up)
  ScratchDoubleScope scratch(*this);
  MOZ_ASSERT(src.encoding() != temp.encoding());
  WithRounding(*this, 2, [&] { emit(enc::fopReg(enc::F_INT, F(src), F(scratch))); });
  fmoveRR(src, temp);
  fop(enc::F_SUB, scratch, temp);  // the fraction, in [0, 1)
  Label noIncrement;
  emit(enc::fopEa(enc::F_CMP, FFmt::D, imm(mozilla::BitwiseCast<uint64_t>(0.5)), F(temp)));
  fj(DoubleLessThan, &noIncrement);
  emit(enc::fopEa(enc::F_ADD, FFmt::D, imm(mozilla::BitwiseCast<uint64_t>(1.0)), F(scratch)));
  bind(&noIncrement);
  IntegralToInt32(*this, src, dest, fail);
}

void MacroAssembler::truncFloat32ToInt32(FloatRegister src, Register dest, Label* fail) {
  truncDoubleToInt32(src, dest, fail);
}

void MacroAssembler::truncDoubleToInt32(FloatRegister src, Register dest, Label* fail) {
  ScratchDoubleScope scratch(*this);
  emit(enc::fopReg(enc::F_INTRZ, F(src), F(scratch)));
  IntegralToInt32(*this, src, dest, fail);
}

void MacroAssembler::nearbyIntDouble(RoundingMode mode, FloatRegister src, FloatRegister dest) {
  switch (mode) {
    case RoundingMode::TowardsZero:
      emit(enc::fopReg(enc::F_INTRZ, F(src), F(dest)));
      return;
    case RoundingMode::NearestTiesToEven:
      emit(enc::fopReg(enc::F_INT, F(src), F(dest)));
      return;
    case RoundingMode::Down:
      WithRounding(*this, 2, [&] { emit(enc::fopReg(enc::F_INT, F(src), F(dest))); });
      return;
    case RoundingMode::Up:
      WithRounding(*this, 3, [&] { emit(enc::fopReg(enc::F_INT, F(src), F(dest))); });
      return;
  }
  MOZ_CRASH("unexpected mode");
}

void MacroAssembler::nearbyIntFloat32(RoundingMode mode, FloatRegister src, FloatRegister dest) {
  nearbyIntDouble(mode, src, dest);
}

void MacroAssembler::copySignDouble(FloatRegister lhs, FloatRegister rhs, FloatRegister output) {
  // |lhs| with rhs's sign bit, through the bits
  moveFromDouble(lhs, D6);
  moveFromDouble(rhs, D7);
  emit(enc::bitImm(enc::BitOp::Clr, 63, Rq(D6)));
  emit(enc::aluImm(AluOp::And, Sz::Q, mozilla::FloatingPoint<double>::kSignBit, Rq(D7)));
  emit(enc::alu(AluOp::Or, Sz::Q, Rq(D7), R(D6)));
  moveToDouble(D6, output);
}

void MacroAssembler::copySignFloat32(FloatRegister lhs, FloatRegister rhs, FloatRegister output) {
  copySignDouble(lhs, rhs, output);
}

// ===============================================================
// Division with a live register set (no calls: the CPU divides)

void MacroAssembler::flexibleQuotient32(Register lhs, Register rhs, Register dest, bool isUnsigned,
                                        const LiveRegisterSet&) {
  quotient32(lhs, rhs, dest, isUnsigned);
}

void MacroAssembler::flexibleQuotientPtr(Register lhs, Register rhs, Register dest,
                                         bool isUnsigned, const LiveRegisterSet&) {
  quotient64(lhs, rhs, dest, isUnsigned);
}

void MacroAssembler::flexibleRemainder32(Register lhs, Register rhs, Register dest,
                                         bool isUnsigned, const LiveRegisterSet&) {
  remainder32(lhs, rhs, dest, isUnsigned);
}

void MacroAssembler::flexibleRemainderPtr(Register lhs, Register rhs, Register dest,
                                          bool isUnsigned, const LiveRegisterSet&) {
  remainder64(lhs, rhs, dest, isUnsigned);
}

void MacroAssembler::flexibleDivMod32(Register lhs, Register rhs, Register divOutput,
                                      Register remOutput, bool isUnsigned,
                                      const LiveRegisterSet&) {
  MOZ_ASSERT(divOutput != remOutput);
  // both at once: quotient in D6, remainder in D7
  Ea divisor = Rq(rhs);
  emit(enc::move(Sz::L, Rq(lhs), Rq(D6)));
  if (IsAddr(rhs) || rhs == D7) {
    push(rhs);
    emit(enc::divLongRem(!isUnsigned, Sz::L, Ea::disp32(R(StackPointer), 4), R(D6), R(D7)));
    emit(enc::lea(Ea::disp32(R(StackPointer), 8), R(StackPointer)));
  } else {
    emit(enc::divLongRem(!isUnsigned, Sz::L, divisor, R(D6), R(D7)));
  }
  movl(D7, remOutput);
  movl(D6, divOutput);
}

// ===============================================================
// Not yet: WebAssembly (SpiderMonkey has none on big-endian machines) and the JS Atomics on shared
// memory (CAS and CAS.Q can do them; SharedArrayBuffer needs cross-origin isolation in the
// browser, so they come after Baseline).

FaultingCodeOffset MacroAssembler::wasmTrapInstruction() {
  MOZ_CRASH("m68k64: no wasm (wasmTrapInstruction)");
}

void MacroAssembler::wasmBoundsCheck32(Condition cond, Register index,
                                       Register boundsCheckLimit,
                                       Label* label) {
  MOZ_CRASH("m68k64: no wasm (wasmBoundsCheck32)");
}

void MacroAssembler::wasmBoundsCheck32(Condition cond, Register index,
                                       Address boundsCheckLimit, Label* label) {
  MOZ_CRASH("m68k64: no wasm (wasmBoundsCheck32)");
}

void MacroAssembler::wasmBoundsCheck64(Condition cond, Register64 index,
                                       Register64 boundsCheckLimit,
                                       Label* label) {
  MOZ_CRASH("m68k64: no wasm (wasmBoundsCheck64)");
}

void MacroAssembler::wasmBoundsCheck64(Condition cond, Register64 index,
                                       Address boundsCheckLimit, Label* label) {
  MOZ_CRASH("m68k64: no wasm (wasmBoundsCheck64)");
}

void MacroAssembler::wasmTruncateDoubleToUInt32(FloatRegister input,
                                                Register output,
                                                bool isSaturating,
                                                Label* oolEntry) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateDoubleToUInt32)");
}

void MacroAssembler::wasmTruncateFloat32ToUInt32(FloatRegister input,
                                                 Register output,
                                                 bool isSaturating,
                                                 Label* oolEntry) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateFloat32ToUInt32)");
}

void MacroAssembler::wasmTruncateDoubleToInt32(FloatRegister input,
                                               Register output,
                                               bool isSaturating,
                                               Label* oolEntry) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateDoubleToInt32)");
}

void MacroAssembler::wasmTruncateFloat32ToInt32(FloatRegister input,
                                                Register output,
                                                bool isSaturating,
                                                Label* oolEntry) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateFloat32ToInt32)");
}

void MacroAssembler::wasmTruncateDoubleToUInt64(
    FloatRegister input, Register64 output_, bool isSaturating, Label* oolEntry,
    Label* oolRejoin, FloatRegister tempDouble) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateDoubleToUInt64)");
}

void MacroAssembler::wasmTruncateFloat32ToUInt64(
    FloatRegister input, Register64 output_, bool isSaturating, Label* oolEntry,
    Label* oolRejoin, FloatRegister tempFloat) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateFloat32ToUInt64)");
}

void MacroAssembler::wasmTruncateDoubleToInt64(
    FloatRegister input, Register64 output, bool isSaturating, Label* oolEntry,
    Label* oolRejoin, FloatRegister tempDouble) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateDoubleToInt64)");
}

void MacroAssembler::wasmTruncateFloat32ToInt64(
    FloatRegister input, Register64 output, bool isSaturating, Label* oolEntry,
    Label* oolRejoin, FloatRegister tempFloat) {
  MOZ_CRASH("m68k64: no wasm (wasmTruncateFloat32ToInt64)");
}

void MacroAssembler::oolWasmTruncateCheckF32ToI32(
    FloatRegister input, Register output, TruncFlags flags,
    const wasm::TrapSiteDesc& trapSiteDesc, Label* rejoin) {
  MOZ_CRASH("m68k64: no wasm (oolWasmTruncateCheckF32ToI32)");
}

void MacroAssembler::oolWasmTruncateCheckF64ToI32(
    FloatRegister input, Register output, TruncFlags flags,
    const wasm::TrapSiteDesc& trapSiteDesc, Label* rejoin) {
  MOZ_CRASH("m68k64: no wasm (oolWasmTruncateCheckF64ToI32)");
}

void MacroAssembler::oolWasmTruncateCheckF32ToI64(
    FloatRegister input, Register64 output, TruncFlags flags,
    const wasm::TrapSiteDesc& trapSiteDesc, Label* rejoin) {
  MOZ_CRASH("m68k64: no wasm (oolWasmTruncateCheckF32ToI64)");
}

void MacroAssembler::oolWasmTruncateCheckF64ToI64(
    FloatRegister input, Register64 output, TruncFlags flags,
    const wasm::TrapSiteDesc& trapSiteDesc, Label* rejoin) {
  MOZ_CRASH("m68k64: no wasm (oolWasmTruncateCheckF64ToI64)");
}

void MacroAssembler::wasmLoad(const wasm::MemoryAccessDesc& access,
                              Register memoryBase, Register ptr,
                              Register ptrScratch, AnyRegister output) {
  MOZ_CRASH("m68k64: no wasm (wasmLoad)");
}

void MacroAssembler::wasmLoadI64(const wasm::MemoryAccessDesc& access,
                                 Register memoryBase, Register ptr,
                                 Register ptrScratch, Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmLoadI64)");
}

void MacroAssembler::wasmStore(const wasm::MemoryAccessDesc& access,
                               AnyRegister value, Register memoryBase,
                               Register ptr, Register ptrScratch) {
  MOZ_CRASH("m68k64: no wasm (wasmStore)");
}

void MacroAssembler::wasmStoreI64(const wasm::MemoryAccessDesc& access,
                                  Register64 value, Register memoryBase,
                                  Register ptr, Register ptrScratch) {
  MOZ_CRASH("m68k64: no wasm (wasmStoreI64)");
}

void MacroAssembler::enterFakeExitFrameForWasm(Register cxreg, Register scratch,
                                               ExitFrameType type) {
  MOZ_CRASH("m68k64: no wasm (enterFakeExitFrameForWasm)");
}

void MacroAssembler::compareExchange(Scalar::Type type, Synchronization sync,
                                     const Address& mem, Register oldval,
                                     Register newval, Register valueTemp,
                                     Register offsetTemp, Register maskTemp,
                                     Register output) {
  MOZ_CRASH("m68k64: compareExchange not yet (CAS.Q)");
}

void MacroAssembler::compareExchange(Scalar::Type type, Synchronization sync,
                                     const BaseIndex& mem, Register oldval,
                                     Register newval, Register valueTemp,
                                     Register offsetTemp, Register maskTemp,
                                     Register output) {
  MOZ_CRASH("m68k64: compareExchange not yet (CAS.Q)");
}

void MacroAssembler::compareExchange64(Synchronization sync, const Address& mem,
                                       Register64 expect, Register64 replace,
                                       Register64 output) {
  MOZ_CRASH("m68k64: compareExchange64 not yet (CAS.Q)");
}

void MacroAssembler::compareExchange64(Synchronization sync,
                                       const BaseIndex& mem, Register64 expect,
                                       Register64 replace, Register64 output) {
  MOZ_CRASH("m68k64: compareExchange64 not yet (CAS.Q)");
}

void MacroAssembler::wasmCompareExchange(const wasm::MemoryAccessDesc& access,
                                         const Address& mem, Register oldval,
                                         Register newval, Register valueTemp,
                                         Register offsetTemp, Register maskTemp,
                                         Register output) {
  MOZ_CRASH("m68k64: no wasm (wasmCompareExchange)");
}

void MacroAssembler::wasmCompareExchange(const wasm::MemoryAccessDesc& access,
                                         const BaseIndex& mem, Register oldval,
                                         Register newval, Register valueTemp,
                                         Register offsetTemp, Register maskTemp,
                                         Register output) {
  MOZ_CRASH("m68k64: no wasm (wasmCompareExchange)");
}

void MacroAssembler::wasmCompareExchange64(const wasm::MemoryAccessDesc& access,
                                           const Address& mem,
                                           Register64 expect,
                                           Register64 replace,
                                           Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmCompareExchange64)");
}

void MacroAssembler::wasmCompareExchange64(const wasm::MemoryAccessDesc& access,
                                           const BaseIndex& mem,
                                           Register64 expect,
                                           Register64 replace,
                                           Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmCompareExchange64)");
}

void MacroAssembler::atomicExchange(Scalar::Type type, Synchronization sync,
                                    const Address& mem, Register value,
                                    Register valueTemp, Register offsetTemp,
                                    Register maskTemp, Register output) {
  MOZ_CRASH("m68k64: atomicExchange not yet (CAS.Q)");
}

void MacroAssembler::atomicExchange(Scalar::Type type, Synchronization sync,
                                    const BaseIndex& mem, Register value,
                                    Register valueTemp, Register offsetTemp,
                                    Register maskTemp, Register output) {
  MOZ_CRASH("m68k64: atomicExchange not yet (CAS.Q)");
}

void MacroAssembler::atomicExchange64(Synchronization sync, const Address& mem,
                                      Register64 value, Register64 output) {
  MOZ_CRASH("m68k64: atomicExchange64 not yet (CAS.Q)");
}

void MacroAssembler::atomicExchange64(Synchronization sync,
                                      const BaseIndex& mem, Register64 value,
                                      Register64 output) {
  MOZ_CRASH("m68k64: atomicExchange64 not yet (CAS.Q)");
}

void MacroAssembler::wasmAtomicExchange(const wasm::MemoryAccessDesc& access,
                                        const Address& mem, Register value,
                                        Register valueTemp, Register offsetTemp,
                                        Register maskTemp, Register output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicExchange)");
}

void MacroAssembler::wasmAtomicExchange(const wasm::MemoryAccessDesc& access,
                                        const BaseIndex& mem, Register value,
                                        Register valueTemp, Register offsetTemp,
                                        Register maskTemp, Register output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicExchange)");
}

void MacroAssembler::atomicFetchOp(Scalar::Type type, Synchronization sync,
                                   AtomicOp op, Register value,
                                   const Address& mem, Register valueTemp,
                                   Register offsetTemp, Register maskTemp,
                                   Register output) {
  MOZ_CRASH("m68k64: atomicFetchOp not yet (CAS.Q)");
}

void MacroAssembler::atomicFetchOp(Scalar::Type type, Synchronization sync,
                                   AtomicOp op, Register value,
                                   const BaseIndex& mem, Register valueTemp,
                                   Register offsetTemp, Register maskTemp,
                                   Register output) {
  MOZ_CRASH("m68k64: atomicFetchOp not yet (CAS.Q)");
}

void MacroAssembler::atomicFetchOp64(Synchronization sync, AtomicOp op,
                                     Register64 value, const Address& mem,
                                     Register64 temp, Register64 output) {
  MOZ_CRASH("m68k64: atomicFetchOp64 not yet (CAS.Q)");
}

void MacroAssembler::atomicFetchOp64(Synchronization sync, AtomicOp op,
                                     Register64 value, const BaseIndex& mem,
                                     Register64 temp, Register64 output) {
  MOZ_CRASH("m68k64: atomicFetchOp64 not yet (CAS.Q)");
}

void MacroAssembler::atomicEffectOp64(Synchronization sync, AtomicOp op,
                                      Register64 value, const Address& mem,
                                      Register64 temp) {
  MOZ_CRASH("m68k64: atomicEffectOp64 not yet (CAS.Q)");
}

void MacroAssembler::atomicEffectOp64(Synchronization sync, AtomicOp op,
                                      Register64 value, const BaseIndex& mem,
                                      Register64 temp) {
  MOZ_CRASH("m68k64: atomicEffectOp64 not yet (CAS.Q)");
}

void MacroAssembler::wasmAtomicFetchOp(const wasm::MemoryAccessDesc& access,
                                       AtomicOp op, Register value,
                                       const Address& mem, Register valueTemp,
                                       Register offsetTemp, Register maskTemp,
                                       Register output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicFetchOp)");
}

void MacroAssembler::wasmAtomicFetchOp(const wasm::MemoryAccessDesc& access,
                                       AtomicOp op, Register value,
                                       const BaseIndex& mem, Register valueTemp,
                                       Register offsetTemp, Register maskTemp,
                                       Register output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicFetchOp)");
}

void MacroAssembler::wasmAtomicEffectOp(const wasm::MemoryAccessDesc& access,
                                        AtomicOp op, Register value,
                                        const Address& mem, Register valueTemp,
                                        Register offsetTemp,
                                        Register maskTemp) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicEffectOp)");
}

void MacroAssembler::wasmAtomicEffectOp(const wasm::MemoryAccessDesc& access,
                                        AtomicOp op, Register value,
                                        const BaseIndex& mem,
                                        Register valueTemp, Register offsetTemp,
                                        Register maskTemp) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicEffectOp)");
}

void MacroAssembler::wasmAtomicExchange64(const wasm::MemoryAccessDesc& access,
                                          const Address& mem, Register64 src,
                                          Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicExchange64)");
}

void MacroAssembler::wasmAtomicExchange64(const wasm::MemoryAccessDesc& access,
                                          const BaseIndex& mem, Register64 src,
                                          Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicExchange64)");
}

void MacroAssembler::wasmAtomicFetchOp64(const wasm::MemoryAccessDesc& access,
                                         AtomicOp op, Register64 value,
                                         const Address& mem, Register64 temp,
                                         Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicFetchOp64)");
}

void MacroAssembler::wasmAtomicFetchOp64(const wasm::MemoryAccessDesc& access,
                                         AtomicOp op, Register64 value,
                                         const BaseIndex& mem, Register64 temp,
                                         Register64 output) {
  MOZ_CRASH("m68k64: no wasm (wasmAtomicFetchOp64)");
}

void MacroAssembler::compareExchangeJS(Scalar::Type arrayType,
                                       Synchronization sync, const Address& mem,
                                       Register oldval, Register newval,
                                       Register valueTemp, Register offsetTemp,
                                       Register maskTemp, Register temp,
                                       AnyRegister output) {
  MOZ_CRASH("m68k64: compareExchangeJS not yet (CAS.Q)");
}

void MacroAssembler::compareExchangeJS(Scalar::Type arrayType,
                                       Synchronization sync,
                                       const BaseIndex& mem, Register oldval,
                                       Register newval, Register valueTemp,
                                       Register offsetTemp, Register maskTemp,
                                       Register temp, AnyRegister output) {
  MOZ_CRASH("m68k64: compareExchangeJS not yet (CAS.Q)");
}

void MacroAssembler::atomicExchangeJS(Scalar::Type arrayType,
                                      Synchronization sync, const Address& mem,
                                      Register value, Register valueTemp,
                                      Register offsetTemp, Register maskTemp,
                                      Register temp, AnyRegister output) {
  MOZ_CRASH("m68k64: atomicExchangeJS not yet (CAS.Q)");
}

void MacroAssembler::atomicExchangeJS(Scalar::Type arrayType,
                                      Synchronization sync,
                                      const BaseIndex& mem, Register value,
                                      Register valueTemp, Register offsetTemp,
                                      Register maskTemp, Register temp,
                                      AnyRegister output) {
  MOZ_CRASH("m68k64: atomicExchangeJS not yet (CAS.Q)");
}

void MacroAssembler::atomicFetchOpJS(Scalar::Type arrayType,
                                     Synchronization sync, AtomicOp op,
                                     Register value, const Address& mem,
                                     Register valueTemp, Register offsetTemp,
                                     Register maskTemp, Register temp,
                                     AnyRegister output) {
  MOZ_CRASH("m68k64: atomicFetchOpJS not yet (CAS.Q)");
}

void MacroAssembler::atomicFetchOpJS(Scalar::Type arrayType,
                                     Synchronization sync, AtomicOp op,
                                     Register value, const BaseIndex& mem,
                                     Register valueTemp, Register offsetTemp,
                                     Register maskTemp, Register temp,
                                     AnyRegister output) {
  MOZ_CRASH("m68k64: atomicFetchOpJS not yet (CAS.Q)");
}

void MacroAssembler::atomicEffectOpJS(Scalar::Type arrayType,
                                      Synchronization sync, AtomicOp op,
                                      Register value, const BaseIndex& mem,
                                      Register valueTemp, Register offsetTemp,
                                      Register maskTemp) {
  MOZ_CRASH("m68k64: atomicEffectOpJS not yet (CAS.Q)");
}

void MacroAssembler::atomicEffectOpJS(Scalar::Type arrayType,
                                      Synchronization sync, AtomicOp op,
                                      Register value, const Address& mem,
                                      Register valueTemp, Register offsetTemp,
                                      Register maskTemp) {
  MOZ_CRASH("m68k64: atomicEffectOpJS not yet (CAS.Q)");
}

void MacroAssembler::wasmMarkCallAsSlow() {
  MOZ_CRASH("m68k64: no wasm (wasmMarkCallAsSlow)");
}

void MacroAssembler::wasmCheckSlowCallsite(Register ra_, Label* notSlow,
                                           Register temp1, Register temp2) {
  MOZ_CRASH("m68k64: no wasm (wasmCheckSlowCallsite)");
}

CodeOffset MacroAssembler::wasmMarkedSlowCall(const wasm::CallSiteDesc& desc,
                                              const Register reg) {
  MOZ_CRASH("m68k64: no wasm (wasmMarkedSlowCall)");
}

//}}} check_macroassembler_style
