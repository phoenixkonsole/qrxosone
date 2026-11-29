/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/*
 * The 68100EC64's MacroAssembler, platform half (docs/armithlon/m68k64-jit.md).
 *
 * Data and address registers: SpiderMonkey sees one class of 32 general registers. Arithmetic,
 * logic and shifts work on data registers; when the destination is an address register the
 * operation runs in D6 (ScratchReg2) and MOVEA.Q copies the result over (MOVEA leaves the flags).
 * A data register as the base of an address is (bd32,ZA,Dn.L), which the CPU takes in full 64
 * bits, so loads and stores need no copy.
 *
 * 32-bit values in 64-bit registers follow x64's rule: the upper half is zero. .L writes to a data
 * register clear it; MOVEQ sign-extends, so 32-bit constants use it only when they are positive.
 *
 * The scratch registers: D5 (ScratchReg: ScratchRegisterScope, the tag of ScratchTagScope, the
 * composite operations here), D6 and D7 (the single operations' own: D6 is where an operation on an
 * address register runs, D7 an operand on its way; any single operation may clobber both), A15
 * (addresses this class forms).
 */

#ifndef jit_m68k64_MacroAssembler_m68k64_h
#define jit_m68k64_MacroAssembler_m68k64_h

#include "jit/m68k64/Assembler-m68k64.h"
#include "jit/MoveResolver.h"
#include "js/HeapAPI.h"
#include "wasm/WasmBuiltins.h"
#include "wasm/WasmCodegenTypes.h"

namespace js {
namespace jit {

struct ImmShiftedTag : public ImmWord {
  explicit ImmShiftedTag(JSValueType type)
      : ImmWord(uintptr_t(JSVAL_TYPE_TO_SHIFTED_TAG(type))) {}
};

struct ImmTag : public Imm32 {
  explicit ImmTag(JSValueTag tag) : Imm32(tag) {}
};

// As on x64: the tag of splitTagForTest goes to the scratch register.
class ScratchTagScope : public ScratchRegisterScope {
 public:
  ScratchTagScope(MacroAssembler& masm, const ValueOperand&) : ScratchRegisterScope(masm) {}
};

class ScratchTagScopeRelease {
  ScratchTagScope* ts_;

 public:
  explicit ScratchTagScopeRelease(ScratchTagScope* ts) : ts_(ts) { ts_->release(); }
  ~ScratchTagScopeRelease() { ts_->reacquire(); }
};

class MacroAssemblerM68k64 : public Assembler {
 public:
  using Ea = m68k64enc::Ea;
  using Sz = m68k64enc::Size;
  using AluOp = m68k64enc::AluOp;
  using ShiftOp = m68k64enc::ShiftOp;
  using UnOp = m68k64enc::UnOp;
  using FOp = m68k64enc::FOp;
  using FFmt = m68k64enc::FFmt;

  MacroAssembler& asMasm();
  const MacroAssembler& asMasm() const;

  MoveResolver moveResolver_;

  // An offset of a 32-bit payload in a Value in memory (big endian: the low half is at +4).
  static constexpr int32_t PayloadOffset = 4;

 protected:
  // ---- registers of the other kind

  static Ea Rq(Register r) { return Ea::reg(R(r)); }
  // The data register an operation writes: dest itself, or D6 for an address register.
  static Register dwork(Register dest) { return IsAddr(dest) ? ScratchReg2 : dest; }
  void dfinish(Register dest) {
    if (IsAddr(dest)) {
      emit(m68k64enc::move(Sz::Q, Rq(ScratchReg2), Rq(dest)));  // MOVEA.Q: flags kept
    }
  }
  // r as a data register (an address register is copied to D7).
  Register dsrc(Register r) {
    if (!IsAddr(r)) {
      return r;
    }
    emit(m68k64enc::move(Sz::Q, Rq(r), Rq(ScratchReg3)));
    return ScratchReg3;
  }
  // r as an address register (a data register is copied to A15).
  Register asrc(Register r) {
    if (IsAddr(r)) {
      return r;
    }
    emit(m68k64enc::move(Sz::Q, Rq(r), Rq(ScratchAddrReg)));
    return ScratchAddrReg;
  }
  static bool eaUses(const Ea& e, Register r) {
    return (e.kind != Ea::Imm && e.kind != Ea::Abs && e.kind != Ea::PcRel && e.base == R(r)) ||
           (e.kind == Ea::Index && e.index == R(r));
  }

 public:
  // ---- moves, loads and stores (the m68k64 primitives the rest builds on)

  // 64-bit register copy.
  void movq(Register src, Register dest) {
    if (src != dest) {
      emit(m68k64enc::move(Sz::Q, Rq(src), Rq(dest)));
    }
  }
  // 32-bit register copy, zero-extending.
  void movl(Register src, Register dest) {
    if (!IsAddr(dest)) {
      emit(m68k64enc::move(Sz::L, Rq(src), Rq(dest)));
      return;
    }
    emit(m68k64enc::move(Sz::L, Rq(src), Rq(ScratchReg2)));
    dfinish(dest);
  }
  // A constant into a register: 64 bits (sign-extended forms where they give the same value).
  void movImm64(uint64_t v, Register dest) { emit(m68k64enc::moveImm(v, R(dest))); }
  // A 32-bit constant, zero-extended.
  void movImm32(uint32_t v, Register dest) {
    if (!IsAddr(dest)) {
      if (v <= 127) {
        emit(m68k64enc::moveq(int8_t(v), R(dest)));
      } else {
        emit(m68k64enc::move(Sz::L, imm(v), Rq(dest)));
      }
      return;
    }
    if (int32_t(v) >= 0) {
      emit(m68k64enc::move(Sz::L, imm(v), Rq(dest)));  // MOVEA.L: sign extension is zero here
    } else {
      emit(m68k64enc::move(Sz::Q, imm(uint64_t(v)), Rq(dest)));
    }
  }
  // A patchable 64-bit constant: always MOVE.Q #imm64, the value in the last 8 bytes.
  CodeOffset movWithPatch64(uint64_t v, Register dest) {
    emit(m68k64enc::move(Sz::Q, imm(v), Rq(dest)));
    return CodeOffset(currentOffset());
  }

