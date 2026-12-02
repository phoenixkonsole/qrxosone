/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef jit_m68k64_SharedICHelpers_m68k64_inl_h
#define jit_m68k64_SharedICHelpers_m68k64_inl_h

#include "jit/BaselineFrame.h"
#include "jit/SharedICHelpers.h"

#include "jit/MacroAssembler-inl.h"

namespace js {
namespace jit {

inline void EmitBaselineTailCallVM(TrampolinePtr target, MacroAssembler& masm, uint32_t argSize) {
#ifdef DEBUG
  ScratchRegisterScope scratch(masm);
  // R0 and R1 have been pushed: the frame size without the VMFunction's arguments.
  masm.movePtr(FramePointer, scratch);
  masm.subPtr(StackPointer, scratch);
  masm.subPtr(Imm32(argSize), scratch);
  Address frameSizeAddr(FramePointer, BaselineFrame::reverseOffsetOfDebugFrameSize());
  masm.store32(scratch, frameSizeAddr);
#endif

  // The frame descriptor, and the tail call.
  masm.push(FrameDescriptor(FrameType::BaselineJS));
  masm.push(ICTailCallReg);
  masm.jump(target);
}

inline void EmitBaselineCallVM(TrampolinePtr target, MacroAssembler& masm) {
  masm.push(FrameDescriptor(FrameType::BaselineStub));
  masm.call(target);
}

inline void EmitBaselineEnterStubFrame(MacroAssembler& masm, Register) {
#ifdef DEBUG
  // The frame size: FramePointer - StackPointer - the return address still on the stack.
  ScratchRegisterScope scratch(masm);
  masm.movePtr(FramePointer, scratch);
  masm.subPtr(StackPointer, scratch);
  masm.subPtr(Imm32(sizeof(void*)), scratch);
  Address frameSizeAddr(FramePointer, BaselineFrame::reverseOffsetOfDebugFrameSize());
  masm.store32(scratch, frameSizeAddr);
#endif

  // The return address on top again (MOVE.Q (SP),-(SP) reads before the decrement), the original
  // slot becomes the frame descriptor.
  masm.push(Address(StackPointer, 0));
  masm.adjustFrame(sizeof(void*));
  masm.storePtr(ImmWord(MakeFrameDescriptor(FrameType::BaselineJS)),
                Address(StackPointer, sizeof(uintptr_t)));

  // The old frame pointer, the new one, the stub.
  masm.Push(FramePointer);
  masm.mov(StackPointer, FramePointer);
  masm.Push(ICStubReg);
}

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_SharedICHelpers_m68k64_inl_h */
