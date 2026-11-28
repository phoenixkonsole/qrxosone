/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef jit_m68k64_SharedICHelpers_m68k64_h
#define jit_m68k64_SharedICHelpers_m68k64_h

#include "jit/BaselineIC.h"
#include "jit/JitFrames.h"
#include "jit/MacroAssembler.h"
#include "jit/SharedICRegisters.h"

namespace js {
namespace jit {

// Distance from the stack top to the top Value inside an IC stub: the return address (JSR pushes
// it, as x86's CALL does).
static const size_t ICStackValueOffset = sizeof(void*);

inline void EmitRestoreTailCallReg(MacroAssembler& masm) { masm.Pop(ICTailCallReg); }

inline void EmitRepushTailCallReg(MacroAssembler& masm) { masm.Push(ICTailCallReg); }

inline void EmitCallIC(MacroAssembler& masm, CodeOffset* callOffset) {
  // The stub pointer must already be in ICStubReg.
  masm.call(Address(ICStubReg, ICStub::offsetOfStubCode()));
  *callOffset = CodeOffset(masm.currentOffset());
}

inline void EmitReturnFromIC(MacroAssembler& masm) { masm.ret(); }

inline void EmitBaselineLeaveStubFrame(MacroAssembler& masm) {
  Address stubAddr(FramePointer, BaselineStubFrameLayout::ICStubOffsetFromFP);
  masm.loadPtr(stubAddr, ICStubReg);

  masm.mov(FramePointer, StackPointer);
  masm.Pop(FramePointer);

  // The return address is on top of the stack, followed by the frame descriptor: MOVE.Q (SP)+,(SP)
  // overwrites the descriptor with it (the source's increment comes before the destination).
  masm.emit(m68k64enc::move(m68k64enc::Size::Q, m68k64enc::Ea::postInc(Assembler::R(StackPointer)),
                            m68k64enc::Ea::ind(Assembler::R(StackPointer))));
  masm.implicitPop(sizeof(void*));
}

template <typename AddrType>
inline void EmitPreBarrier(MacroAssembler& masm, const AddrType& addr, MIRType type) {
  masm.guardedCallPreBarrier(addr, type);
}

inline void EmitStubGuardFailure(MacroAssembler& masm) {
  // The next stub into ICStubReg; the return address is in place: jump to its code.
  masm.loadPtr(Address(ICStubReg, ICCacheIRStub::offsetOfNext()), ICStubReg);
  masm.jump(Address(ICStubReg, ICStub::offsetOfStubCode()));
}

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_SharedICHelpers_m68k64_h */