  // Load of `s` bytes, zero- or sign-extended (to 32 bits for B and W, as int32 values are kept; to
  // 64 bits for L when signExtend).
  void loadSized(Sz s, const Ea& src, Register dest, bool signExtend);
  void storeSized(Sz s, Register src, const Ea& dest);
  void storeImmSized(Sz s, uint64_t v, const Ea& dest);

  // dest = dest op src, at size s (L: 32-bit result, upper half cleared; Q: 64-bit).
  void aluReg(AluOp op, Sz s, const Ea& src, Register dest);
  void aluImmReg(AluOp op, Sz s, uint64_t v, Register dest);
  // memory op= register or constant
  void aluToMem(AluOp op, Sz s, Register src, const Ea& dest);
  void aluImmToMem(AluOp op, Sz s, uint64_t v, const Ea& dest);
  // flags of lhs - rhs, at size s
  void cmpReg(Sz s, Register lhs, const Ea& rhs);
  void cmpImm(Sz s, const Ea& lhs, uint64_t v);
  // flags of lhs & rhs (N, Z; V and C cleared)
  void testReg(Sz s, Register lhs, const Ea& rhs);
  void testImm(Sz s, const Ea& lhs, uint64_t v);
  void unaryReg(UnOp op, Sz s, Register dest);
  // shifts: count masked to the operand size (31 or 63), as JS and Wasm want
  void shiftByImm(ShiftOp op, bool left, Sz s, unsigned count, Register dest);
  void shiftByReg(ShiftOp op, bool left, Sz s, Register count, Register dest);
  // Scc into a 0/1 int32
  void setCC(Condition cond, Register dest);
  void setFCC(DoubleCondition cond, Register dest);

  // ---- more single operations, for the inline half
  // src extended from `from` (B, W, L; sign) to `to` (L: an int32, upper half zero; Q)
  void extendTo(Register src, Register dest, Sz from, Sz to);
  void byteSwap(Register reg, Sz s, bool signExtend);
  CodeOffset sub32FromStackPtrWithPatchImpl(Register dest);
  void patchSub32FromStackPtrImpl(CodeOffset offset, Imm32 imm);
  // dest = dest * src (L: the low 32 bits; Q: 64 bits); V set when the product does not fit
  void mulTo(bool isSigned, Sz s, const Ea& src, Register dest);
  Ea mulSrc(Register r) { return Rq(r); }
  Ea mulSrc(Imm32 v) { return imm(uint32_t(v.value)); }
  Ea mulSrc(const Address& a) { return ea(a); }
  // dest = lhs / rhs or lhs % rhs; rhs is not zero (the caller checks)
  void divTo(bool isSigned, Sz s, Register lhs, Register rhs, Register dest, bool remainder);
  void minMax(Sz s, Register lhs, const Ea& rhs, Register dest, bool isMax);
  void minMaxFloat(FloatRegister other, FloatRegister srcDest, bool handleNaN, bool isMax);
  void rotateBy(Register count, Register input, Register dest, bool left, Sz s);
  void countLeadingZeros(Register src, Register dest, Sz s, bool knownNotZero);
  void countTrailingZeros(Register src, Register dest, Sz s, bool knownNotZero);
  void popCount(Register input, Register output, Register tmp, Sz s);
  // flags of lhs - rhs
  void cmp32(Register lhs, Register rhs) { cmpReg(Sz::L, lhs, Rq(rhs)); }
  void cmp32(Register lhs, Imm32 rhs) { cmpImm(Sz::L, Rq(lhs), uint32_t(rhs.value)); }
  void cmp32(Register lhs, const Address& rhs) { cmpReg(Sz::L, lhs, ea(rhs)); }
  void cmp32(const Address& lhs, Register rhs) { cmpMemReg(Sz::L, ea(lhs), rhs); }
  void cmp32(const Address& lhs, Imm32 rhs) { cmpImm(Sz::L, ea(lhs), uint32_t(rhs.value)); }
  void cmp32(const BaseIndex& lhs, Imm32 rhs) { cmpImm(Sz::L, ea(lhs), uint32_t(rhs.value)); }
  void cmp32(const BaseIndex& lhs, Register rhs) { cmpMemReg(Sz::L, ea(lhs), rhs); }
  void cmp32(const AbsoluteAddress& lhs, Register rhs) { cmpMemReg(Sz::L, absEa(lhs.addr), rhs); }
  void cmp32(const AbsoluteAddress& lhs, Imm32 rhs) {
    cmpImm(Sz::L, absEa(lhs.addr), uint32_t(rhs.value));
  }
  void cmpPtr(Register lhs, Register rhs) { cmpReg(Sz::Q, lhs, Rq(rhs)); }
  void cmpPtr(Register lhs, Imm32 rhs) { cmpImm(Sz::Q, Rq(lhs), uint64_t(int64_t(rhs.value))); }
  void cmpPtr(Register lhs, ImmWord rhs) { cmpImm(Sz::Q, Rq(lhs), rhs.value); }
  void cmpPtr(Register lhs, ImmPtr rhs) { cmpImm(Sz::Q, Rq(lhs), uint64_t(uintptr_t(rhs.value))); }
  void cmpPtr(Register lhs, ImmGCPtr rhs);
  void cmpPtr(Register lhs, const Address& rhs) { cmpReg(Sz::Q, lhs, ea(rhs)); }
  void cmpPtr(const Address& lhs, Register rhs) { cmpMemReg(Sz::Q, ea(lhs), rhs); }
  void cmpPtr(const Address& lhs, ImmWord rhs) { cmpImm(Sz::Q, ea(lhs), rhs.value); }
  void cmpPtr(const Address& lhs, ImmPtr rhs) {
    cmpImm(Sz::Q, ea(lhs), uint64_t(uintptr_t(rhs.value)));
  }
  void cmpPtr(const Address& lhs, ImmGCPtr rhs);
  void cmpPtr(const Address& lhs, Imm32 rhs) {
    cmpImm(Sz::Q, ea(lhs), uint64_t(int64_t(rhs.value)));
  }
  void cmpPtr(const BaseIndex& lhs, Register rhs) { cmpMemReg(Sz::Q, ea(lhs), rhs); }
  void cmpPtr(const BaseIndex& lhs, ImmWord rhs) { cmpImm(Sz::Q, ea(lhs), rhs.value); }
  void cmpPtr(const AbsoluteAddress& lhs, Register rhs) { cmpMemReg(Sz::Q, absEa(lhs.addr), rhs); }
  void cmpPtr(const AbsoluteAddress& lhs, ImmWord rhs) {
    cmpImm(Sz::Q, absEa(lhs.addr), rhs.value);
  }
  void cmpPtr(const ValueOperand& lhs, Register rhs) { cmpPtr(lhs.valueReg(), rhs); }
  // flags of memory - register (the memory operand through D6)
  void cmpMemReg(Sz s, const Ea& lhs, Register rhs) {
    loadSized(s == Sz::Q ? Sz::Q : s, lhs, ScratchReg2, false);
    cmpReg(s, ScratchReg2, Rq(rhs));
  }
  // flags of lhs & rhs
  void test32(Register lhs, Register rhs) { testReg(Sz::L, lhs, Rq(rhs)); }
  void test32(Register lhs, Imm32 rhs) { testImm(Sz::L, Rq(lhs), uint32_t(rhs.value)); }
  void test32(const Address& lhs, Imm32 rhs) { testImm(Sz::L, ea(lhs), uint32_t(rhs.value)); }
  void test32(const AbsoluteAddress& lhs, Imm32 rhs) {
    testImm(Sz::L, absEa(lhs.addr), uint32_t(rhs.value));
  }
  void testPtr(Register lhs, Register rhs) { testReg(Sz::Q, lhs, Rq(rhs)); }
  void testPtr(Register lhs, Imm32 rhs) { testImm(Sz::Q, Rq(lhs), uint64_t(int64_t(rhs.value))); }
  void testPtr(Register lhs, ImmWord rhs) { testImm(Sz::Q, Rq(lhs), rhs.value); }
  void testPtr(const Address& lhs, Imm32 rhs) {
    testImm(Sz::Q, ea(lhs), uint64_t(int64_t(rhs.value)));
  }
  // dest op= src with the flags of the result (an address register's operation runs in D6)
  void aluFlagsEa(AluOp op, Sz s, const Ea& src, Register dest);
  void aluFlags(AluOp op, Sz s, Register src, Register dest) { aluFlagsEa(op, s, Rq(src), dest); }
  void aluFlags(AluOp op, Sz s, Imm32 src, Register dest) {
    aluFlagsEa(op, s, imm(s == Sz::Q ? uint64_t(int64_t(src.value)) : uint32_t(src.value)), dest);
  }
  void aluFlags(AluOp op, Sz s, ImmWord src, Register dest) { aluFlagsEa(op, s, imm(src.value), dest); }
  void aluFlags(AluOp op, Sz s, const Address& src, Register dest) {
    aluFlagsEa(op, s, ea(src), dest);
  }
  void aluFlags(AluOp op, Sz s, const AbsoluteAddress& src, Register dest) {
    aluFlagsEa(op, s, absEa(src.addr), dest);
  }
  // FCMP rhs,lhs: the FPU's flags of lhs - rhs
  void compareFloat(FloatRegister lhs, FloatRegister rhs) {
    emit(m68k64enc::fopReg(m68k64enc::F_CMP, F(rhs), F(lhs)));
  }
  void truncateDoubleModUint32(FloatRegister src, Register dest, Label* fail);
  void truncateDoubleToInt32(FloatRegister src, Register dest, Label* fail);
  static Address ToPayloadOf(const Address& a) { return Address(a.base, a.offset + PayloadOffset); }
  static BaseIndex ToPayloadOf(const BaseIndex& a) {
    return BaseIndex(a.base, a.index, a.scale, a.offset + PayloadOffset);
  }

