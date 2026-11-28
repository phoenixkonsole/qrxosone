/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// Ion on m68k64: not yet (stage 3, docs/armithlon/m68k64-jit.md). Ion is off by default on m68k64;
// these are the platform's LIRGenerator visitors, so the shared Ion code links.

#include "jit/Lowering.h"
#include "jit/MIR-wasm.h"
#include "jit/MIR.h"

#include "jit/shared/Lowering-shared-inl.h"

using namespace js;
using namespace js::jit;

void LIRGenerator::visitAsmJSLoadHeap(MAsmJSLoadHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitAsmJSLoadHeap)"); }
void LIRGenerator::visitAsmJSStoreHeap(MAsmJSStoreHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitAsmJSStoreHeap)"); }
void LIRGenerator::visitAtomicExchangeTypedArrayElement(MAtomicExchangeTypedArrayElement*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicExchangeTypedArrayElement)"); }
void LIRGenerator::visitAtomicTypedArrayElementBinop(MAtomicTypedArrayElementBinop*) { MOZ_CRASH("m68k64: no Ion yet (visitAtomicTypedArrayElementBinop)"); }
void LIRGenerator::visitBox(MBox*) { MOZ_CRASH("m68k64: no Ion yet (visitBox)"); }
void LIRGenerator::visitCompareExchangeTypedArrayElement(MCompareExchangeTypedArrayElement*) { MOZ_CRASH("m68k64: no Ion yet (visitCompareExchangeTypedArrayElement)"); }
void LIRGenerator::visitCopySign(MCopySign*) { MOZ_CRASH("m68k64: no Ion yet (visitCopySign)"); }
void LIRGenerator::visitExtendInt32ToInt64(MExtendInt32ToInt64*) { MOZ_CRASH("m68k64: no Ion yet (visitExtendInt32ToInt64)"); }
void LIRGenerator::visitInt64ToFloatingPoint(MInt64ToFloatingPoint*) { MOZ_CRASH("m68k64: no Ion yet (visitInt64ToFloatingPoint)"); }
void LIRGenerator::visitReturnImpl(MDefinition* opd, bool isGenerator) { MOZ_CRASH("m68k64: no Ion yet (visitReturnImpl)"); }
void LIRGenerator::visitSignExtendInt64(MSignExtendInt64*) { MOZ_CRASH("m68k64: no Ion yet (visitSignExtendInt64)"); }
void LIRGenerator::visitSubstr(MSubstr*) { MOZ_CRASH("m68k64: no Ion yet (visitSubstr)"); }
void LIRGenerator::visitUnbox(MUnbox*) { MOZ_CRASH("m68k64: no Ion yet (visitUnbox)"); }
void LIRGenerator::visitWasmAtomicBinopHeap(MWasmAtomicBinopHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAtomicBinopHeap)"); }
void LIRGenerator::visitWasmAtomicExchangeHeap(MWasmAtomicExchangeHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmAtomicExchangeHeap)"); }
void LIRGenerator::visitWasmBinarySimd128(MWasmBinarySimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmBinarySimd128)"); }
void LIRGenerator::visitWasmBinarySimd128WithConstant(MWasmBinarySimd128WithConstant*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmBinarySimd128WithConstant)"); }
void LIRGenerator::visitWasmCompareExchangeHeap(MWasmCompareExchangeHeap*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmCompareExchangeHeap)"); }
void LIRGenerator::visitWasmLoad(MWasmLoad*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmLoad)"); }
void LIRGenerator::visitWasmLoadLaneSimd128(MWasmLoadLaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmLoadLaneSimd128)"); }
void LIRGenerator::visitWasmReduceSimd128(MWasmReduceSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReduceSimd128)"); }
void LIRGenerator::visitWasmReplaceLaneSimd128(MWasmReplaceLaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmReplaceLaneSimd128)"); }
void LIRGenerator::visitWasmScalarToSimd128(MWasmScalarToSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmScalarToSimd128)"); }
void LIRGenerator::visitWasmShiftSimd128(MWasmShiftSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmShiftSimd128)"); }
void LIRGenerator::visitWasmShuffleSimd128(MWasmShuffleSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmShuffleSimd128)"); }
void LIRGenerator::visitWasmStore(MWasmStore*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStore)"); }
void LIRGenerator::visitWasmStoreLaneSimd128(MWasmStoreLaneSimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmStoreLaneSimd128)"); }
void LIRGenerator::visitWasmTernarySimd128(MWasmTernarySimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmTernarySimd128)"); }
void LIRGenerator::visitWasmTruncateToInt64(MWasmTruncateToInt64*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmTruncateToInt64)"); }
void LIRGenerator::visitWasmUnarySimd128(MWasmUnarySimd128*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmUnarySimd128)"); }
void LIRGenerator::visitWasmUnsignedToDouble(MWasmUnsignedToDouble*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmUnsignedToDouble)"); }
void LIRGenerator::visitWasmUnsignedToFloat32(MWasmUnsignedToFloat32*) { MOZ_CRASH("m68k64: no Ion yet (visitWasmUnsignedToFloat32)"); }
