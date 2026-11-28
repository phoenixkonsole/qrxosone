/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "jit/m68k64/MoveEmitter-m68k64.h"

#include "jit/MacroAssembler-inl.h"

using namespace js;
using namespace js::jit;

Address MoveEmitterM68k64::cycleSlot(uint32_t slot, uint32_t subslot) const {
  int32_t offset = masm.framePushed() - pushedAtCycle_;
  return Address(StackPointer, offset + slot * sizeof(double) + subslot);
}

int32_t MoveEmitterM68k64::getAdjustedOffset(const MoveOperand& operand) {
  MOZ_ASSERT(operand.isMemoryOrEffectiveAddress());
  if (operand.base() != StackPointer) {
    return operand.disp();
  }
  // what was pushed since the moves were resolved moves the stack slots
  return operand.disp() + masm.framePushed() - pushedAtStart_;
}

Address MoveEmitterM68k64::getAdjustedAddress(const MoveOperand& operand) {
  return Address(operand.base(), getAdjustedOffset(operand));
}

void MoveEmitterM68k64::breakCycle(const MoveOperand& from, const MoveOperand& to,
                                   MoveOp::Type type, uint32_t slotId) {
  // to's old value into the cycle slot, before it is overwritten
  switch (type) {
    case MoveOp::FLOAT32:
    case MoveOp::DOUBLE:
      if (to.isMemory()) {
        ScratchDoubleScope fpscratch(masm);
        masm.loadDouble(getAdjustedAddress(to), fpscratch);
        masm.storeDouble(fpscratch, cycleSlot(slotId));
      } else {
        masm.storeDouble(to.floatReg().asDouble(), cycleSlot(slotId));
      }
      break;
    case MoveOp::INT32:
    case MoveOp::GENERAL:
      if (to.isMemory()) {
        ScratchRegisterScope scratch(masm);
        masm.loadPtr(getAdjustedAddress(to), scratch);
        masm.storePtr(scratch, cycleSlot(0));
      } else {
        masm.storePtr(to.reg(), cycleSlot(0));
      }
      break;
    default:
      MOZ_CRASH("Unexpected move type");
  }
}

void MoveEmitterM68k64::completeCycle(const MoveOperand& from, const MoveOperand& to,
                                      MoveOp::Type type, uint32_t slotId) {
  // the cycle slot into to
  switch (type) {
    case MoveOp::FLOAT32:
    case MoveOp::DOUBLE:
      if (to.isMemory()) {
        ScratchDoubleScope fpscratch(masm);
        masm.loadDouble(cycleSlot(slotId), fpscratch);
        masm.storeDouble(fpscratch, getAdjustedAddress(to));
      } else {
        masm.loadDouble(cycleSlot(slotId), to.floatReg().asDouble());
      }
      break;
    case MoveOp::INT32:
    case MoveOp::GENERAL:
      MOZ_ASSERT(slotId == 0);
      if (to.isMemory()) {
        ScratchRegisterScope scratch(masm);
        masm.loadPtr(cycleSlot(0), scratch);
        masm.storePtr(scratch, getAdjustedAddress(to));
      } else {
        masm.loadPtr(cycleSlot(0), to.reg());
      }
      break;
    default:
      MOZ_CRASH("Unexpected move type");
  }
}

void MoveEmitterM68k64::emitMove(const MoveOperand& from, const MoveOperand& to) {
  if (from.isGeneralReg()) {
    if (to.isGeneralReg()) {
      masm.movePtr(from.reg(), to.reg());
    } else if (to.isMemory()) {
      masm.storePtr(from.reg(), getAdjustedAddress(to));
    } else {
      MOZ_CRASH("Invalid emitMove arguments.");
    }
  } else if (from.isMemory()) {
    if (to.isGeneralReg()) {
      masm.loadPtr(getAdjustedAddress(from), to.reg());
    } else if (to.isMemory()) {
      ScratchRegisterScope scratch(masm);
      masm.loadPtr(getAdjustedAddress(from), scratch);
      masm.storePtr(scratch, getAdjustedAddress(to));
    } else {
      MOZ_CRASH("Invalid emitMove arguments.");
    }
  } else if (from.isEffectiveAddress()) {
    if (to.isGeneralReg()) {
      masm.computeEffectiveAddress(getAdjustedAddress(from), to.reg());
    } else if (to.isMemory()) {
      ScratchRegisterScope scratch(masm);
      masm.computeEffectiveAddress(getAdjustedAddress(from), scratch);
      masm.storePtr(scratch, getAdjustedAddress(to));
    } else {
      MOZ_CRASH("Invalid emitMove arguments.");
    }
  } else {
    MOZ_CRASH("Invalid emitMove arguments.");
  }
}