  // ---- the FPU
  void fmoveRR(FloatRegister src, FloatRegister dest) {
    if (src.encoding() != dest.encoding()) {
      emit(m68k64enc::fopReg(m68k64enc::F_MOVE, F(src), F(dest)));
    }
  }
  void fop(FOp op, FloatRegister src, FloatRegister dest) {
    emit(m68k64enc::fopReg(op, F(src), F(dest)));
  }
  void fopMem(FOp op, FFmt fmt, const Ea& src, FloatRegister dest) {
    emit(m68k64enc::fopEa(op, fmt, src, F(dest)));
  }
  void fstoreMem(FFmt fmt, FloatRegister src, const Ea& dest) {
    emit(m68k64enc::fstore(fmt, F(src), dest));
  }
  // The raw bits of a double into a data register and back (FMOVE.D Dn).
  void moveFromDouble(FloatRegister src, Register dest) {
    Register w = dwork(dest);
    fstoreMem(FFmt::D, src, Rq(w));
    dfinish(dest);
  }
  void moveToDouble(Register src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::D, Rq(dsrc(src)), dest);
  }
  void moveFromFloat32(FloatRegister src, Register dest) {
    Register w = dwork(dest);
    fstoreMem(FFmt::S, src, Rq(w));  // .S into Dn writes the low 32 bits
    emit(m68k64enc::move(Sz::L, Rq(w), Rq(w)));  // and clears the upper half
    dfinish(dest);
  }
  void moveToFloat32(Register src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::S, Rq(dsrc(src)), dest);
  }

  // ---- the none-backend interface, x64's shapes

  size_t numCodeLabels() const { return codeLabels_.length(); }
  CodeLabel codeLabel(size_t i) { return codeLabels_[i]; }

  void flushBuffer() {}
  void assertNoGCThings() const {}

  static bool SupportsFloatingPoint() { return true; }
  static bool SupportsUnalignedAccesses() { return true; }
  static bool SupportsFastUnalignedFPAccesses() { return true; }
  static bool SupportsFloat64To16() { return false; }
  static bool SupportsFloat32To16() { return false; }

  void checkStackAlignment();

  void abiret() { emit(m68k64enc::rts()); }
  void retn(Imm32 n);

