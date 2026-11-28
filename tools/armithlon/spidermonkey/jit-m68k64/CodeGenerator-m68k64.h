/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef jit_m68k64_CodeGenerator_m68k64_h
#define jit_m68k64_CodeGenerator_m68k64_h

#include "jit/shared/CodeGenerator-shared.h"

// Ion on m68k64: not yet (docs/armithlon/m68k64-jit.md, stage 3). Ion is off by default
// (JitOptions), these keep the shared code building.

namespace js {
namespace jit {

class CodeGeneratorM68k64 : public CodeGeneratorShared {
 protected:
  CodeGeneratorM68k64(MIRGenerator* gen, LIRGraph* graph, MacroAssembler* masm,
                    const wasm::CodeMetadata* wasmCodeMeta)
      : CodeGeneratorShared(gen, graph, masm, wasmCodeMeta) {}

  MoveOperand toMoveOperand(LAllocation) const { MOZ_CRASH(); }
  template <typename T1, typename T2>
  void bailoutCmp32(Assembler::Condition, T1, T2, LSnapshot*) {
    MOZ_CRASH();
  }
  template <typename T1, typename T2>
  void bailoutTest32(Assembler::Condition, T1, T2, LSnapshot*) {
    MOZ_CRASH();
  }
  template <typename T1, typename T2>
  void bailoutCmpPtr(Assembler::Condition, T1, T2, LSnapshot*) {
    MOZ_CRASH();
  }
  void bailoutIfFalseBool(Register, LSnapshot*) { MOZ_CRASH(); }
  void bailoutFrom(Label*, LSnapshot*) { MOZ_CRASH(); }
  void bailout(LSnapshot*) { MOZ_CRASH(); }
  void bailoutIf(Assembler::Condition, LSnapshot*) { MOZ_CRASH(); }
  bool generateOutOfLineCode() { MOZ_CRASH(); }
  void emitTableSwitchDispatch(MTableSwitch*, Register, Register) {
    MOZ_CRASH();
  }
  void emitBigIntPtrDiv(LBigIntPtrDiv*, Register, Register, Register) {
    MOZ_CRASH();
  }
  void emitBigIntPtrMod(LBigIntPtrMod*, Register, Register, Register) {
    MOZ_CRASH();
  }
  void generateInvalidateEpilogue() { MOZ_CRASH(); }
};

using CodeGeneratorSpecific = CodeGeneratorM68k64;

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_CodeGenerator_m68k64_h */