void MoveEmitterM68k64::emitInt32Move(const MoveOperand& from, const MoveOperand& to) {
  // a 32-bit value; in an ABI argument slot it lands in the slot's high half (the offset says so)
  if (from.isGeneralReg()) {
    if (to.isGeneralReg()) {
      masm.move32(from.reg(), to.reg());
    } else if (to.isMemory()) {
      masm.store32(from.reg(), getAdjustedAddress(to));
    } else {
      MOZ_CRASH("Invalid emitInt32Move arguments.");
    }
  } else if (from.isMemory()) {
    if (to.isGeneralReg()) {
      masm.load32(getAdjustedAddress(from), to.reg());
    } else if (to.isMemory()) {
      ScratchRegisterScope scratch(masm);
      masm.load32(getAdjustedAddress(from), scratch);
      masm.store32(scratch, getAdjustedAddress(to));
    } else {
      MOZ_CRASH("Invalid emitInt32Move arguments.");
    }
  } else if (from.isEffectiveAddress()) {
    if (to.isGeneralReg()) {
      masm.computeEffectiveAddress(getAdjustedAddress(from), to.reg());
    } else if (to.isMemory()) {
      ScratchRegisterScope scratch(masm);
      masm.computeEffectiveAddress(getAdjustedAddress(from), scratch);
      masm.store32(scratch, getAdjustedAddress(to));
    } else {
      MOZ_CRASH("Invalid emitInt32Move arguments.");
    }
  } else {
    MOZ_CRASH("Invalid emitInt32Move arguments.");
  }
}

void MoveEmitterM68k64::emitFloat32Move(const MoveOperand& from, const MoveOperand& to) {
  if (from.isFloatReg()) {
    if (to.isFloatReg()) {
      masm.moveFloat32(from.floatReg(), to.floatReg());
    } else if (to.isGeneralReg()) {
      masm.moveFromFloat32(from.floatReg(), to.reg());
    } else {
      masm.storeFloat32(from.floatReg(), getAdjustedAddress(to));
    }
  } else if (to.isFloatReg()) {
    if (from.isMemory()) {
      masm.loadFloat32(getAdjustedAddress(from), to.floatReg());
    } else {
      masm.moveToFloat32(from.reg(), to.floatReg());
    }
  } else if (to.isGeneralReg()) {
    masm.load32(getAdjustedAddress(from), to.reg());
  } else {
    ScratchRegisterScope scratch(masm);
    masm.load32(getAdjustedAddress(from), scratch);
    masm.store32(scratch, getAdjustedAddress(to));
  }
}

void MoveEmitterM68k64::emitDoubleMove(const MoveOperand& from, const MoveOperand& to) {
  if (from.isFloatReg()) {
    if (to.isFloatReg()) {
      masm.moveDouble(from.floatReg(), to.floatReg());
    } else if (to.isGeneralReg()) {
      masm.moveFromDouble(from.floatReg(), to.reg());
    } else {
      masm.storeDouble(from.floatReg(), getAdjustedAddress(to));
    }
  } else if (to.isFloatReg()) {
    if (from.isMemory()) {
      masm.loadDouble(getAdjustedAddress(from), to.floatReg());
    } else {
      masm.moveToDouble(from.reg(), to.floatReg());
    }
  } else if (to.isGeneralReg()) {
    masm.loadPtr(getAdjustedAddress(from), to.reg());
  } else {
    ScratchRegisterScope scratch(masm);
    masm.loadPtr(getAdjustedAddress(from), scratch);
    masm.storePtr(scratch, getAdjustedAddress(to));
  }
}

void MoveEmitterM68k64::emit(const MoveOp& move) {
  const MoveOperand& from = move.from();
  const MoveOperand& to = move.to();

  if (move.isCycleEnd() && move.isCycleBegin()) {
    // A fun consequence of aliased registers is you can have multiple cycles at once, and one
    // can end exactly where another begins.
    breakCycle(from, to, move.endCycleType(), move.cycleBeginSlot());
    completeCycle(from, to, move.type(), move.cycleEndSlot());
    return;
  }

  if (move.isCycleEnd()) {
    MOZ_ASSERT(inCycle_);
    completeCycle(from, to, move.type(), move.cycleEndSlot());
    MOZ_ASSERT(inCycle_ > 0);
    inCycle_ = false;
    return;
  }

  if (move.isCycleBegin()) {
    breakCycle(from, to, move.endCycleType(), move.cycleBeginSlot());
    inCycle_ = true;
  }

  switch (move.type()) {
    case MoveOp::FLOAT32:
      emitFloat32Move(from, to);
      break;
    case MoveOp::DOUBLE:
      emitDoubleMove(from, to);
      break;
    case MoveOp::INT32:
      emitInt32Move(from, to);
      break;
    case MoveOp::GENERAL:
      emitMove(from, to);
      break;
    default:
      MOZ_CRASH("Unexpected move type");
  }
}

void MoveEmitterM68k64::emit(const MoveResolver& moves) {
  if (moves.numCycles()) {
    static_assert(SpillSlotSize == 8);
    masm.reserveStack(moves.numCycles() * SpillSlotSize);
    pushedAtCycle_ = masm.framePushed();
  }
  for (size_t i = 0; i < moves.numMoves(); i++) {
    emit(moves.getMove(i));
  }
}

void MoveEmitterM68k64::finish() {
  assertDone();
  masm.freeStack(masm.framePushed() - pushedAtStart_);
}