  // jumps and calls
  void jump(Label* label) { jmp(label); }
  void jump(JitCode* code) { jumpTo(ImmPtr(code->raw()), RelocationKind::JITCODE); }
  void jump(TrampolinePtr code) { jumpTo(ImmPtr(code.value), RelocationKind::HARDCODED); }
  void jump(ImmPtr ptr) { jumpTo(ptr, RelocationKind::HARDCODED); }
  void jump(Register reg) { emit(m68k64enc::jmp(Ea::ind(R(asrc(reg))))); }
  void jump(const Address& addr) {
    loadSized(Sz::Q, ea(addr), ScratchAddrReg, false);
    emit(m68k64enc::jmp(Ea::ind(R(ScratchAddrReg))));
  }

  // ---- Values

  void moveValue(const ValueOperand& src, const ValueOperand& dest) {
    movq(src.valueReg(), dest.valueReg());
  }
  void moveValue(const Value& val, Register dest) {
    movWithPatch64(val.asRawBits(), dest);
    writeDataRelocation(val);
  }

  void storeValue(ValueOperand val, const Address& dest) {
    storeSized(Sz::Q, val.valueReg(), ea(dest));
  }
  void storeValue(ValueOperand val, const BaseIndex& dest) {
    storeSized(Sz::Q, val.valueReg(), ea(dest));
  }
  template <typename T>
  void storeValue(JSValueType type, Register reg, const T& dest) {
    ScratchRegisterScope scratch(asMasm());
    boxValue(type, reg, scratch);
    storeSized(Sz::Q, scratch, ea(dest));
  }
  template <typename T>
  void storeValue(const Value& val, const T& dest) {
    if (val.isGCThing()) {
      ScratchRegisterScope scratch(asMasm());
      movWithPatch64(val.asRawBits(), scratch);
      writeDataRelocation(val);
      storeSized(Sz::Q, scratch, ea(dest));
    } else {
      storeImmSized(Sz::Q, val.asRawBits(), ea(dest));
    }
  }
  void storeValue(const Address& src, const Address& dest, Register temp) {
    loadSized(Sz::Q, ea(src), temp, false);
    storeSized(Sz::Q, temp, ea(dest));
  }
  void storePrivateValue(Register src, const Address& dest) {
    storeSized(Sz::Q, src, ea(dest));
  }
  void storePrivateValue(ImmGCPtr imm, const Address& dest);

  void loadValue(const Address& src, ValueOperand val) {
    loadSized(Sz::Q, ea(src), val.valueReg(), false);
  }
  void loadValue(const BaseIndex& src, ValueOperand val) {
    loadSized(Sz::Q, ea(src), val.valueReg(), false);
  }
  void loadUnalignedValue(const Address& src, ValueOperand dest) { loadValue(src, dest); }

  void tagValue(JSValueType type, Register payload, ValueOperand dest);
  void boxValue(JSValueType type, Register src, Register dest);
  void boxValue(Register type, Register src, Register dest);

  void pushValue(ValueOperand val) { push(val.valueReg()); }
  void popValue(ValueOperand val) { pop(val.valueReg()); }
  void pushValue(const Value& val) {
    if (val.isGCThing()) {
      ScratchRegisterScope scratch(asMasm());
      movWithPatch64(val.asRawBits(), scratch);
      writeDataRelocation(val);
      push(scratch);
    } else {
      push(ImmWord(val.asRawBits()));
    }
  }
  void pushValue(JSValueType type, Register reg) {
    ScratchRegisterScope scratch(asMasm());
    boxValue(type, reg, scratch);
    push(scratch);
  }
  void pushValue(const Address& addr) { push(addr); }
  void pushValue(const BaseIndex& addr, Register scratch) {
    emit(m68k64enc::move(Sz::Q, ea(addr), Ea::preDec(R(StackPointer))));
  }

  // The tag: bits 63-47 of a Value, as a 17-bit number (SWAP.Q, then 15 more bits).
  void splitTag(Register src, Register dest);
  void splitTag(const ValueOperand& operand, Register dest) { splitTag(operand.valueReg(), dest); }
  void splitTag(const Address& operand, Register dest) {
    loadSized(Sz::Q, ea(operand), dest, false);
    splitTag(dest, dest);
  }
  void splitTag(const BaseIndex& operand, Register dest) {
    loadSized(Sz::Q, ea(operand), dest, false);
    splitTag(dest, dest);
  }
  void splitTagForTest(const ValueOperand& value, ScratchTagScope& tag) { splitTag(value, tag); }
  void cmpTag(const ValueOperand& operand, ImmTag tag) {
    ScratchTagScope reg(asMasm(), operand);
    splitTagForTest(operand, reg);
    cmpImm(Sz::L, Rq(reg), uint32_t(tag.value));
  }

  // The upper 32 bits of a Value whose payload fits in 32 bits (int32, boolean, undefined, null,
  // magic): the tag shifted by 15. A compare with it tests the type of a Value in memory in one
  // instruction (the upper half is at the lower address).
  static uint32_t Upper32OfTag(JSValueTag tag) { return uint32_t(tag) << (JSVAL_TAG_SHIFT - 32); }

  // ---- type tests on a tag register (Equal/NotEqual and the ranges, as x64)
  Condition testUndefined(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_UNDEFINED);
    return cond;
  }
  Condition testInt32(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_INT32);
    return cond;
  }
  Condition testBoolean(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_BOOLEAN);
    return cond;
  }
  Condition testNull(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_NULL);
    return cond;
  }
  Condition testString(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_STRING);
    return cond;
  }
  Condition testSymbol(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_SYMBOL);
    return cond;
  }
  Condition testBigInt(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_BIGINT);
    return cond;
  }
  Condition testObject(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_OBJECT);
    return cond;
  }
  Condition testDouble(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_MAX_DOUBLE);
    return cond == Equal ? BelowOrEqual : Above;
  }
  Condition testNumber(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JS::detail::ValueUpperInclNumberTag);
    return cond == Equal ? BelowOrEqual : Above;
  }
  Condition testGCThing(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JS::detail::ValueLowerInclGCThingTag);
    return cond == Equal ? AboveOrEqual : Below;
  }
  Condition testMagic(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JSVAL_TAG_MAGIC);
    return cond;
  }
  Condition testError(Condition cond, Register tag) { return testMagic(cond, tag); }
  Condition testPrimitive(Condition cond, Register tag) {
    MOZ_ASSERT(cond == Equal || cond == NotEqual);
    cmpImm(Sz::L, Rq(tag), JS::detail::ValueUpperExclPrimitiveTag);
    return cond == Equal ? Below : AboveOrEqual;
  }

  // ---- on a ValueOperand: the tag into the scratch register
