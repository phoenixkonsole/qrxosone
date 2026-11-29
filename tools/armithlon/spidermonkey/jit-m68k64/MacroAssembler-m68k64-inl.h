/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/*
 * The 68100EC64's MacroAssembler, inline half: the methods MacroAssembler.h declares for the
 * set m68k64 shares with loong64 (DEFINED_ON(loong64)). The primitives they use are in
 * MacroAssembler-m68k64.h.
 */

#ifndef jit_m68k64_MacroAssembler_m68k64_inl_h
#define jit_m68k64_MacroAssembler_m68k64_inl_h

#include "jit/m68k64/MacroAssembler-m68k64.h"

namespace js {
namespace jit {

//{{{ check_macroassembler_style

void MacroAssembler::move64(Register64 src, Register64 dest) {
  movq(src.reg, dest.reg);
}

void MacroAssembler::move64(Imm64 imm, Register64 dest) {
  movImm64(imm.value, dest.reg);
}

void MacroAssembler::moveDoubleToGPR64(FloatRegister src, Register64 dest) {
  moveFromDouble(src, dest.reg);
}

void MacroAssembler::moveGPR64ToDouble(Register64 src, FloatRegister dest) {
  moveToDouble(src.reg, dest);
}

void MacroAssembler::moveLowDoubleToGPR(FloatRegister src, Register dest) {
  MOZ_CRASH("Not supported for this target");
}

void MacroAssembler::move64To32(Register64 src, Register dest) {
  movl(src.reg, dest);
}

void MacroAssembler::move32To64ZeroExtend(Register src, Register64 dest) {
  movl(src, dest.reg);
}

void MacroAssembler::move8To64SignExtend(Register src, Register64 dest) {
  extendTo(src, dest.reg, Sz::B, Sz::Q);
}

void MacroAssembler::move16To64SignExtend(Register src, Register64 dest) {
  extendTo(src, dest.reg, Sz::W, Sz::Q);
}

void MacroAssembler::move32To64SignExtend(Register src, Register64 dest) {
  extendTo(src, dest.reg, Sz::L, Sz::Q);
}

void MacroAssembler::moveFloat32ToGPR(FloatRegister src, Register dest) {
  moveFromFloat32(src, dest);
}

void MacroAssembler::moveGPRToFloat32(Register src, FloatRegister dest) {
  moveToFloat32(src, dest);
}

void MacroAssembler::moveFloat16ToGPR(FloatRegister src, Register dest) {
  MOZ_CRASH("Not supported for this target");
}

void MacroAssembler::moveGPRToFloat16(Register src, FloatRegister dest) {
  MOZ_CRASH("Not supported for this target");
}

void MacroAssembler::move8ZeroExtend(Register src, Register dest) {
  load8ZeroExtendReg(src, dest);
}

void MacroAssembler::move8SignExtend(Register src, Register dest) {
  extendTo(src, dest, Sz::B, Sz::L);
}

void MacroAssembler::move16SignExtend(Register src, Register dest) {
  extendTo(src, dest, Sz::W, Sz::L);
}

void MacroAssembler::move8SignExtendToPtr(Register src, Register dest) {
  extendTo(src, dest, Sz::B, Sz::Q);
}

void MacroAssembler::move16SignExtendToPtr(Register src, Register dest) {
  extendTo(src, dest, Sz::W, Sz::Q);
}

void MacroAssembler::move32SignExtendToPtr(Register src, Register dest) {
  extendTo(src, dest, Sz::L, Sz::Q);
}

void MacroAssembler::move32ZeroExtendToPtr(Register src, Register dest) {
  movl(src, dest);
}

void MacroAssembler::load32SignExtendToPtr(const Address& src, Register dest) {
  loadSized(Sz::L, ea(src), dest, true);
}

void MacroAssembler::loadAbiReturnAddress(Register dest) {
  loadPtr(Address(getStackPointer(), 0), dest);
}

void MacroAssembler::not32(Register reg) {
  unaryReg(UnOp::Not, Sz::L, reg);
}

void MacroAssembler::notPtr(Register reg) {
  unaryReg(UnOp::Not, Sz::Q, reg);
}

void MacroAssembler::andPtr(Register src, Register dest) {
  aluReg(AluOp::And, Sz::Q, Rq(src), dest);
}

void MacroAssembler::andPtr(Imm32 imm, Register dest) {
  aluImmReg(AluOp::And, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::andPtr(Imm32 imm, Register src, Register dest) {
  movq(src, dest);
  aluImmReg(AluOp::And, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::and64(Imm64 imm, Register64 dest) {
  aluImmReg(AluOp::And, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::and64(Register64 src, Register64 dest) {
  aluReg(AluOp::And, Sz::Q, Rq(src.reg), dest.reg);
}

void MacroAssembler::and32(Register src, Register dest) {
  aluReg(AluOp::And, Sz::L, Rq(src), dest);
}

void MacroAssembler::and32(Imm32 imm, Register dest) {
  aluImmReg(AluOp::And, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::and32(Imm32 imm, Register src, Register dest) {
  movl(src, dest);
  aluImmReg(AluOp::And, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::and32(Imm32 imm, const Address& dest) {
  aluImmToMem(AluOp::And, Sz::L, uint32_t(imm.value), ea(dest));
}

void MacroAssembler::and32(const Address& src, Register dest) {
  aluReg(AluOp::And, Sz::L, ea(src), dest);
}

void MacroAssembler::or64(Imm64 imm, Register64 dest) {
  aluImmReg(AluOp::Or, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::or32(Register src, Register dest) {
  aluReg(AluOp::Or, Sz::L, Rq(src), dest);
}

void MacroAssembler::or32(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Or, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::or32(Imm32 imm, Register src, Register dest) {
  movl(src, dest);
  aluImmReg(AluOp::Or, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::or32(Imm32 imm, const Address& dest) {
  aluImmToMem(AluOp::Or, Sz::L, uint32_t(imm.value), ea(dest));
}

void MacroAssembler::xor64(Imm64 imm, Register64 dest) {
  aluImmReg(AluOp::Eor, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::orPtr(Register src, Register dest) {
  aluReg(AluOp::Or, Sz::Q, Rq(src), dest);
}

void MacroAssembler::orPtr(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Or, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::orPtr(Imm32 imm, Register src, Register dest) {
  movq(src, dest);
  aluImmReg(AluOp::Or, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::or64(Register64 src, Register64 dest) {
  aluReg(AluOp::Or, Sz::Q, Rq(src.reg), dest.reg);
}

void MacroAssembler::xor64(Register64 src, Register64 dest) {
  aluReg(AluOp::Eor, Sz::Q, Rq(src.reg), dest.reg);
}

void MacroAssembler::xorPtr(Register src, Register dest) {
  aluReg(AluOp::Eor, Sz::Q, Rq(src), dest);
}

void MacroAssembler::xorPtr(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Eor, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::xorPtr(Imm32 imm, Register src, Register dest) {
  movq(src, dest);
  aluImmReg(AluOp::Eor, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::xor32(Register src, Register dest) {
  aluReg(AluOp::Eor, Sz::L, Rq(src), dest);
}

void MacroAssembler::xor32(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Eor, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::xor32(Imm32 imm, Register src, Register dest) {
  movl(src, dest);
  aluImmReg(AluOp::Eor, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::xor32(Imm32 imm, const Address& dest) {
  aluImmToMem(AluOp::Eor, Sz::L, uint32_t(imm.value), ea(dest));
}

void MacroAssembler::xor32(const Address& src, Register dest) {
  aluReg(AluOp::Eor, Sz::L, ea(src), dest);
}

void MacroAssembler::byteSwap16SignExtend(Register reg) {
  byteSwap(reg, Sz::W, true);
}

void MacroAssembler::byteSwap16ZeroExtend(Register reg) {
  byteSwap(reg, Sz::W, false);
}

void MacroAssembler::byteSwap32(Register reg) {
  byteSwap(reg, Sz::L, false);
}

void MacroAssembler::byteSwap64(Register64 reg64) {
  byteSwap(reg64.reg, Sz::Q, false);
}

void MacroAssembler::addPtr(Register src, Register dest) {
  aluReg(AluOp::Add, Sz::Q, Rq(src), dest);
}

void MacroAssembler::addPtr(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Add, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::addPtr(ImmWord imm, Register dest) {
  aluImmReg(AluOp::Add, Sz::Q, imm.value, dest);
}

void MacroAssembler::add64(Register64 src, Register64 dest) {
  aluReg(AluOp::Add, Sz::Q, Rq(src.reg), dest.reg);
}

void MacroAssembler::add64(Imm32 imm, Register64 dest) {
  aluImmReg(AluOp::Add, Sz::Q, uint64_t(int64_t(imm.value)), dest.reg);
}

void MacroAssembler::add64(Imm64 imm, Register64 dest) {
  aluImmReg(AluOp::Add, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::add32(Register src, Register dest) {
  aluReg(AluOp::Add, Sz::L, Rq(src), dest);
}

void MacroAssembler::add32(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Add, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::add32(Imm32 imm, Register src, Register dest) {
  movl(src, dest);
  aluImmReg(AluOp::Add, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::add32(Imm32 imm, const Address& dest) {
  aluImmToMem(AluOp::Add, Sz::L, uint32_t(imm.value), ea(dest));
}

void MacroAssembler::add32(const Address& src, Register dest) {
  aluReg(AluOp::Add, Sz::L, ea(src), dest);
}

void MacroAssembler::addPtr(Imm32 imm, const Address& dest) {
  aluImmToMem(AluOp::Add, Sz::Q, uint64_t(int64_t(imm.value)), ea(dest));
}

void MacroAssembler::addPtr(const Address& src, Register dest) {
  aluReg(AluOp::Add, Sz::Q, ea(src), dest);
}

void MacroAssembler::addDouble(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_ADD, src, dest);
}

void MacroAssembler::addFloat32(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SADD, src, dest);
}

CodeOffset MacroAssembler::sub32FromStackPtrWithPatch(Register dest) {
  // MOVE.Q SP,dest; SUBA.Q #imm32 sign-extended... as LEA: dest = SP - imm, the 32-bit
  // displacement patched later (LEA (bd32,An) keeps it in the last 4 bytes)
  return sub32FromStackPtrWithPatchImpl(dest);
}

void MacroAssembler::patchSub32FromStackPtr(CodeOffset offset, Imm32 imm) {
  patchSub32FromStackPtrImpl(offset, imm);
}

void MacroAssembler::subPtr(Register src, Register dest) {
  aluReg(AluOp::Sub, Sz::Q, Rq(src), dest);
}

void MacroAssembler::subPtr(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Sub, Sz::Q, uint64_t(int64_t(imm.value)), dest);
}

void MacroAssembler::sub64(Register64 src, Register64 dest) {
  aluReg(AluOp::Sub, Sz::Q, Rq(src.reg), dest.reg);
}

void MacroAssembler::sub64(Imm64 imm, Register64 dest) {
  aluImmReg(AluOp::Sub, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::sub32(Register src, Register dest) {
  aluReg(AluOp::Sub, Sz::L, Rq(src), dest);
}

void MacroAssembler::sub32(Imm32 imm, Register dest) {
  aluImmReg(AluOp::Sub, Sz::L, uint32_t(imm.value), dest);
}

void MacroAssembler::sub32(const Address& src, Register dest) {
  aluReg(AluOp::Sub, Sz::L, ea(src), dest);
}

void MacroAssembler::subPtr(Register src, const Address& dest) {
  aluToMem(AluOp::Sub, Sz::Q, src, ea(dest));
}

void MacroAssembler::subPtr(const Address& addr, Register dest) {
  aluReg(AluOp::Sub, Sz::Q, ea(addr), dest);
}

void MacroAssembler::subDouble(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SUB, src, dest);
}

void MacroAssembler::subFloat32(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SSUB, src, dest);
}

void MacroAssembler::mul64(const Register64& rhs, const Register64& srcDest) {
  mulTo(true, Sz::Q, Rq(rhs.reg), srcDest.reg);
}

void MacroAssembler::mul64(Imm64 imm, const Register64& dest) {
  mulTo(true, Sz::Q, Assembler::imm(imm.value), dest.reg);
}

void MacroAssembler::mul64(Imm64 imm, const Register64& dest,
                           const Register temp) {
  mulTo(true, Sz::Q, Assembler::imm(imm.value), dest.reg);
}

void MacroAssembler::mul64(const Register64& src, const Register64& dest,
                           const Register temp) {
  mulTo(true, Sz::Q, Rq(src.reg), dest.reg);
}

void MacroAssembler::mulPtr(Register rhs, Register srcDest) {
  mulTo(true, Sz::Q, Rq(rhs), srcDest);
}

void MacroAssembler::mulPtr(ImmWord rhs, Register srcDest) {
  mulTo(true, Sz::Q, imm(rhs.value), srcDest);
}

void MacroAssembler::mulBy3(Register src, Register dest) {
  Register w = ScratchReg2;
  movq(src, w);
  emit(m68k64enc::alu(AluOp::Add, Sz::Q, Rq(w), R(w)));
  emit(m68k64enc::alu(AluOp::Add, Sz::Q, Rq(src), R(w)));
  movq(w, dest);
}

void MacroAssembler::mul32(Register rhs, Register srcDest) {
  mulTo(true, Sz::L, Rq(rhs), srcDest);
}

void MacroAssembler::mul32(Imm32 imm, Register srcDest) {
  mulTo(true, Sz::L, Assembler::imm(uint32_t(imm.value)), srcDest);
}

void MacroAssembler::mulHighUnsigned32(Imm32 imm, Register src, Register dest) {
  // the zero-extended 32-bit values multiply exactly in 64 bits; the high half is the result
  Register w = ScratchReg2;
  movl(src, w);
  emit(m68k64enc::mulLong(false, Sz::Q, Assembler::imm(uint32_t(imm.value)), R(w)));
  emit(m68k64enc::swapHalves(R(w)));
  emit(m68k64enc::move(Sz::L, Rq(w), Rq(w)));
  movq(w, dest);
}

void MacroAssembler::mulFloat32(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SMUL, src, dest);
}

void MacroAssembler::mulDouble(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_MUL, src, dest);
}

void MacroAssembler::mulDoublePtr(ImmPtr imm, Register temp,
                                  FloatRegister dest) {
  movePtr(imm, temp);
  fopMem(m68k64enc::F_MUL, FFmt::D, ea(Address(temp, 0)), dest);
}

void MacroAssembler::inc64(AbsoluteAddress dest) {
  emit(m68k64enc::addq(false, Sz::Q, 1, ea(dest)));
}

void MacroAssembler::quotient32(Register lhs, Register rhs, Register dest,
                                bool isUnsigned) {
  divTo(!isUnsigned, Sz::L, lhs, rhs, dest, false);
}

void MacroAssembler::quotient64(Register lhs, Register rhs, Register dest,
                                bool isUnsigned) {
  divTo(!isUnsigned, Sz::Q, lhs, rhs, dest, false);
}

void MacroAssembler::remainder32(Register lhs, Register rhs, Register dest,
                                 bool isUnsigned) {
  divTo(!isUnsigned, Sz::L, lhs, rhs, dest, true);
}

void MacroAssembler::remainder64(Register lhs, Register rhs, Register dest,
                                 bool isUnsigned) {
  divTo(!isUnsigned, Sz::Q, lhs, rhs, dest, true);
}

void MacroAssembler::divFloat32(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SDIV, src, dest);
}

void MacroAssembler::divDouble(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_DIV, src, dest);
}

void MacroAssembler::neg64(Register64 reg) {
  unaryReg(UnOp::Neg, Sz::Q, reg.reg);
}

void MacroAssembler::negPtr(Register reg) {
  unaryReg(UnOp::Neg, Sz::Q, reg);
}

void MacroAssembler::neg32(Register reg) {
  unaryReg(UnOp::Neg, Sz::L, reg);
}

void MacroAssembler::negateDouble(FloatRegister reg) {
  fop(m68k64enc::F_NEG, reg, reg);
}

void MacroAssembler::negateFloat(FloatRegister reg) {
  fop(m68k64enc::F_NEG, reg, reg);
}

void MacroAssembler::abs32(Register src, Register dest) {
  Label done;
  movl(src, dest);
  cmpImm(Sz::L, Rq(dsrc(dest)), 0);
  j(GreaterThanOrEqual, &done);
  unaryReg(UnOp::Neg, Sz::L, dest);
  bind(&done);
}

void MacroAssembler::absFloat32(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_ABS, src, dest);
}

void MacroAssembler::absDouble(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_ABS, src, dest);
}

void MacroAssembler::sqrtFloat32(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SSQRT, src, dest);
}

void MacroAssembler::sqrtDouble(FloatRegister src, FloatRegister dest) {
  fop(m68k64enc::F_SQRT, src, dest);
}

void MacroAssembler::min32(Register lhs, Register rhs, Register dest) {
  minMax(Sz::L, lhs, Rq(rhs), dest, false);
}

void MacroAssembler::min32(Register lhs, Imm32 rhs, Register dest) {
  minMax(Sz::L, lhs, imm(uint32_t(rhs.value)), dest, false);
}

void MacroAssembler::max32(Register lhs, Register rhs, Register dest) {
  minMax(Sz::L, lhs, Rq(rhs), dest, true);
}

void MacroAssembler::max32(Register lhs, Imm32 rhs, Register dest) {
  minMax(Sz::L, lhs, imm(uint32_t(rhs.value)), dest, true);
}

void MacroAssembler::minPtr(Register lhs, Register rhs, Register dest) {
  minMax(Sz::Q, lhs, Rq(rhs), dest, false);
}

void MacroAssembler::minPtr(Register lhs, ImmWord rhs, Register dest) {
  minMax(Sz::Q, lhs, imm(rhs.value), dest, false);
}

void MacroAssembler::maxPtr(Register lhs, Register rhs, Register dest) {
  minMax(Sz::Q, lhs, Rq(rhs), dest, true);
}

void MacroAssembler::maxPtr(Register lhs, ImmWord rhs, Register dest) {
  minMax(Sz::Q, lhs, imm(rhs.value), dest, true);
}

void MacroAssembler::minFloat32(FloatRegister other, FloatRegister srcDest,
                                bool handleNaN) {
  minMaxFloat(other, srcDest, handleNaN, false);
}

void MacroAssembler::minDouble(FloatRegister other, FloatRegister srcDest,
                               bool handleNaN) {
  minMaxFloat(other, srcDest, handleNaN, false);
}

void MacroAssembler::maxFloat32(FloatRegister other, FloatRegister srcDest,
                                bool handleNaN) {
  minMaxFloat(other, srcDest, handleNaN, true);
}

void MacroAssembler::maxDouble(FloatRegister other, FloatRegister srcDest,
                               bool handleNaN) {
  minMaxFloat(other, srcDest, handleNaN, true);
}

void MacroAssembler::lshift32(Register src, Register dest) {
  shiftByReg(ShiftOp::Ls, true, Sz::L, src, dest);
}

void MacroAssembler::lshift32(Imm32 imm, Register dest) {
  shiftByImm(ShiftOp::Ls, true, Sz::L, imm.value, dest);
}

void MacroAssembler::lshift32(Imm32 imm, Register src, Register dest) {
  movl(src, dest);
  shiftByImm(ShiftOp::Ls, true, Sz::L, imm.value, dest);
}

void MacroAssembler::flexibleLshift32(Register src, Register dest) {
  shiftByReg(ShiftOp::Ls, true, Sz::L, src, dest);
}

void MacroAssembler::lshift64(Register shift, Register64 dest) {
  shiftByReg(ShiftOp::Ls, true, Sz::Q, shift, dest.reg);
}

void MacroAssembler::lshift64(Imm32 imm, Register64 dest) {
  shiftByImm(ShiftOp::Ls, true, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::lshiftPtr(Register shift, Register dest) {
  shiftByReg(ShiftOp::Ls, true, Sz::Q, shift, dest);
}

void MacroAssembler::lshiftPtr(Imm32 imm, Register dest) {
  shiftByImm(ShiftOp::Ls, true, Sz::Q, imm.value, dest);
}

void MacroAssembler::lshiftPtr(Imm32 imm, Register src, Register dest) {
  movq(src, dest);
  shiftByImm(ShiftOp::Ls, true, Sz::Q, imm.value, dest);
}

void MacroAssembler::flexibleLshiftPtr(Register shift, Register srcDest) {
  shiftByReg(ShiftOp::Ls, true, Sz::Q, shift, srcDest);
}

void MacroAssembler::rshift32(Register src, Register dest) {
  shiftByReg(ShiftOp::Ls, false, Sz::L, src, dest);
}

void MacroAssembler::rshift32(Imm32 imm, Register dest) {
  shiftByImm(ShiftOp::Ls, false, Sz::L, imm.value, dest);
}

void MacroAssembler::rshift32(Imm32 imm, Register src, Register dest) {
  movl(src, dest);
  shiftByImm(ShiftOp::Ls, false, Sz::L, imm.value, dest);
}

void MacroAssembler::flexibleRshift32(Register src, Register dest) {
  shiftByReg(ShiftOp::Ls, false, Sz::L, src, dest);
}

void MacroAssembler::rshift32Arithmetic(Register src, Register dest) {
  shiftByReg(ShiftOp::As, false, Sz::L, src, dest);
}

void MacroAssembler::rshift32Arithmetic(Imm32 imm, Register dest) {
  shiftByImm(ShiftOp::As, false, Sz::L, imm.value, dest);
}

void MacroAssembler::rshift32Arithmetic(Imm32 imm, Register src,
                                        Register dest) {
  movl(src, dest);
  shiftByImm(ShiftOp::As, false, Sz::L, imm.value, dest);
}

void MacroAssembler::flexibleRshift32Arithmetic(Register src, Register dest) {
  shiftByReg(ShiftOp::As, false, Sz::L, src, dest);
}

void MacroAssembler::rshift64(Register shift, Register64 dest) {
  shiftByReg(ShiftOp::Ls, false, Sz::Q, shift, dest.reg);
}

void MacroAssembler::rshift64(Imm32 imm, Register64 dest) {
  shiftByImm(ShiftOp::Ls, false, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::rshift64Arithmetic(Imm32 imm, Register64 dest) {
  shiftByImm(ShiftOp::As, false, Sz::Q, imm.value, dest.reg);
}

void MacroAssembler::rshift64Arithmetic(Register shift, Register64 dest) {
  shiftByReg(ShiftOp::As, false, Sz::Q, shift, dest.reg);
}

void MacroAssembler::rshiftPtr(Register shift, Register dest) {
  shiftByReg(ShiftOp::Ls, false, Sz::Q, shift, dest);
}

void MacroAssembler::rshiftPtr(Imm32 imm, Register dest) {
  shiftByImm(ShiftOp::Ls, false, Sz::Q, imm.value, dest);
}

void MacroAssembler::rshiftPtr(Imm32 imm, Register src, Register dest) {
  movq(src, dest);
  shiftByImm(ShiftOp::Ls, false, Sz::Q, imm.value, dest);
}

void MacroAssembler::flexibleRshiftPtr(Register shift, Register srcDest) {
  shiftByReg(ShiftOp::Ls, false, Sz::Q, shift, srcDest);
}

void MacroAssembler::rshiftPtrArithmetic(Imm32 imm, Register dest) {
  shiftByImm(ShiftOp::As, false, Sz::Q, imm.value, dest);
}

void MacroAssembler::rshiftPtrArithmetic(Imm32 imm, Register src,
                                         Register dest) {
  movq(src, dest);
  shiftByImm(ShiftOp::As, false, Sz::Q, imm.value, dest);
}

void MacroAssembler::rshiftPtrArithmetic(Register shift, Register dest) {
  shiftByReg(ShiftOp::As, false, Sz::Q, shift, dest);
}

void MacroAssembler::flexibleRshiftPtrArithmetic(Register shift,
                                                 Register srcDest) {
  shiftByReg(ShiftOp::As, false, Sz::Q, shift, srcDest);
}

void MacroAssembler::rotateLeft(Register count, Register input, Register dest) {
  rotateBy(count, input, dest, true, Sz::L);
}

void MacroAssembler::rotateLeft(Imm32 count, Register input, Register dest) {
  movl(input, dest);
  shiftByImm(ShiftOp::Ro, true, Sz::L, count.value & 31, dest);
}

void MacroAssembler::rotateLeft64(Register count, Register64 src,
                                  Register64 dest, Register temp) {
  rotateBy(count, src.reg, dest.reg, true, Sz::Q);
}

void MacroAssembler::rotateLeft64(Imm32 count, Register64 src, Register64 dest,
                                  Register temp) {
  movq(src.reg, dest.reg);
  shiftByImm(ShiftOp::Ro, true, Sz::Q, count.value & 63, dest.reg);
}

void MacroAssembler::rotateRight(Register count, Register input,
                                 Register dest) {
  rotateBy(count, input, dest, false, Sz::L);
}

void MacroAssembler::rotateRight(Imm32 count, Register input, Register dest) {
  movl(input, dest);
  shiftByImm(ShiftOp::Ro, false, Sz::L, count.value & 31, dest);
}

void MacroAssembler::rotateRight64(Register count, Register64 src,
                                   Register64 dest, Register temp) {
  rotateBy(count, src.reg, dest.reg, false, Sz::Q);
}

void MacroAssembler::rotateRight64(Imm32 count, Register64 src, Register64 dest,
                                   Register temp) {
  movq(src.reg, dest.reg);
  shiftByImm(ShiftOp::Ro, false, Sz::Q, count.value & 63, dest.reg);
}

void MacroAssembler::clz64(Register64 src, Register64 dest) {
  countLeadingZeros(src.reg, dest.reg, Sz::Q, false);
}

void MacroAssembler::ctz64(Register64 src, Register64 dest) {
  countTrailingZeros(src.reg, dest.reg, Sz::Q, false);
}

void MacroAssembler::popcnt64(Register64 input, Register64 output,
                              Register tmp) {
  popCount(input.reg, output.reg, tmp, Sz::Q);
}

void MacroAssembler::clz32(Register src, Register dest, bool knownNotZero) {
  countLeadingZeros(src, dest, Sz::L, knownNotZero);
}

void MacroAssembler::ctz32(Register src, Register dest, bool knownNotZero) {
  countTrailingZeros(src, dest, Sz::L, knownNotZero);
}

void MacroAssembler::popcnt32(Register input, Register output, Register tmp) {
  popCount(input, output, tmp, Sz::L);
}

void MacroAssembler::cmp8Set(Condition cond, Address lhs, Imm32 rhs,
                             Register dest) {
  cmpImm(Sz::B, ea(lhs), uint8_t(rhs.value));
  setCC(cond, dest);
}

void MacroAssembler::cmp16Set(Condition cond, Address lhs, Imm32 rhs,
                              Register dest) {
  cmpImm(Sz::W, ea(lhs), uint16_t(rhs.value));
  setCC(cond, dest);
}

template <typename T1, typename T2>
void MacroAssembler::cmp32Set(Condition cond, T1 lhs, T2 rhs, Register dest) {
  cmp32(lhs, rhs);
  setCC(cond, dest);
}

void MacroAssembler::cmp64Set(Condition cond, Register64 lhs, Register64 rhs,
                              Register dest) {
  cmpPtr(lhs.reg, rhs.reg);
  setCC(cond, dest);
}

void MacroAssembler::cmp64Set(Condition cond, Register64 lhs, Imm64 rhs,
                              Register dest) {
  cmpImm(Sz::Q, Rq(lhs.reg), rhs.value);
  setCC(cond, dest);
}

void MacroAssembler::cmp64Set(Condition cond, Address lhs, Register64 rhs,
                              Register dest) {
  cmpPtr(lhs, rhs.reg);
  setCC(cond, dest);
}

void MacroAssembler::cmp64Set(Condition cond, Address lhs, Imm64 rhs,
                              Register dest) {
  cmpImm(Sz::Q, ea(lhs), rhs.value);
  setCC(cond, dest);
}

template <typename T1, typename T2>
void MacroAssembler::cmpPtrSet(Condition cond, T1 lhs, T2 rhs, Register dest) {
  cmpPtr(lhs, rhs);
  setCC(cond, dest);
}

void MacroAssembler::branch8(Condition cond, const Address& lhs, Imm32 rhs,
                             Label* label) {
  cmpImm(Sz::B, ea(lhs), uint8_t(rhs.value));
  j(cond, label);
}

void MacroAssembler::branch8(Condition cond, const BaseIndex& lhs, Register rhs,
                             Label* label) {
  // flags of lhs - rhs: the byte into D6, the compare there
  loadSized(Sz::B, ea(lhs), ScratchReg2, false);
  cmpReg(Sz::B, ScratchReg2, Rq(rhs));
  j(cond, label);
}

void MacroAssembler::branch16(Condition cond, const Address& lhs, Imm32 rhs,
                              Label* label) {
  cmpImm(Sz::W, ea(lhs), uint16_t(rhs.value));
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, Register lhs, Register rhs,
                              Label* label) {
  cmp32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, Register lhs, Imm32 imm,
                              Label* label) {
  cmp32(lhs, imm);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, const Address& lhs, Register rhs,
                              Label* label) {
  cmp32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, const Address& lhs, Imm32 rhs,
                              Label* label) {
  cmp32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, const AbsoluteAddress& lhs,
                              Register rhs, Label* label) {
  cmp32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, const AbsoluteAddress& lhs,
                              Imm32 rhs, Label* label) {
  cmp32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, const BaseIndex& lhs, Imm32 rhs,
                              Label* label) {
  cmp32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branch32(Condition cond, wasm::SymbolicAddress addr,
                              Imm32 imm, Label* label) {
  MOZ_CRASH("m68k64: no wasm");
}

void MacroAssembler::branch64(Condition cond, Register64 lhs, Imm64 val,
                              Label* success, Label* fail) {
  cmpImm(Sz::Q, Rq(lhs.reg), val.value);
  j(cond, success);
  if (fail) {
    jump(fail);
  }
}

void MacroAssembler::branch64(Condition cond, Register64 lhs, Register64 rhs,
                              Label* success, Label* fail) {
  cmpPtr(lhs.reg, rhs.reg);
  j(cond, success);
  if (fail) {
    jump(fail);
  }
}

void MacroAssembler::branch64(Condition cond, const Address& lhs, Imm64 val,
                              Label* success, Label* fail) {
  cmpImm(Sz::Q, ea(lhs), val.value);
  j(cond, success);
  if (fail) {
    jump(fail);
  }
}

void MacroAssembler::branch64(Condition cond, const Address& lhs,
                              Register64 rhs, Label* success, Label* fail) {
  cmpPtr(lhs, rhs.reg);
  j(cond, success);
  if (fail) {
    jump(fail);
  }
}

void MacroAssembler::branch64(Condition cond, const Address& lhs,
                              const Address& rhs, Register scratch,
                              Label* label) {
  MOZ_ASSERT(cond == Assembler::NotEqual || cond == Assembler::Equal,
             "other condition codes not supported");
  loadPtr(lhs, scratch);
  branchPtr(cond, rhs, scratch, label);
}

void MacroAssembler::branchPtr(Condition cond, Register lhs, Register rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, Register lhs, Imm32 rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, Register lhs, ImmPtr rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, Register lhs, ImmGCPtr rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, Register lhs, ImmWord rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const Address& lhs, Register rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const Address& lhs, ImmPtr rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const Address& lhs, ImmGCPtr rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const Address& lhs, ImmWord rhs,
                               Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const AbsoluteAddress& lhs,
                               Register rhs, Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const AbsoluteAddress& lhs,
                               ImmWord rhs, Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, wasm::SymbolicAddress lhs,
                               Register rhs, Label* label) {
  MOZ_CRASH("m68k64: no wasm");
}

void MacroAssembler::branchPtr(Condition cond, const BaseIndex& lhs,
                               Register rhs, Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPtr(Condition cond, const BaseIndex& lhs,
                               ImmWord rhs, Label* label) {
  cmpPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchPrivatePtr(Condition cond, const Address& lhs,
                                      Register rhs, Label* label) {
  branchPtr(cond, lhs, rhs, label);
}

void MacroAssembler::branchFloat(DoubleCondition cond, FloatRegister lhs,
                                 FloatRegister rhs, Label* label) {
  compareFloat(lhs, rhs);
  fj(cond, label);
}

void MacroAssembler::branchTruncateFloat32MaybeModUint32(FloatRegister src,
                                                         Register dest,
                                                         Label* fail) {
  truncateDoubleModUint32(src, dest, fail);
}

void MacroAssembler::branchTruncateFloat32ToInt32(FloatRegister src,
                                                  Register dest, Label* fail) {
  truncateDoubleToInt32(src, dest, fail);
}

void MacroAssembler::branchDouble(DoubleCondition cond, FloatRegister lhs,
                                  FloatRegister rhs, Label* label) {
  compareFloat(lhs, rhs);
  fj(cond, label);
}

void MacroAssembler::branchTruncateDoubleMaybeModUint32(FloatRegister src,
                                                        Register dest,
                                                        Label* fail) {
  truncateDoubleModUint32(src, dest, fail);
}

void MacroAssembler::branchTruncateDoubleToInt32(FloatRegister src,
                                                 Register dest, Label* fail) {
  truncateDoubleToInt32(src, dest, fail);
}

void MacroAssembler::branchInt64NotInPtrRange(Register64 src, Label* label) {
  // Pointers are 64 bits: every int64 fits.
}

void MacroAssembler::branchUInt64NotInPtrRange(Register64 src, Label* label) {
  branchTest64(Assembler::Signed, src, src, InvalidReg, label);
}

template <typename T>
void MacroAssembler::branchAdd32(Condition cond, T src, Register dest,
                                 Label* overflow) {
  aluFlags(AluOp::Add, Sz::L, src, dest);
  j(cond, overflow);
}

template <typename T>
void MacroAssembler::branchSub32(Condition cond, T src, Register dest,
                                 Label* overflow) {
  aluFlags(AluOp::Sub, Sz::L, src, dest);
  j(cond, overflow);
}

template <typename T>
void MacroAssembler::branchMul32(Condition cond, T src, Register dest,
                                 Label* overflow) {
  MOZ_ASSERT(cond == Assembler::Overflow);
  mulTo(true, Sz::L, mulSrc(src), dest);  // MULS.L sets V when the product does not fit
  j(cond, overflow);
}

template <typename T>
void MacroAssembler::branchRshift32(Condition cond, T src, Register dest,
                                    Label* label) {
  MOZ_ASSERT(cond == Zero || cond == NonZero);
  rshift32(src, dest);
  testReg(Sz::L, dest, Rq(dest));
  j(cond, label);
}

void MacroAssembler::branchNeg32(Condition cond, Register reg, Label* label) {
  MOZ_ASSERT(cond == Overflow);
  unaryReg(UnOp::Neg, Sz::L, reg);  // NEG.L of INT32_MIN sets V
  j(cond, label);
}

template <typename T>
void MacroAssembler::branchAddPtr(Condition cond, T src, Register dest,
                                  Label* label) {
  aluFlags(AluOp::Add, Sz::Q, src, dest);
  j(cond, label);
}

template <typename T>
void MacroAssembler::branchSubPtr(Condition cond, T src, Register dest,
                                  Label* label) {
  aluFlags(AluOp::Sub, Sz::Q, src, dest);
  j(cond, label);
}

void MacroAssembler::branchMulPtr(Condition cond, Register src, Register dest,
                                  Label* label) {
  MOZ_ASSERT(cond == Assembler::Overflow);
  mulTo(true, Sz::Q, Rq(src), dest);
  j(cond, label);
}

void MacroAssembler::branchNegPtr(Condition cond, Register reg, Label* label) {
  MOZ_ASSERT(cond == Overflow);
  unaryReg(UnOp::Neg, Sz::Q, reg);
  j(cond, label);
}

void MacroAssembler::decBranchPtr(Condition cond, Register lhs, Imm32 rhs,
                                  Label* label) {
  aluFlags(AluOp::Sub, Sz::Q, rhs, lhs);
  j(cond, label);
}

void MacroAssembler::branchTest32(Condition cond, Register lhs, Register rhs,
                                  Label* label) {
  test32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTest32(Condition cond, Register lhs, Imm32 rhs,
                                  Label* label) {
  test32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTest32(Condition cond, const Address& lhs, Imm32 rhs,
                                  Label* label) {
  test32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTest32(Condition cond, const AbsoluteAddress& lhs,
                                  Imm32 rhs, Label* label) {
  test32(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTestPtr(Condition cond, Register lhs, Register rhs,
                                   Label* label) {
  testPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTestPtr(Condition cond, Register lhs, Imm32 rhs,
                                   Label* label) {
  testPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTestPtr(Condition cond, Register lhs, ImmWord rhs,
                                   Label* label) {
  testPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTestPtr(Condition cond, const Address& lhs,
                                   Imm32 rhs, Label* label) {
  testPtr(lhs, rhs);
  j(cond, label);
}

void MacroAssembler::branchTest64(Condition cond, Register64 lhs,
                                  Register64 rhs, Register temp, Label* success,
                                  Label* fail) {
  testPtr(lhs.reg, rhs.reg);
  j(cond, success);
  if (fail) {
    jump(fail);
  }
}

void MacroAssembler::branchTest64(Condition cond, Register64 lhs, Imm64 rhs,
                                  Label* success, Label* fail) {
  testPtr(lhs.reg, ImmWord(rhs.value));
  j(cond, success);
  if (fail) {
    jump(fail);
  }
}

void MacroAssembler::branchTestUndefined(Condition cond, Register tag,
                                         Label* label) {
  j(testUndefined(cond, tag), label);
}

void MacroAssembler::branchTestUndefined(Condition cond,
                                         const ValueOperand& value,
                                         Label* label) {
  j(testUndefined(cond, value), label);
}

void MacroAssembler::branchTestUndefined(Condition cond, const Address& address,
                                         Label* label) {
  j(testUndefined(cond, address), label);
}

void MacroAssembler::branchTestUndefined(Condition cond,
                                         const BaseIndex& address,
                                         Label* label) {
  j(testUndefined(cond, address), label);
}

void MacroAssembler::branchTestInt32(Condition cond, Register tag,
                                     Label* label) {
  j(testInt32(cond, tag), label);
}

void MacroAssembler::branchTestInt32(Condition cond, const ValueOperand& value,
                                     Label* label) {
  j(testInt32(cond, value), label);
}

void MacroAssembler::branchTestInt32(Condition cond, const Address& address,
                                     Label* label) {
  j(testInt32(cond, address), label);
}

void MacroAssembler::branchTestInt32(Condition cond, const BaseIndex& address,
                                     Label* label) {
  j(testInt32(cond, address), label);
}

void MacroAssembler::branchTestInt32Truthy(bool b, const ValueOperand& value,
                                           Label* label) {
  j(testInt32Truthy(b, value), label);
}

void MacroAssembler::branchTestDouble(Condition cond, Register tag,
                                      Label* label) {
  j(testDouble(cond, tag), label);
}

void MacroAssembler::branchTestDouble(Condition cond, const ValueOperand& value,
                                      Label* label) {
  j(testDouble(cond, value), label);
}

void MacroAssembler::branchTestDouble(Condition cond, const Address& address,
                                      Label* label) {
  j(testDouble(cond, address), label);
}

void MacroAssembler::branchTestDouble(Condition cond, const BaseIndex& address,
                                      Label* label) {
  j(testDouble(cond, address), label);
}

void MacroAssembler::branchTestDoubleTruthy(bool b, FloatRegister value,
                                            Label* label) {
  // truthy: not zero and not NaN
  emit(m68k64enc::fopReg(m68k64enc::F_TST, F(value), 0));  // FTST FPn
  fj(b ? DoubleNotEqual : DoubleEqualOrUnordered, label);
}

void MacroAssembler::branchTestNumber(Condition cond, Register tag,
                                      Label* label) {
  j(testNumber(cond, tag), label);
}

void MacroAssembler::branchTestNumber(Condition cond, const ValueOperand& value,
                                      Label* label) {
  j(testNumber(cond, value), label);
}

void MacroAssembler::branchTestBoolean(Condition cond, Register tag,
                                       Label* label) {
  j(testBoolean(cond, tag), label);
}

void MacroAssembler::branchTestBoolean(Condition cond,
                                       const ValueOperand& value,
                                       Label* label) {
  j(testBoolean(cond, value), label);
}

void MacroAssembler::branchTestBoolean(Condition cond, const Address& address,
                                       Label* label) {
  j(testBoolean(cond, address), label);
}

void MacroAssembler::branchTestBoolean(Condition cond, const BaseIndex& address,
                                       Label* label) {
  j(testBoolean(cond, address), label);
}

void MacroAssembler::branchTestBooleanTruthy(bool b, const ValueOperand& value,
                                             Label* label) {
  j(testInt32Truthy(b, value), label);
}

void MacroAssembler::branchTestString(Condition cond, Register tag,
                                      Label* label) {
  j(testString(cond, tag), label);
}

void MacroAssembler::branchTestString(Condition cond, const ValueOperand& value,
                                      Label* label) {
  j(testString(cond, value), label);
}

void MacroAssembler::branchTestString(Condition cond, const Address& address,
                                      Label* label) {
  j(testString(cond, address), label);
}

void MacroAssembler::branchTestString(Condition cond, const BaseIndex& address,
                                      Label* label) {
  j(testString(cond, address), label);
}

void MacroAssembler::branchTestStringTruthy(bool b, const ValueOperand& value,
                                            Label* label) {
  j(testStringTruthy(b, value), label);
}

void MacroAssembler::branchTestSymbol(Condition cond, Register tag,
                                      Label* label) {
  j(testSymbol(cond, tag), label);
}

void MacroAssembler::branchTestSymbol(Condition cond, const ValueOperand& value,
                                      Label* label) {
  j(testSymbol(cond, value), label);
}

void MacroAssembler::branchTestSymbol(Condition cond, const BaseIndex& address,
                                      Label* label) {
  j(testSymbol(cond, address), label);
}

void MacroAssembler::branchTestSymbol(Condition cond, const Address& address,
                                      Label* label) {
  j(testSymbol(cond, address), label);
}

void MacroAssembler::branchTestBigInt(Condition cond, Register tag,
                                      Label* label) {
  j(testBigInt(cond, tag), label);
}

void MacroAssembler::branchTestBigInt(Condition cond, const ValueOperand& value,
                                      Label* label) {
  j(testBigInt(cond, value), label);
}

void MacroAssembler::branchTestBigInt(Condition cond, const Address& address,
                                      Label* label) {
  j(testBigInt(cond, address), label);
}

void MacroAssembler::branchTestBigInt(Condition cond, const BaseIndex& address,
                                      Label* label) {
  j(testBigInt(cond, address), label);
}

void MacroAssembler::branchTestBigIntTruthy(bool b, const ValueOperand& value,
                                            Label* label) {
  j(testBigIntTruthy(b, value), label);
}

void MacroAssembler::branchTestNull(Condition cond, Register tag,
                                    Label* label) {
  j(testNull(cond, tag), label);
}

void MacroAssembler::branchTestNull(Condition cond, const ValueOperand& value,
                                    Label* label) {
  j(testNull(cond, value), label);
}

void MacroAssembler::branchTestNull(Condition cond, const Address& address,
                                    Label* label) {
  j(testNull(cond, address), label);
}

void MacroAssembler::branchTestNull(Condition cond, const BaseIndex& address,
                                    Label* label) {
  j(testNull(cond, address), label);
}

void MacroAssembler::branchTestObject(Condition cond, Register tag,
                                      Label* label) {
  j(testObject(cond, tag), label);
}

void MacroAssembler::branchTestObject(Condition cond, const ValueOperand& value,
                                      Label* label) {
  j(testObject(cond, value), label);
}

void MacroAssembler::branchTestObject(Condition cond, const Address& address,
                                      Label* label) {
  j(testObject(cond, address), label);
}

void MacroAssembler::branchTestObject(Condition cond, const BaseIndex& address,
                                      Label* label) {
  j(testObject(cond, address), label);
}

void MacroAssembler::branchTestPrimitive(Condition cond,
                                         const ValueOperand& value,
                                         Label* label) {
  j(testPrimitive(cond, value), label);
}

void MacroAssembler::branchTestGCThing(Condition cond, const Address& address,
                                       Label* label) {
  j(testGCThing(cond, address), label);
}

void MacroAssembler::branchTestGCThing(Condition cond, const BaseIndex& address,
                                       Label* label) {
  j(testGCThing(cond, address), label);
}

void MacroAssembler::branchTestGCThing(Condition cond,
                                       const ValueOperand& address,
                                       Label* label) {
  j(testGCThing(cond, address), label);
}

template <typename T>
void MacroAssembler::branchTestGCThingImpl(Condition cond, const T& address,
                                           Label* label) {
  j(testGCThing(cond, address), label);
}

void MacroAssembler::branchTestPrimitive(Condition cond, Register tag,
                                         Label* label) {
  j(testPrimitive(cond, tag), label);
}

void MacroAssembler::branchTestMagic(Condition cond, Register tag,
                                     Label* label) {
  j(testMagic(cond, tag), label);
}

void MacroAssembler::branchTestMagic(Condition cond, const Address& address,
                                     Label* label) {
  j(testMagic(cond, address), label);
}

void MacroAssembler::branchTestMagic(Condition cond, const BaseIndex& address,
                                     Label* label) {
  j(testMagic(cond, address), label);
}

void MacroAssembler::branchTestMagic(Condition cond, const ValueOperand& value,
                                     Label* label) {
  j(testMagic(cond, value), label);
}

void MacroAssembler::branchTestMagic(Condition cond, const Address& valaddr,
                                     JSWhyMagic why, Label* label) {
  uint64_t magic = MagicValue(why).asRawBits();
  cmpImm(Sz::Q, ea(valaddr), magic);
  j(cond, label);
}

void MacroAssembler::branchTestMagic(Condition cond, const BaseIndex& valaddr,
                                     JSWhyMagic why, Label* label) {
  uint64_t magic = MagicValue(why).asRawBits();
  cmpImm(Sz::Q, ea(valaddr), magic);
  j(cond, label);
}

template <typename T>
void MacroAssembler::branchTestValue(Condition cond, const T& lhs,
                                     const ValueOperand& rhs, Label* label) {
  MOZ_ASSERT(cond == Equal || cond == NotEqual);
  cmpPtr(lhs, rhs.valueReg());
  j(cond, label);
}

template <typename T>
void MacroAssembler::testNumberSet(Condition cond, const T& src,
                                   Register dest) {
  cond = testNumber(cond, src);
  setCC(cond, dest);
}

template <typename T>
void MacroAssembler::testBooleanSet(Condition cond, const T& src,
                                    Register dest) {
  cond = testBoolean(cond, src);
  setCC(cond, dest);
}

template <typename T>
void MacroAssembler::testStringSet(Condition cond, const T& src,
                                   Register dest) {
  cond = testString(cond, src);
  setCC(cond, dest);
}

template <typename T>
void MacroAssembler::testSymbolSet(Condition cond, const T& src,
                                   Register dest) {
  cond = testSymbol(cond, src);
  setCC(cond, dest);
}

template <typename T>
void MacroAssembler::testBigIntSet(Condition cond, const T& src,
                                   Register dest) {
  cond = testBigInt(cond, src);
  setCC(cond, dest);
}

void MacroAssembler::branchToComputedAddress(const BaseIndex& addr) {
  loadPtr(addr, ScratchAddrReg);
  emit(m68k64enc::jmp(Ea::ind(R(ScratchAddrReg))));
}

void MacroAssembler::cmp32Move32(Condition cond, Register lhs, Imm32 rhs,
                                 Register src, Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movl(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32Move32(Condition cond, Register lhs, Register rhs,
                                 Register src, Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movl(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32Move32(Condition cond, Register lhs,
                                 const Address& rhs, Register src,
                                 Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movl(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32MovePtr(Condition cond, Register lhs, Imm32 rhs,
                                  Register src, Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::cmpPtrMovePtr(Condition cond, Register lhs, Imm32 rhs,
                                   Register src, Register dest) {
  Label skip;
  cmpPtr(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::cmpPtrMovePtr(Condition cond, Register lhs, Register rhs,
                                   Register src, Register dest) {
  Label skip;
  cmpPtr(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::cmpPtrMovePtr(Condition cond, Register lhs,
                                   const Address& rhs, Register src,
                                   Register dest) {
  Label skip;
  cmpPtr(lhs, rhs);
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32Load32(Condition cond, Register lhs,
                                 const Address& rhs, const Address& src,
                                 Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  load32(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32Load32(Condition cond, Register lhs, Register rhs,
                                 const Address& src, Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  load32(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32Load32(Condition cond, Register lhs, Imm32 rhs,
                                 const Address& src, Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  load32(src, dest);
  bind(&skip);
}

void MacroAssembler::cmp32LoadPtr(Condition cond, const Address& lhs, Imm32 rhs,
                                  const Address& src, Register dest) {
  Label skip;
  cmp32(lhs, rhs);
  j(InvertCondition(cond), &skip);
  loadPtr(src, dest);
  bind(&skip);
}

void MacroAssembler::test32LoadPtr(Condition cond, const Address& addr,
                                   Imm32 mask, const Address& src,
                                   Register dest) {
  Label skip;
  test32(addr, mask);
  j(InvertCondition(cond), &skip);
  loadPtr(src, dest);
  bind(&skip);
}

void MacroAssembler::test32MovePtr(Condition cond, Register operand, Imm32 mask,
                                   Register src, Register dest) {
  Label skip;
  test32(operand, mask);
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::test32MovePtr(Condition cond, const Address& addr,
                                   Imm32 mask, Register src, Register dest) {
  Label skip;
  test32(addr, mask);
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::spectreMovePtr(Condition cond, Register src,
                                    Register dest) {
  Label skip;
  j(InvertCondition(cond), &skip);
  movq(src, dest);
  bind(&skip);
}

void MacroAssembler::spectreZeroRegister(Condition cond, Register scratch,
                                         Register dest) {
  Label skip;
  j(InvertCondition(cond), &skip);
  movImm64(0, dest);
  bind(&skip);
}

void MacroAssembler::spectreBoundsCheck32(Register index, Register length,
                                          Register maybeScratch,
                                          Label* failure) {
  MOZ_ASSERT(length != maybeScratch);
  MOZ_ASSERT(index != maybeScratch);
  branch32(Assembler::BelowOrEqual, length, index, failure);
}

void MacroAssembler::spectreBoundsCheck32(Register index, const Address& length,
                                          Register maybeScratch,
                                          Label* failure) {
  MOZ_ASSERT(index != length.base);
  MOZ_ASSERT(index != maybeScratch);
  branch32(Assembler::BelowOrEqual, length, index, failure);
}

void MacroAssembler::spectreBoundsCheckPtr(Register index, Register length,
                                           Register maybeScratch,
                                           Label* failure) {
  MOZ_ASSERT(length != maybeScratch);
  MOZ_ASSERT(index != maybeScratch);
  branchPtr(Assembler::BelowOrEqual, length, index, failure);
}

void MacroAssembler::spectreBoundsCheckPtr(Register index,
                                           const Address& length,
                                           Register maybeScratch,
                                           Label* failure) {
  MOZ_ASSERT(index != length.base);
  MOZ_ASSERT(index != maybeScratch);
  branchPtr(Assembler::BelowOrEqual, length, index, failure);
}

FaultingCodeOffset MacroAssembler::storeFloat32(FloatRegister src,
                                                const Address& addr) {
  FaultingCodeOffset fco(currentOffset());
  fstoreMem(FFmt::S, src, ea(addr));
  return fco;
}

FaultingCodeOffset MacroAssembler::storeFloat32(FloatRegister src,
                                                const BaseIndex& addr) {
  FaultingCodeOffset fco(currentOffset());
  fstoreMem(FFmt::S, src, ea(addr));
  return fco;
}

FaultingCodeOffset MacroAssembler::storeDouble(FloatRegister src,
                                               const Address& addr) {
  FaultingCodeOffset fco(currentOffset());
  fstoreMem(FFmt::D, src, ea(addr));
  return fco;
}

FaultingCodeOffset MacroAssembler::storeDouble(FloatRegister src,
                                               const BaseIndex& addr) {
  FaultingCodeOffset fco(currentOffset());
  fstoreMem(FFmt::D, src, ea(addr));
  return fco;
}

FaultingCodeOffset MacroAssembler::storeFloat16(FloatRegister src,
                                                const Address& dest, Register) {
  MOZ_CRASH("Not supported for this target");
}

FaultingCodeOffset MacroAssembler::storeFloat16(FloatRegister src,
                                                const BaseIndex& dest,
                                                Register) {
  MOZ_CRASH("Not supported for this target");
}

void MacroAssembler::memoryBarrier(MemoryBarrier barrier) {
  // The 68100EC64 keeps the 68040's bus order for aligned accesses; NOP synchronises the
  // pipeline. Loads and stores are not reordered against each other by the emulator.
  if (!barrier.isNone()) {
    nop();
  }
}

void MacroAssembler::clampIntToUint8(Register reg) {
  // (uint32)reg <= 255: as it is; otherwise 0 for a negative value and 255 for a large one
  Label done;
  Register w = dwork(reg);
  if (w != reg) {
    movq(reg, w);
  }
  cmpImm(Sz::L, Rq(w), 255);
  j(BelowOrEqual, &done);
  emit(m68k64enc::unary(UnOp::Tst, Sz::L, Rq(w)));
  emit(m68k64enc::scc(m68k64enc::CC_PL, Rq(w)));
  aluImmReg(AluOp::And, Sz::L, 0xFF, w);
  bind(&done);
  dfinish(reg);
}

void MacroAssembler::fallibleUnboxPtr(const ValueOperand& src, Register dest,
                                      JSValueType type, Label* fail) {
  MOZ_ASSERT(type == JSVAL_TYPE_OBJECT || type == JSVAL_TYPE_STRING ||
             type == JSVAL_TYPE_SYMBOL || type == JSVAL_TYPE_BIGINT);
  // the Value with the expected tag cleared is a payload (below 2^47) only if the tag was it
  unboxNonDouble(src, dest, type);
  cmpImm(Sz::Q, Rq(dest), uint64_t(1) << JSVAL_TAG_SHIFT);
  j(AboveOrEqual, fail);
}

void MacroAssembler::fallibleUnboxPtr(const Address& src, Register dest,
                                      JSValueType type, Label* fail) {
  MOZ_ASSERT(type == JSVAL_TYPE_OBJECT || type == JSVAL_TYPE_STRING ||
             type == JSVAL_TYPE_SYMBOL || type == JSVAL_TYPE_BIGINT);
  // the Value with the expected tag cleared is a payload (below 2^47) only if the tag was it
  unboxNonDouble(src, dest, type);
  cmpImm(Sz::Q, Rq(dest), uint64_t(1) << JSVAL_TAG_SHIFT);
  j(AboveOrEqual, fail);
}

void MacroAssembler::fallibleUnboxPtr(const BaseIndex& src, Register dest,
                                      JSValueType type, Label* fail) {
  MOZ_ASSERT(type == JSVAL_TYPE_OBJECT || type == JSVAL_TYPE_STRING ||
             type == JSVAL_TYPE_SYMBOL || type == JSVAL_TYPE_BIGINT);
  // the Value with the expected tag cleared is a payload (below 2^47) only if the tag was it
  unboxNonDouble(src, dest, type);
  cmpImm(Sz::Q, Rq(dest), uint64_t(1) << JSVAL_TAG_SHIFT);
  j(AboveOrEqual, fail);
}

void MacroAssembler::wasmAddSubI128HI64(Register lhsLo, Register lhsHi,
                                        Register rhsLo, Register rhsHi,
                                        Register output, bool isAdd) {
  MOZ_CRASH("m68k64: no wasm");
}

void MacroAssembler::wasmMulI64WideHI64(Register lhs, Register rhs,
                                        Register output, bool isSigned) {
  MOZ_CRASH("m68k64: no wasm");
}

//}}} check_macroassembler_style

// ===============================================================
// The platform class's inline methods

void MacroAssemblerM68k64::incrementInt32Value(const Address& addr) {
  // the payload is the low half, at +4
  emit(m68k64enc::addq(false, Sz::L, 1, ea(Address(addr.base, addr.offset + PayloadOffset))));
}

void MacroAssemblerM68k64::unboxValue(const ValueOperand& src, AnyRegister dest,
                                      JSValueType type) {
  if (dest.isFloat()) {
    Label notInt32, end;
    asMasm().branchTestInt32(Assembler::NotEqual, src, &notInt32);
    convertInt32ToDouble(src.valueReg(), dest.fpu());
    jump(&end);
    bind(&notInt32);
    unboxDouble(src, dest.fpu());
    bind(&end);
  } else {
    unboxNonDouble(src, dest.gpr(), type);
  }
}

template <typename T>
void MacroAssemblerM68k64::loadInt32OrDouble(const T& src, FloatRegister dest) {
  Label notInt32, end;
  asMasm().branchTestInt32(Assembler::NotEqual, src, &notInt32);
  convertInt32ToDouble(src, dest);  // reads the payload half
  jump(&end);
  bind(&notInt32);
  loadDouble(src, dest);
  bind(&end);
}

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_MacroAssembler_m68k64_inl_h */
