/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// Ion on m68k64: not yet (stage 3, docs/armithlon/m68k64-jit.md). Ion is off by default on m68k64;
// these are the platform's CodeGenerator visitors, so the shared Ion code links.

#include "jit/CodeGenerator.h"

#include "jit/MacroAssembler-inl.h"
#include "jit/shared/CodeGenerator-shared-inl.h"

using namespace js;
using namespace js::jit;

void CodeGenerator::visitAddI(LAddI*) { MOZ_CRASH("m68k64: no Ion yet (visitAddI)"); }
void CodeGenerator::visitAddI64(LAddI64*) { MOZ_CRASH("m68k64: no Ion yet (visitAddI64)"); }
void CodeGenerator::visitAddIntPtr(LAddIntPtr*) { MOZ_CRASH("m68k64: no Ion yet (visitAddIntPtr)"); }
void CodeGenerator::visitAsmJSLoadHeap(LAsmJSLoadHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitAsmJSLoadHeap)"); }
void CodeGenerator::visitAsmJSStoreHeap(LAsmJSStoreHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitAsmJSStoreHeap)"); }
void CodeGenerator::visitAtomicExchangeTypedArrayElement(LAtomicExchangeTypedArrayElement*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicExchangeTypedArrayElement)"); }
void CodeGenerator::visitAtomicExchangeTypedArrayElement64(LAtomicExchangeTypedArrayElement64*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicExchangeTypedArrayElement64)"); }
void CodeGenerator::visitAtomicLoad64(LAtomicLoad64*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicLoad64)"); }
void CodeGenerator::visitAtomicStore64(LAtomicStore64*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicStore64)"); }
void CodeGenerator::visitAtomicTypedArrayElementBinop(LAtomicTypedArrayElementBinop*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicTypedArrayElementBinop)"); }
void CodeGenerator::visitAtomicTypedArrayElementBinop64(LAtomicTypedArrayElementBinop64*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicTypedArrayElementBinop64)"); }
void CodeGenerator::visitAtomicTypedArrayElementBinopForEffect(LAtomicTypedArrayElementBinopForEffect*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicTypedArrayElementBinopForEffect)"); }
void CodeGenerator::visitAtomicTypedArrayElementBinopForEffect64(LAtomicTypedArrayElementBinopForEffect64*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicTypedArrayElementBinopForEffect64)"); }
void CodeGenerator::visitBitNotI(LBitNotI*) { MOZ_CRASH("m68k64: no Ion yet (visitBitNotI)"); }
void CodeGenerator::visitBitNotI64(LBitNotI64*) { MOZ_CRASH("m68k64: no Ion yet (visitBitNotI64)"); }
void CodeGenerator::visitBitOpI(LBitOpI*) { MOZ_CRASH("m68k64: no Ion yet (visitBitOpI)"); }
void CodeGenerator::visitBitOpI64(LBitOpI64*) { MOZ_CRASH("m68k64: no Ion yet (visitBitOpI64)"); }
void CodeGenerator::visitBox(LBox*) { MOZ_CRASH("m68k64: no Ion yet (visitBox)"); }
void CodeGenerator::visitCompareD(LCompareD*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareD)"); }
void CodeGenerator::visitCompareDAndBranch(LCompareDAndBranch*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareDAndBranch)"); }
void CodeGenerator::visitCompareExchangeTypedArrayElement(LCompareExchangeTypedArrayElement*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareExchangeTypedArrayElement)"); }
void CodeGenerator::visitCompareExchangeTypedArrayElement64(LCompareExchangeTypedArrayElement64*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareExchangeTypedArrayElement64)"); }
void CodeGenerator::visitCompareF(LCompareF*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareF)"); }
void CodeGenerator::visitCompareFAndBranch(LCompareFAndBranch*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareFAndBranch)"); }
void CodeGenerator::visitDivI(LDivI*) { MOZ_CRASH("m68k64: no Ion yet (visitDivI)"); }
void CodeGenerator::visitDivPowTwoI(LDivPowTwoI*) { MOZ_CRASH("m68k64: no Ion yet (visitDivPowTwoI)"); }
void CodeGenerator::visitEffectiveAddress2(LEffectiveAddress2*) { MOZ_CRASH("m68k64: no Ion yet (visitEffectiveAddress2)"); }
void CodeGenerator::visitEffectiveAddress3(LEffectiveAddress3*) { MOZ_CRASH("m68k64: no Ion yet (visitEffectiveAddress3)"); }
void CodeGenerator::visitExtendInt32ToInt64(LExtendInt32ToInt64*) { MOZ_CRASH("m68k64: no Ion yet (visitExtendInt32ToInt64)"); }
void CodeGenerator::visitMathD(LMathD*) { MOZ_CRASH("m68k64: no Ion yet (visitMathD)"); }
void CodeGenerator::visitMathF(LMathF*) { MOZ_CRASH("m68k64: no Ion yet (visitMathF)"); }
void CodeGenerator::visitMinMaxD(LMinMaxD*) { MOZ_CRASH("m68k64: no Ion yet (visitMinMaxD)"); }
void CodeGenerator::visitMinMaxF(LMinMaxF*) { MOZ_CRASH("m68k64: no Ion yet (visitMinMaxF)"); }
void CodeGenerator::visitModI(LModI*) { MOZ_CRASH("m68k64: no Ion yet (visitModI)"); }
void CodeGenerator::visitModPowTwoI(LModPowTwoI*) { MOZ_CRASH("m68k64: no Ion yet (visitModPowTwoI)"); }
void CodeGenerator::visitMulI(LMulI*) { MOZ_CRASH("m68k64: no Ion yet (visitMulI)"); }
void CodeGenerator::visitMulI64(LMulI64*) { MOZ_CRASH("m68k64: no Ion yet (visitMulI64)"); }
void CodeGenerator::visitMulIntPtr(LMulIntPtr*) { MOZ_CRASH("m68k64: no Ion yet (visitMulIntPtr)"); }
void CodeGenerator::visitNegD(LNegD*) { MOZ_CRASH("m68k64: no Ion yet (visitNegD)"); }
void CodeGenerator::visitNegF(LNegF*) { MOZ_CRASH("m68k64: no Ion yet (visitNegF)"); }
void CodeGenerator::visitNegI(LNegI*) { MOZ_CRASH("m68k64: no Ion yet (visitNegI)"); }
void CodeGenerator::visitNegI64(LNegI64*) { MOZ_CRASH("m68k64: no Ion yet (visitNegI64)"); }
void CodeGenerator::visitNotD(LNotD*) { MOZ_CRASH("m68k64: no Ion yet (visitNotD)"); }
void CodeGenerator::visitNotF(LNotF*) { MOZ_CRASH("m68k64: no Ion yet (visitNotF)"); }
void CodeGenerator::visitPowHalfD(LPowHalfD*) { MOZ_CRASH("m68k64: no Ion yet (visitPowHalfD)"); }
void CodeGenerator::visitShiftI(LShiftI*) { MOZ_CRASH("m68k64: no Ion yet (visitShiftI)"); }
void CodeGenerator::visitShiftI64(LShiftI64*) { MOZ_CRASH("m68k64: no Ion yet (visitShiftI64)"); }
void CodeGenerator::visitShiftIntPtr(LShiftIntPtr*) { MOZ_CRASH("m68k64: no Ion yet (visitShiftIntPtr)"); }
void CodeGenerator::visitSignExtendInt64(LSignExtendInt64*) { MOZ_CRASH("m68k64: no Ion yet (visitSignExtendInt64)"); }
void CodeGenerator::visitSimd128(LSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitSimd128)"); }
void CodeGenerator::visitSubI(LSubI*) { MOZ_CRASH("m68k64: no Ion yet (visitSubI)"); }
void CodeGenerator::visitSubI64(LSubI64*) { MOZ_CRASH("m68k64: no Ion yet (visitSubI64)"); }
void CodeGenerator::visitSubIntPtr(LSubIntPtr*) { MOZ_CRASH("m68k64: no Ion yet (visitSubIntPtr)"); }
void CodeGenerator::visitTestDAndBranch(LTestDAndBranch*) { MOZ_CRASH("m68k64: no Ion yet (visitTestDAndBranch)"); }
void CodeGenerator::visitTestFAndBranch(LTestFAndBranch*) { MOZ_CRASH("m68k64: no Ion yet (visitTestFAndBranch)"); }
void CodeGenerator::visitTruncateDToInt32(LTruncateDToInt32*) { MOZ_CRASH("m68k64: no Ion yet (visitTruncateDToInt32)"); }
void CodeGenerator::visitTruncateFToInt32(LTruncateFToInt32*) { MOZ_CRASH("m68k64: no Ion yet (visitTruncateFToInt32)"); }
void CodeGenerator::visitUnbox(LUnbox*) { MOZ_CRASH("m68k64: no Ion yet (visitUnbox)"); }
void CodeGenerator::visitUrshD(LUrshD*) { MOZ_CRASH("m68k64: no Ion yet (visitUrshD)"); }
void CodeGenerator::visitWasmAddOffset(LWasmAddOffset*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAddOffset)"); }
void CodeGenerator::visitWasmAddOffset64(LWasmAddOffset64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAddOffset64)"); }
void CodeGenerator::visitWasmAtomicBinopHeap(LWasmAtomicBinopHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAtomicBinopHeap)"); }
void CodeGenerator::visitWasmAtomicBinopHeapForEffect(LWasmAtomicBinopHeapForEffect*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAtomicBinopHeapForEffect)"); }
void CodeGenerator::visitWasmAtomicExchangeHeap(LWasmAtomicExchangeHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAtomicExchangeHeap)"); }
void CodeGenerator::visitWasmBinarySimd128(LWasmBinarySimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmBinarySimd128)"); }
void CodeGenerator::visitWasmBinarySimd128WithConstant(LWasmBinarySimd128WithConstant*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmBinarySimd128WithConstant)"); }
void CodeGenerator::visitWasmBuiltinTruncateDToInt32(LWasmBuiltinTruncateDToInt32*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmBuiltinTruncateDToInt32)"); }
void CodeGenerator::visitWasmBuiltinTruncateFToInt32(LWasmBuiltinTruncateFToInt32*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmBuiltinTruncateFToInt32)"); }
void CodeGenerator::visitWasmCompareAndSelect(LWasmCompareAndSelect*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmCompareAndSelect)"); }
void CodeGenerator::visitWasmCompareExchangeHeap(LWasmCompareExchangeHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmCompareExchangeHeap)"); }
void CodeGenerator::visitWasmConstantShiftSimd128(LWasmConstantShiftSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmConstantShiftSimd128)"); }
void CodeGenerator::visitWasmExtendU32Index(LWasmExtendU32Index*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmExtendU32Index)"); }
void CodeGenerator::visitWasmInt64ToSimd128(LWasmInt64ToSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmInt64ToSimd128)"); }
void CodeGenerator::visitWasmLoad(LWasmLoad*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmLoad)"); }
void CodeGenerator::visitWasmLoadI64(LWasmLoadI64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmLoadI64)"); }
void CodeGenerator::visitWasmLoadLaneSimd128(LWasmLoadLaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmLoadLaneSimd128)"); }
void CodeGenerator::visitWasmMulI64WideHI64(LWasmMulI64WideHI64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmMulI64WideHI64)"); }
void CodeGenerator::visitWasmPermuteSimd128(LWasmPermuteSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmPermuteSimd128)"); }
void CodeGenerator::visitWasmReduceAndBranchSimd128(LWasmReduceAndBranchSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReduceAndBranchSimd128)"); }
void CodeGenerator::visitWasmReduceSimd128(LWasmReduceSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReduceSimd128)"); }
void CodeGenerator::visitWasmReduceSimd128ToInt64(LWasmReduceSimd128ToInt64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReduceSimd128ToInt64)"); }
void CodeGenerator::visitWasmReplaceInt64LaneSimd128(LWasmReplaceInt64LaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReplaceInt64LaneSimd128)"); }
void CodeGenerator::visitWasmReplaceLaneSimd128(LWasmReplaceLaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReplaceLaneSimd128)"); }
void CodeGenerator::visitWasmScalarToSimd128(LWasmScalarToSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmScalarToSimd128)"); }
void CodeGenerator::visitWasmSelect(LWasmSelect*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmSelect)"); }
void CodeGenerator::visitWasmSelectI64(LWasmSelectI64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmSelectI64)"); }
void CodeGenerator::visitWasmShuffleSimd128(LWasmShuffleSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmShuffleSimd128)"); }
void CodeGenerator::visitWasmSignReplicationSimd128(LWasmSignReplicationSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmSignReplicationSimd128)"); }
void CodeGenerator::visitWasmStackArg(LWasmStackArg*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStackArg)"); }
void CodeGenerator::visitWasmStackArgI64(LWasmStackArgI64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStackArgI64)"); }
void CodeGenerator::visitWasmStore(LWasmStore*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStore)"); }
void CodeGenerator::visitWasmStoreI64(LWasmStoreI64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStoreI64)"); }
void CodeGenerator::visitWasmStoreLaneSimd128(LWasmStoreLaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStoreLaneSimd128)"); }
void CodeGenerator::visitWasmTernarySimd128(LWasmTernarySimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmTernarySimd128)"); }
void CodeGenerator::visitWasmTruncateToInt32(LWasmTruncateToInt32*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmTruncateToInt32)"); }
void CodeGenerator::visitWasmUint32ToDouble(LWasmUint32ToDouble*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmUint32ToDouble)"); }
void CodeGenerator::visitWasmUint32ToFloat32(LWasmUint32ToFloat32*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmUint32ToFloat32)"); }
void CodeGenerator::visitWasmUnarySimd128(LWasmUnarySimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmUnarySimd128)"); }
void CodeGenerator::visitWasmVariableShiftSimd128(LWasmVariableShiftSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmVariableShiftSimd128)"); }
void CodeGenerator::visitWasmWrapU32Index(LWasmWrapU32Index*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmWrapU32Index)"); }
void CodeGenerator::visitWrapInt64ToInt32(LWrapInt64ToInt32*) { MOZ_CRASH("m68k64: no Ion yet (visitWrapInt64ToInt32)"); }