#define M68K64_TEST_VALUE(Name)                                         \
  Condition Name(Condition cond, const ValueOperand& src) {             \
    ScratchRegisterScope scratch(asMasm());                             \
    splitTag(src, scratch);                                             \
    return Name(cond, scratch);                                         \
  }                                                                     \
  Condition Name(Condition cond, const Address& src) {                  \
    ScratchRegisterScope scratch(asMasm());                             \
    splitTag(src, scratch);                                             \
    return Name(cond, scratch);                                         \
  }                                                                     \
  Condition Name(Condition cond, const BaseIndex& src) {                \
    ScratchRegisterScope scratch(asMasm());                             \
    splitTag(src, scratch);                                             \
    return Name(cond, scratch);                                         \
  }
  M68K64_TEST_VALUE(testUndefined)
  M68K64_TEST_VALUE(testInt32)
  M68K64_TEST_VALUE(testBoolean)
  M68K64_TEST_VALUE(testNull)
  M68K64_TEST_VALUE(testString)
  M68K64_TEST_VALUE(testSymbol)
  M68K64_TEST_VALUE(testBigInt)
  M68K64_TEST_VALUE(testObject)
  M68K64_TEST_VALUE(testDouble)
  M68K64_TEST_VALUE(testNumber)
  M68K64_TEST_VALUE(testGCThing)
  M68K64_TEST_VALUE(testMagic)
  M68K64_TEST_VALUE(testPrimitive)
