/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef jit_m68k64_MoveEmitter_m68k64_h
#define jit_m68k64_MoveEmitter_m68k64_h

#include "jit/MacroAssembler.h"
#include "jit/MoveResolver.h"

namespace js {
namespace jit {

// Parallel moves; a cycle goes through a stack slot. Memory-to-memory moves use ScratchReg (and
// ScratchDoubleReg); the MacroAssembler's single operations take D6 and D7 for themselves.
class MoveEmitterM68k64 {
  bool inCycle_ = false;
  MacroAssembler& masm;
  uint32_t pushedAtStart_;
  int32_t pushedAtCycle_ = -1;

  void assertDone() { MOZ_ASSERT(!inCycle_); }
  Address cycleSlot(uint32_t slot, uint32_t subslot = 0) const;
  int32_t getAdjustedOffset(const MoveOperand& operand);
  Address getAdjustedAddress(const MoveOperand& operand);

  void emitMove(const MoveOperand& from, const MoveOperand& to);
  void emitInt32Move(const MoveOperand& from, const MoveOperand& to);
  void emitFloat32Move(const MoveOperand& from, const MoveOperand& to);
  void emitDoubleMove(const MoveOperand& from, const MoveOperand& to);
  void breakCycle(const MoveOperand& from, const MoveOperand& to, MoveOp::Type type,
                  uint32_t slot);
  void completeCycle(const MoveOperand& from, const MoveOperand& to, MoveOp::Type type,
                     uint32_t slot);
  void emit(const MoveOp& move);

 public:
  explicit MoveEmitterM68k64(MacroAssembler& masm)
      : masm(masm), pushedAtStart_(masm.framePushed()) {}
  ~MoveEmitterM68k64() { assertDone(); }
  void emit(const MoveResolver& moves);
  void finish();
  void setScratchRegister(Register) {}
};

using MoveEmitter = MoveEmitterM68k64;

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_MoveEmitter_m68k64_h */