#undef M68K64_TEST_VALUE
  Condition testError(Condition cond, const ValueOperand& src) { return testMagic(cond, src); }

  Condition isMagic(Condition cond, const ValueOperand& src, JSWhyMagic why) {
    uint64_t magic = MagicValue(why).asRawBits();
    ScratchRegisterScope scratch(asMasm());
    movImm64(magic, scratch);
    cmpReg(Sz::Q, src.valueReg(), Rq(scratch));
    return cond;
  }

  void testNullSet(Condition cond, const ValueOperand& value, Register dest) {
    cond = testNull(cond, value);
    setCC(cond, dest);
  }
  void testObjectSet(Condition cond, const ValueOperand& value, Register dest) {
    cond = testObject(cond, value);
    setCC(cond, dest);
  }
  void testUndefinedSet(Condition cond, const ValueOperand& value, Register dest) {
    cond = testUndefined(cond, value);
    setCC(cond, dest);
  }

  // ---- boxing and unboxing
  void boxDouble(FloatRegister src, const ValueOperand& dest, FloatRegister) {
    moveFromDouble(src, dest.valueReg());
  }
  void boxNonDouble(JSValueType type, Register src, const ValueOperand& dest) {
    boxValue(type, src, dest.valueReg());
  }
  void boxNonDouble(Register type, Register src, const ValueOperand& dest) {
    boxValue(type, src, dest.valueReg());
  }

  // The payload of an int32 or boolean: the low 32 bits (at +4 in memory).
  void unboxInt32(const ValueOperand& src, Register dest) { movl(src.valueReg(), dest); }
  void unboxInt32(const Address& src, Register dest) {
    loadSized(Sz::L, ea(Address(src.base, src.offset + PayloadOffset)), dest, false);
  }
  void unboxInt32(const BaseIndex& src, Register dest) {
    loadSized(Sz::L, ea(BaseIndex(src.base, src.index, src.scale, src.offset + PayloadOffset)),
              dest, false);
  }
  void unboxBoolean(const ValueOperand& src, Register dest) { movl(src.valueReg(), dest); }
  void unboxBoolean(const Address& src, Register dest) { unboxInt32(src, dest); }
  void unboxBoolean(const BaseIndex& src, Register dest) { unboxInt32(src, dest); }
  void unboxMagic(const ValueOperand& src, Register dest) { movl(src.valueReg(), dest); }

  void unboxDouble(const ValueOperand& src, FloatRegister dest) {
    moveToDouble(src.valueReg(), dest);
  }
  void unboxDouble(const Address& src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::D, ea(src), dest);
  }
  void unboxDouble(const BaseIndex& src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::D, ea(src), dest);
  }

  void notBoolean(const ValueOperand& val) { aluImmReg(AluOp::Eor, Sz::Q, 1, val.valueReg()); }

  // A non-double: the payload is the Value with the tag cleared (XOR with the shifted tag, which is
  // what x64 does: a Value of another type keeps bits set, so a wrong unbox gives a bad pointer).
  void unboxNonDouble(const ValueOperand& src, Register dest, JSValueType type);
  void unboxNonDouble(const Address& src, Register dest, JSValueType type);
  void unboxNonDouble(const BaseIndex& src, Register dest, JSValueType type);

  void unboxString(const ValueOperand& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_STRING);
  }
  void unboxString(const Address& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_STRING);
  }
  void unboxString(const BaseIndex& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_STRING);
  }
  void unboxSymbol(const ValueOperand& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_SYMBOL);
  }
  void unboxSymbol(const Address& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_SYMBOL);
  }
  void unboxBigInt(const ValueOperand& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_BIGINT);
  }
  void unboxBigInt(const Address& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_BIGINT);
  }
  void unboxObject(const ValueOperand& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_OBJECT);
  }
  void unboxObject(const Address& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_OBJECT);
  }
  void unboxObject(const BaseIndex& src, Register dest) {
    unboxNonDouble(src, dest, JSVAL_TYPE_OBJECT);
  }

  // GC barriers: the payload by masking (any GC thing).
  void unboxGCThingForGCBarrier(const Address& src, Register dest) {
    movImm64(JS::detail::ValueGCThingPayloadMask, dest);
    andMem(Sz::Q, ea(src), dest);
  }
  void unboxGCThingForGCBarrier(const ValueOperand& src, Register dest) {
    MOZ_ASSERT(src.valueReg() != dest);
    movImm64(JS::detail::ValueGCThingPayloadMask, dest);
    aluReg(AluOp::And, Sz::Q, Rq(src.valueReg()), dest);
  }
  void unboxWasmAnyRefGCThingForGCBarrier(const Address& src, Register dest) {
    movImm64(wasm::AnyRef::GCThingMask, dest);
    andMem(Sz::Q, ea(src), dest);
  }
  void getGCThingValueChunk(const Address& src, Register dest) {
    movImm64(JS::detail::ValueGCThingPayloadChunkMask, dest);
    andMem(Sz::Q, ea(src), dest);
  }
  void getGCThingValueChunk(const ValueOperand& src, Register dest) {
    MOZ_ASSERT(src.valueReg() != dest);
    movImm64(JS::detail::ValueGCThingPayloadChunkMask, dest);
    aluReg(AluOp::And, Sz::Q, Rq(src.valueReg()), dest);
  }
  void getWasmAnyRefGCThingChunk(Register src, Register dest) {
    MOZ_ASSERT(src != dest);
    movImm64(wasm::AnyRef::GCThingChunkMask, dest);
    aluReg(AluOp::And, Sz::Q, Rq(src), dest);
  }
  // dest &= memory (the memory operand through D6 when dest is an address register)
  void andMem(Sz s, const Ea& src, Register dest) { aluReg(AluOp::And, s, src, dest); }

  [[nodiscard]] Register extractObject(const Address& address, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    unboxObject(address, scratch);
    return scratch;
  }
  [[nodiscard]] Register extractObject(const ValueOperand& value, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    unboxObject(value, scratch);
    return scratch;
  }
  [[nodiscard]] Register extractSymbol(const ValueOperand& value, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    unboxSymbol(value, scratch);
    return scratch;
  }
  [[nodiscard]] Register extractInt32(const ValueOperand& value, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    unboxInt32(value, scratch);
    return scratch;
  }
  [[nodiscard]] Register extractBoolean(const ValueOperand& value, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    unboxBoolean(value, scratch);
    return scratch;
  }
  [[nodiscard]] Register extractTag(const Address& address, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    splitTag(address, scratch);
    return scratch;
  }
  [[nodiscard]] Register extractTag(const ValueOperand& value, Register scratch) {
    MOZ_ASSERT(scratch != ScratchReg);
    splitTag(value, scratch);
    return scratch;
  }

  inline void unboxValue(const ValueOperand& src, AnyRegister dest, JSValueType type);

  template <typename T>
  void loadUnboxedValue(const T& src, MIRType type, AnyRegister dest) {
    if (dest.isFloat()) {
      loadInt32OrDouble(src, dest.fpu());
    } else {
      unboxNonDouble(src, dest.gpr(), ValueTypeFromMIRType(type));
    }
  }
  template <typename T>
  inline void loadInt32OrDouble(const T& src, FloatRegister dest);

  void loadConstantDouble(double d, FloatRegister dest);
  void loadConstantFloat32(float f, FloatRegister dest);

  Condition testInt32Truthy(bool truthy, const ValueOperand& operand) {
    testReg(Sz::L, operand.valueReg(), Rq(operand.valueReg()));
    return truthy ? NonZero : Zero;
  }
  Condition testStringTruthy(bool truthy, const ValueOperand& value);
  Condition testBigIntTruthy(bool truthy, const ValueOperand& value);

  void convertDoubleToPtr(FloatRegister src, Register dest, Label* fail,
                          bool negativeZeroCheck = true);
  void convertUInt32ToDouble(Register src, FloatRegister dest) {
    // the zero-extended register as a 64-bit integer: exact
    Register s = dsrc(src);
    emit(m68k64enc::fopEa(m68k64enc::F_MOVE, FFmt::Q, Rq(s), F(dest)));
  }
  void convertUInt32ToFloat32(Register src, FloatRegister dest) {
    Register s = dsrc(src);
    emit(m68k64enc::fopEa(m68k64enc::F_SMOVE, FFmt::Q, Rq(s), F(dest)));
  }

  inline void incrementInt32Value(const Address& addr);

  void handleFailureWithHandlerTail(Label* profilerExitTail, Label* bailoutTail,
                                    uint32_t* returnValueCheckOffset);

  bool buildOOLFakeExitFrame(void* fakeReturnAddr);

  void profilerEnterFrame(Register framePtr, Register scratch);
  void profilerExitFrame();

  Address ToPayload(Address base) { return Address(base.base, base.offset + PayloadOffset); }

  // ---- the generic moves, loads and stores the shared code calls on the platform class
  void mov(ImmWord imm, Register dest) { movImm64(imm.value, dest); }
  void mov(ImmPtr imm, Register dest) { movImm64(uint64_t(uintptr_t(imm.value)), dest); }
  void mov(Register src, Register dest) { movq(src, dest); }
  void mov(CodeLabel* label, Register dest) {
    movWithPatch64(UINT64_MAX, dest);
    label->patchAt()->bind(currentOffset());
  }

  void movePtr(Register src, Register dest) { movq(src, dest); }
  void movePtr(ImmWord imm, Register dest) { movImm64(imm.value, dest); }
  void movePtr(ImmPtr imm, Register dest) { movImm64(uint64_t(uintptr_t(imm.value)), dest); }
  void movePtr(wasm::SymbolicAddress imm, Register dest);
  void movePtr(ImmGCPtr imm, Register dest) {
    movWithPatch64(uint64_t(uintptr_t(imm.value)), dest);
    writeDataRelocation(imm);
  }

  void move32(Imm32 imm, Register dest) { movImm32(uint32_t(imm.value), dest); }
  void move32(Register src, Register dest) { movl(src, dest); }

  CodeOffset movWithPatch(ImmWord imm, Register dest) { return movWithPatch64(imm.value, dest); }
  CodeOffset movWithPatch(ImmPtr imm, Register dest) {
    return movWithPatch64(uint64_t(uintptr_t(imm.value)), dest);
  }

  void computeEffectiveAddress(const Address& address, Register dest);
  void computeEffectiveAddress(const BaseIndex& address, Register dest);

  FaultingCodeOffset loadPtr(const Address& address, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::Q, ea(address), dest, false);
    return fco;
  }
  FaultingCodeOffset loadPtr(const BaseIndex& src, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::Q, ea(src), dest, false);
    return fco;
  }
  void loadPtr(AbsoluteAddress address, Register dest) {
    loadSized(Sz::Q, absEa(address.addr), dest, false);
  }
  void loadPtr(wasm::SymbolicAddress address, Register dest);
  void loadPrivate(const Address& src, Register dest) { loadPtr(src, dest); }

  FaultingCodeOffset load32(const Address& address, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::L, ea(address), dest, false);
    return fco;
  }
  FaultingCodeOffset load32(const BaseIndex& address, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::L, ea(address), dest, false);
    return fco;
  }
  void load32(AbsoluteAddress address, Register dest) {
    loadSized(Sz::L, absEa(address.addr), dest, false);
  }
  template <typename S>
  void load32Unaligned(const S& src, Register dest) {
    load32(src, dest);
  }

  template <typename S>
  FaultingCodeOffset load8SignExtend(const S& src, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::B, ea(src), dest, true);
    return fco;
  }
  template <typename S>
  FaultingCodeOffset load8ZeroExtend(const S& src, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::B, ea(src), dest, false);
    return fco;
  }
  template <typename S>
  FaultingCodeOffset load16SignExtend(const S& src, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::W, ea(src), dest, true);
    return fco;
  }
  template <typename S>
  FaultingCodeOffset load16ZeroExtend(const S& src, Register dest) {
    FaultingCodeOffset fco(currentOffset());
    loadSized(Sz::W, ea(src), dest, false);
    return fco;
  }
  template <typename S>
  void load16UnalignedSignExtend(const S& src, Register dest) {
    load16SignExtend(src, dest);
  }
  template <typename S>
  void load16UnalignedZeroExtend(const S& src, Register dest) {
    load16ZeroExtend(src, dest);
  }

  FaultingCodeOffset load64(const Address& address, Register64 dest) {
    return loadPtr(address, dest.reg);
  }
  FaultingCodeOffset load64(const BaseIndex& address, Register64 dest) {
    return loadPtr(address, dest.reg);
  }
  template <typename S>
  void load64Unaligned(const S& src, Register64 dest) {
    load64(src, dest);
  }

  FaultingCodeOffset storePtr(Register src, const Address& address) {
    FaultingCodeOffset fco(currentOffset());
    storeSized(Sz::Q, src, ea(address));
    return fco;
  }
  FaultingCodeOffset storePtr(Register src, const BaseIndex& address) {
    FaultingCodeOffset fco(currentOffset());
    storeSized(Sz::Q, src, ea(address));
    return fco;
  }
  void storePtr(Register src, AbsoluteAddress address) {
    storeSized(Sz::Q, src, absEa(address.addr));
  }
  template <typename T>
  void storePtr(ImmWord imm, const T& address) {
    storeImmSized(Sz::Q, imm.value, ea(address));
  }
  template <typename T>
  void storePtr(ImmPtr imm, const T& address) {
    storePtr(ImmWord(uintptr_t(imm.value)), address);
  }
  template <typename T>
  void storePtr(ImmGCPtr imm, const T& address) {
    ScratchRegisterScope scratch(asMasm());
    movePtr(imm, scratch);
    storeSized(Sz::Q, scratch, ea(address));
  }

  template <typename T>
  FaultingCodeOffset store32(Register src, const T& dest) {
    FaultingCodeOffset fco(currentOffset());
    storeSized(Sz::L, src, ea(dest));
    return fco;
  }
  template <typename T>
  void store32(Imm32 imm, const T& dest) {
    storeImmSized(Sz::L, uint32_t(imm.value), ea(dest));
  }
  void store32(Register src, AbsoluteAddress address) {
    storeSized(Sz::L, src, absEa(address.addr));
  }
  void store32(Imm32 imm, AbsoluteAddress address) {
    storeImmSized(Sz::L, uint32_t(imm.value), absEa(address.addr));
  }
  template <typename T, typename S>
  void store32Unaligned(const T& src, const S& dest) {
    store32(src, dest);
  }
  template <typename T>
  FaultingCodeOffset store16(Register src, const T& dest) {
    FaultingCodeOffset fco(currentOffset());
    storeSized(Sz::W, src, ea(dest));
    return fco;
  }
  template <typename T>
  void store16(Imm32 imm, const T& dest) {
    storeImmSized(Sz::W, uint16_t(imm.value), ea(dest));
  }
  void store16(Register src, AbsoluteAddress address) {
    storeSized(Sz::W, src, absEa(address.addr));
  }
  template <typename T, typename S>
  void store16Unaligned(const T& src, const S& dest) {
    store16(src, dest);
  }
  template <typename T>
  FaultingCodeOffset store8(Register src, const T& dest) {
    FaultingCodeOffset fco(currentOffset());
    storeSized(Sz::B, src, ea(dest));
    return fco;
  }
  template <typename T>
  void store8(Imm32 imm, const T& dest) {
    storeImmSized(Sz::B, uint8_t(imm.value), ea(dest));
  }
  FaultingCodeOffset store64(Register64 src, const Address& address) {
    return storePtr(src.reg, address);
  }
  FaultingCodeOffset store64(Register64 src, const BaseIndex& address) {
    return storePtr(src.reg, address);
  }
  void store64(Imm64 imm, const Address& address) { storePtr(ImmWord(imm.value), address); }
  void store64(Imm64 imm, const BaseIndex& address) { storePtr(ImmWord(imm.value), address); }
  template <typename T, typename S>
  void store64Unaligned(const T& src, const S& dest) {
    store64(src, dest);
  }

  template <typename T>
  FaultingCodeOffset loadDouble(const T& src, FloatRegister dest) {
    FaultingCodeOffset fco(currentOffset());
    fopMem(m68k64enc::F_MOVE, FFmt::D, ea(src), dest);
    return fco;
  }
  template <typename T>
  FaultingCodeOffset loadFloat32(const T& src, FloatRegister dest) {
    FaultingCodeOffset fco(currentOffset());
    fopMem(m68k64enc::F_MOVE, FFmt::S, ea(src), dest);
    return fco;
  }
  template <typename T>
  FaultingCodeOffset loadFloat16(const T& src, FloatRegister dest, Register) {
    MOZ_CRASH("m68k64: no float16");
  }
  void moveDouble(FloatRegister src, FloatRegister dest) { fmoveRR(src, dest); }
  void moveFloat32(FloatRegister src, FloatRegister dest) { fmoveRR(src, dest); }

  // ---- Set flags and compare-and-set
  void cmp8Set(Condition cond, Address lhs, Imm32 rhs, Register dest) {
    cmpImm(Sz::B, ea(lhs), uint8_t(rhs.value));
    setCC(cond, dest);
  }
  void cmp16Set(Condition cond, Address lhs, Imm32 rhs, Register dest) {
    cmpImm(Sz::W, ea(lhs), uint16_t(rhs.value));
    setCC(cond, dest);
  }
  void cmp64Set(Condition cond, Address lhs, Imm64 rhs, Register dest) {
    cmpImm(Sz::Q, ea(lhs), rhs.value);
    setCC(cond, dest);
  }

  // ---- conversions
  void convertBoolToInt32(Register source, Register dest) { load8ZeroExtendReg(source, dest); }
  void load8ZeroExtendReg(Register src, Register dest) {
    Register w = dwork(dest);
    if (w != src) {
      emit(m68k64enc::move(Sz::Q, Rq(src), Rq(w)));
    }
    aluImmReg(AluOp::And, Sz::L, 0xFF, w);
    dfinish(dest);
  }
  void convertInt32ToDouble(Register src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::L, Rq(dsrc(src)), dest);
  }
  // The shared code passes the address of a 64-bit slot (a Value, or a register it pushed) whose
  // int32 is at +0 on little endian: here it is the slot's second half.
  void convertInt32ToDouble(const Address& src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::L, ea(ToPayloadOf(src)), dest);
  }
  // The shared code passes the address of a 64-bit slot (a Value, or a register it pushed) whose
  // int32 is at +0 on little endian: here it is the slot's second half.
  void convertInt32ToDouble(const BaseIndex& src, FloatRegister dest) {
    fopMem(m68k64enc::F_MOVE, FFmt::L, ea(ToPayloadOf(src)), dest);
  }
  void convertInt32ToFloat32(Register src, FloatRegister dest) {
    fopMem(m68k64enc::F_SMOVE, FFmt::L, Rq(dsrc(src)), dest);
  }
  // The shared code passes the address of a 64-bit slot (a Value, or a register it pushed) whose
  // int32 is at +0 on little endian: here it is the slot's second half.
  void convertInt32ToFloat32(const Address& src, FloatRegister dest) {
    fopMem(m68k64enc::F_SMOVE, FFmt::L, ea(ToPayloadOf(src)), dest);
  }
  void convertFloat32ToDouble(FloatRegister src, FloatRegister dest) { fmoveRR(src, dest); }
  void convertDoubleToFloat32(FloatRegister src, FloatRegister dest) {
    fop(m68k64enc::F_SMOVE, src, dest);
  }
  void convertDoubleToInt32(FloatRegister src, Register dest, Label* fail,
                            bool negativeZeroCheck = true);
  void convertFloat32ToInt32(FloatRegister src, Register dest, Label* fail,
                             bool negativeZeroCheck = true) {
    convertDoubleToInt32(src, dest, fail, negativeZeroCheck);
  }
  void convertDoubleToFloat16(FloatRegister, FloatRegister) { MOZ_CRASH("m68k64: no float16"); }
  void convertFloat16ToDouble(FloatRegister, FloatRegister) { MOZ_CRASH("m68k64: no float16"); }
  void convertFloat32ToFloat16(FloatRegister, FloatRegister) { MOZ_CRASH("m68k64: no float16"); }
  void convertFloat16ToFloat32(FloatRegister, FloatRegister) { MOZ_CRASH("m68k64: no float16"); }
  void convertInt32ToFloat16(Register, FloatRegister) { MOZ_CRASH("m68k64: no float16"); }

  // ---- the stack
  void push(Register reg) { emit(m68k64enc::move(Sz::Q, Rq(reg), Ea::preDec(R(StackPointer)))); }
  void push(FloatRegister reg) { fstoreMem(FFmt::D, reg, Ea::preDec(R(StackPointer))); }
  void push(const Imm32 imm) { pushImm64(uint64_t(int64_t(imm.value))); }
  void push(const ImmWord imm) { pushImm64(imm.value); }
  void push(const ImmPtr imm) { pushImm64(uint64_t(uintptr_t(imm.value))); }
  void push(const ImmGCPtr ptr) {
    ScratchRegisterScope scratch(asMasm());
    movePtr(ptr, scratch);
    push(scratch);
  }
  void push(const Address& addr) {
    emit(m68k64enc::move(Sz::Q, ea(addr), Ea::preDec(R(StackPointer))));
  }
  void push(const BaseIndex& addr) {
    emit(m68k64enc::move(Sz::Q, ea(addr), Ea::preDec(R(StackPointer))));
  }
  void pushImm64(uint64_t v) {
    if (int64_t(v) == int64_t(int32_t(v))) {
      emit(m68k64enc::pea(Ea::abs(int32_t(v))));  // PEA (xxx).L: sign-extended, 8 bytes pushed
    } else {
      emit(m68k64enc::move(Sz::Q, imm(v), Ea::preDec(R(StackPointer))));
    }
  }
  void pop(Register reg) { emit(m68k64enc::move(Sz::Q, Ea::postInc(R(StackPointer)), Rq(reg))); }
  void pop(FloatRegister reg) {
    fopMem(m68k64enc::F_MOVE, FFmt::D, Ea::postInc(R(StackPointer)), reg);
  }
  CodeOffset pushWithPatch(ImmWord imm) {
    ScratchRegisterScope scratch(asMasm());
    CodeOffset label = movWithPatch(imm, scratch);
    push(scratch);
    return label;
  }

  // ---- addresses
  // (xxx).L (sign-extended: below 2 GB, which is all of QRX OS One 64's memory today), or (A15)
  Ea absEa(const void* p) {
    if (uintptr_t(p) <= uintptr_t(INT32_MAX)) {
      return Ea::abs(int32_t(uintptr_t(p)));
    }
    movImm64(uint64_t(uintptr_t(p)), ScratchAddrReg);
    return Ea::ind(R(ScratchAddrReg));
  }
  using Assembler::ea;
  Ea ea(AbsoluteAddress a) { return absEa(a.addr); }

  void setPrinter(Sprinter* sp) {}

};

using MacroAssemblerSpecific = MacroAssemblerM68k64;

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_MacroAssembler_m68k64_h */
