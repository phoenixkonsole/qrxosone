/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/*
 * The 68100EC64's trampolines (docs/armithlon/m68k64-jit.md): x64's, with the m68k64 C ABI. A call
 * pushes the return address as on x86; C passes every argument on the stack in an 8-byte slot
 * (32-bit ones in the slot's high half) and keeps D2-D7 and A2-A6.
 */

#include "jit/Bailouts.h"
#include "jit/BaselineFrame.h"
#include "jit/CalleeToken.h"
#include "jit/JitFrames.h"
#include "jit/JitRuntime.h"
#include "jit/m68k64/SharedICRegisters-m68k64.h"
#include "jit/PerfSpewer.h"
#include "jit/VMFunctions.h"
#include "vm/JitActivation.h"  // js::jit::JitActivation
#include "vm/JSContext.h"

#include "jit/MacroAssembler-inl.h"

using namespace js;
using namespace js::jit;

// The stack entry of the EnterJIT trampoline, from its lowest address. Given a
// `CommonFrameLayout* frame` whose prevType() is CppToJSJit, it starts at
//   frame->callerFramePtr() + EnterJITStackEntry::offsetFromFP().
struct EnterJITStackEntry {
  static constexpr int32_t offsetFromFP() { return -int32_t(offsetof(EnterJITStackEntry, fp)); }

  void* result;  // Value* vp

  // the C ABI's callee-saved registers, in the order pushed (D2 first, so highest)
  void* a5;
  void* a4;
  void* a3;
  void* a2;
  void* d7;
  void* d6;
  void* d5;
  void* d4;
  void* d3;
  void* d2;

  void* fp;  // A6

  // Pushed by JSR.
  void* pc;
};

// EnterJitCode's arguments: (code, argc, argv, osrFrame, calleeToken, envChain, numStackValues, vp),
// from FP + 16 (after the saved frame pointer and the return address) in 8-byte slots.
static Address EnterArg(unsigned i, bool is32 = false) {
  return Address(FramePointer, int32_t(16 + 8 * i + (is32 ? 4 : 0)));
}

static const LiveRegisterSet AllRegs =
    LiveRegisterSet(GeneralRegisterSet(Registers::AllMask),
                    FloatRegisterSet(FloatRegisters::AllMask));

void JitRuntime::generateEnterJIT(JSContext* cx, MacroAssembler& masm) {
  AutoCreatedBy acb(masm, "JitRuntime::generateEnterJIT");

  enterJITOffset_ = startTrampolineCode(masm);

  const Register reg_code = a0;
  const Register reg_argc = d1;
  const Register reg_argv = a1;
  const Register reg_token = a2;

  // The pushes must match EnterJITStackEntry.
  masm.push(FramePointer);
  masm.movePtr(StackPointer, FramePointer);

  masm.push(d2);
  masm.push(d3);
  masm.push(d4);
  masm.push(d5);
  masm.push(d6);
  masm.push(d7);
  masm.push(a2);
  masm.push(a3);
  masm.push(a4);
  masm.push(a5);

  // The address of the return value.
  masm.push(EnterArg(7));

  // EnterJITStackEntry starts here. The arguments into registers.
  masm.loadPtr(EnterArg(0), reg_code);
  masm.load32(EnterArg(1, true), reg_argc);
  masm.loadPtr(EnterArg(2), reg_argv);
  masm.loadPtr(EnterArg(3), OsrFrameReg);
  masm.loadPtr(EnterArg(4), reg_token);

  generateEnterJitShared(masm, reg_argc, reg_argv, reg_token, d2, d3, d4);

  // The descriptor: vp holds the number of actual arguments as an Int32Value.
  masm.loadPtr(EnterArg(7), a4);
  masm.unboxInt32(Address(a4, 0), reg_argc);
  masm.pushFrameDescriptorForJitCall(FrameType::CppToJSJit, reg_argc, reg_argc);

  CodeLabel returnLabel;
  Label oomReturnLabel;
  {
    // Interpreter -> Baseline OSR.
    AllocatableGeneralRegisterSet regs(GeneralRegisterSet::All());
    MOZ_ASSERT(!regs.has(FramePointer));
    regs.take(OsrFrameReg);
    regs.take(reg_code);

    Register scratch = regs.takeAny();

    Label notOsr;
    masm.branchTestPtr(Assembler::Zero, OsrFrameReg, OsrFrameReg, &notOsr);

    Register numStackValues = regs.takeAny();
    masm.loadPtr(EnterArg(6), numStackValues);

    // The return address.
    masm.mov(&returnLabel, scratch);
    masm.push(scratch);

    // Frame prologue.
    masm.push(FramePointer);
    masm.movePtr(StackPointer, FramePointer);

    // The frame.
    masm.subFromStackPtr(Imm32(BaselineFrame::Size()));

    Register framePtrScratch = regs.takeAny();
    masm.touchFrameValues(numStackValues, scratch, framePtrScratch);
    masm.moveStackPtrTo(framePtrScratch);

    // Locals and stack values.
    Register valuesSize = regs.takeAny();
    masm.movePtr(numStackValues, valuesSize);
    masm.lshiftPtr(Imm32(3), valuesSize);
    masm.subFromStackPtr(valuesSize);

    // An exit frame.
    masm.push(FrameDescriptor(FrameType::BaselineJS));
    masm.push(Imm32(0));  // Fake return address.
    masm.push(FramePointer);
    // No GC things to mark: a bare token.
    masm.loadJSContext(scratch);
    masm.enterFakeExitFrame(scratch, scratch, ExitFrameType::Bare);

    regs.add(valuesSize);

    masm.push(reg_code);

    using Fn = void (*)(BaselineFrame* frame, InterpreterFrame* interpFrame,
                        uint32_t numStackValues);
    masm.setupUnalignedABICall(scratch);
    masm.passABIArg(framePtrScratch);  // BaselineFrame
    masm.passABIArg(OsrFrameReg);      // InterpreterFrame
    masm.passABIArg(numStackValues);
    masm.callWithABI<Fn, jit::InitBaselineFrameForOsr>(
        ABIType::General, CheckUnsafeCallWithABI::DontCheckHasExitFrame);

    masm.pop(reg_code);

    MOZ_ASSERT(reg_code != ReturnReg);

    masm.addPtr(Imm32(ExitFrameLayout::SizeWithFooter()), StackPointer);

    // The profiler's lastProfilerFrame, if it is on.
    {
      Label skipProfilingInstrumentation;
      AbsoluteAddress addressOfEnabled(cx->runtime()->geckoProfiler().addressOfEnabled());
      masm.branch32(Assembler::Equal, addressOfEnabled, Imm32(0), &skipProfilingInstrumentation);
      masm.profilerEnterFrame(FramePointer, scratch);
      masm.bind(&skipProfilingInstrumentation);
    }

    masm.jump(reg_code);

    masm.bind(&notOsr);
    masm.loadPtr(EnterArg(5), R1.scratchReg());  // the environment chain
  }

  // The call pushes the return address and the callee the frame pointer: aligned then.
  masm.assertStackAlignment(JitStackAlignment, 2 * sizeof(uintptr_t));

  masm.callJitNoProfiler(reg_code);

  {
    // Interpreter -> Baseline OSR returns here.
    masm.bind(&returnLabel);
    masm.addCodeLabel(returnLabel);
    masm.bind(&oomReturnLabel);
  }

  // Back to the EnterJITStackEntry.
  masm.computeEffectiveAddress(Address(FramePointer, EnterJITStackEntry::offsetFromFP()),
                               StackPointer);

  // The return value where it belongs.
  masm.pop(a4);  // vp
  masm.storeValue(JSReturnOperand, Address(a4, 0));

  masm.pop(a5);
  masm.pop(a4);
  masm.pop(a3);
  masm.pop(a2);
  masm.pop(d7);
  masm.pop(d6);
  masm.pop(d5);
  masm.pop(d4);
  masm.pop(d3);
  masm.pop(d2);

  masm.pop(FramePointer);
  masm.ret();
}

// static
mozilla::Maybe<::JS::ProfilingFrameIterator::RegisterState> JitRuntime::getCppEntryRegisters(
    JitFrameLayout* frameStackAddress) {
  if (frameStackAddress->prevType() != FrameType::CppToJSJit) {
    return mozilla::Nothing{};
  }

  uint8_t* fp = frameStackAddress->callerFramePtr();
  auto* enterJITStackEntry =
      reinterpret_cast<EnterJITStackEntry*>(fp + EnterJITStackEntry::offsetFromFP());

  ::JS::ProfilingFrameIterator::RegisterState registerState;
  registerState.fp = enterJITStackEntry->fp;
  registerState.pc = enterJITStackEntry->pc;
  // the stack pointer before the call to the trampoline
  registerState.sp = &enterJITStackEntry->pc + 1;
  registerState.lr = nullptr;
  return mozilla::Some(registerState);
}

// All registers, as RegisterDump has them: the GPRs by code (D0 lowest), then FP0-FP7 as doubles.
static void DumpAllRegs(MacroAssembler& masm) {
  for (GeneralRegisterBackwardIterator iter(AllRegs.gprs()); iter.more(); ++iter) {
    masm.Push(*iter);
  }

  masm.reserveStack(sizeof(RegisterDump::FPUArray));
  for (FloatRegisterBackwardIterator iter(AllRegs.fpus()); iter.more(); ++iter) {
    FloatRegister reg = *iter;
    if (!reg.isDouble()) {
      continue;
    }
    Address spillAddress(StackPointer, reg.getRegisterDumpOffsetInBytes());
    masm.storeDouble(reg, spillAddress);
  }
}

// The BaselineBailoutInfo for generateBailoutTail goes in this register.
static constexpr Register BailoutInfoReg = a2;

void JitRuntime::generateInvalidator(MacroAssembler& masm, Label* bailoutTail) {
  AutoCreatedBy acb(masm, "JitRuntime::generateInvalidator");

  invalidatorOffset_ = startTrampolineCode(masm);

  DumpAllRegs(masm);

  masm.moveStackPtrTo(a0);  // InvalidationBailout's first argument

  // Room for the bailoutInfo outparam.
  masm.reserveStack(sizeof(void*));
  masm.moveStackPtrTo(a1);

  using Fn = bool (*)(InvalidationBailoutStack* sp, BaselineBailoutInfo** info);
  masm.setupUnalignedABICall(d1);
  masm.passABIArg(a0);
  masm.passABIArg(a1);
  masm.callWithABI<Fn, InvalidationBailout>(ABIType::General,
                                            CheckUnsafeCallWithABI::DontCheckOther);

  masm.pop(BailoutInfoReg);

  // The machine state and the dead frame go.
  masm.moveToStackPtr(FramePointer);

  masm.jump(bailoutTail);
}

static void GenerateBailoutThunk(MacroAssembler& masm, Label* bailoutTail) {
  DumpAllRegs(masm);
  masm.moveStackPtrTo(a0);

  masm.reserveStack(sizeof(void*));
  masm.moveStackPtrTo(a1);

  using Fn = bool (*)(BailoutStack* sp, BaselineBailoutInfo** info);
  masm.setupUnalignedABICall(d1);
  masm.passABIArg(a0);
  masm.passABIArg(a1);
  masm.callWithABI<Fn, Bailout>(ABIType::General, CheckUnsafeCallWithABI::DontCheckOther);

  masm.pop(BailoutInfoReg);

  // The bailout frame and the topmost Ion frame's stack go.
  masm.moveToStackPtr(FramePointer);

  masm.jump(bailoutTail);
}

void JitRuntime::generateBailoutHandler(MacroAssembler& masm, Label* bailoutTail) {
  AutoCreatedBy acb(masm, "JitRuntime::generateBailoutHandler");

  bailoutHandlerOffset_ = startTrampolineCode(masm);

  GenerateBailoutThunk(masm, bailoutTail);
}

bool JitRuntime::generateVMWrapper(JSContext* cx, MacroAssembler& masm, VMFunctionId id,
                                   const VMFunctionData& f, DynFn nativeFun,
                                   uint32_t* wrapperOffset) {
  AutoCreatedBy acb(masm, "JitRuntime::generateVMWrapper");

  *wrapperOffset = startTrampolineCode(masm);

  AllocatableGeneralRegisterSet regs(Register::Codes::WrapperMask);

  static_assert((Register::Codes::VolatileMask & ~Register::Codes::WrapperMask) == 0,
                "Wrapper register set must be a superset of Volatile register set");

  // The context is the first argument.
  Register cxreg = a0;
  regs.take(cxreg);

  // Stack:
  //    ... frame ...
  //  +16 [args]
  //  +8  descriptor
  //  +0  returnAddress
  //
  // The frame pointer finishes the exit frame.
  masm.Push(FramePointer);
  masm.moveStackPtrTo(FramePointer);
  masm.loadJSContext(cxreg);
  masm.enterExitFrame(cxreg, regs.getAny(), id);

  masm.reserveVMFunctionOutParamSpace(f);

  masm.setupUnalignedABICallDontSaveRestoreSP();
  masm.passABIArg(cxreg);

  size_t argDisp = ExitFrameLayout::Size();

  for (uint32_t explicitArg = 0; explicitArg < f.explicitArgs; explicitArg++) {
    switch (f.argProperties(explicitArg)) {
      case VMFunctionData::WordByValue:
        if (f.argIsSmallAggregate(explicitArg)) {
          // A struct of 32 bits (GCThingIndex): C reads it at the slot's start, an int32 at +4.
          // The JIT pushed it as a word, the value in the low half: copy it up as well.
          ScratchRegisterScope scratch(masm);
          masm.load32(Address(FramePointer, argDisp + 4), scratch);
          masm.store32(scratch, Address(FramePointer, argDisp));
        }
        if (f.argPassedInFloatReg(explicitArg)) {
          masm.passABIArg(MoveOperand(FramePointer, argDisp), ABIType::Float64);
        } else {
          masm.passABIArg(MoveOperand(FramePointer, argDisp), ABIType::General);
        }
        argDisp += sizeof(void*);
        break;
      case VMFunctionData::WordByRef:
        masm.passABIArg(MoveOperand(FramePointer, argDisp, MoveOperand::Kind::EffectiveAddress),
                        ABIType::General);
        argDisp += sizeof(void*);
        break;
      case VMFunctionData::DoubleByValue:
      case VMFunctionData::DoubleByRef:
        MOZ_CRASH("NYI: m68k64 callVM should not be used with 128bits values.");
    }
  }

  const int32_t outParamOffset = -int32_t(ExitFooterFrame::Size()) - f.sizeOfOutParamStackSlot();
  if (f.outParam != Type_Void) {
    masm.passABIArg(
        MoveOperand(FramePointer, outParamOffset, MoveOperand::Kind::EffectiveAddress),
        ABIType::General);
  }

  masm.callWithABI(nativeFun, ABIType::General, CheckUnsafeCallWithABI::DontCheckHasExitFrame);

  switch (f.failType()) {
    case Type_Cell:
      masm.branchTestPtr(Assembler::Zero, ReturnReg, ReturnReg, masm.failureLabel());
      break;
    case Type_Bool:
      // a C++ bool: the low byte of D0
      masm.emit(m68k64enc::unary(m68k64enc::UnOp::Tst, m68k64enc::Size::B,
                                 m68k64enc::Ea::reg(Assembler::R(ReturnReg))));
      masm.j(Assembler::Zero, masm.failureLabel());
      break;
    case Type_Void:
      break;
    default:
      MOZ_CRASH("unknown failure kind");
  }

  masm.loadVMFunctionOutParam(f, Address(FramePointer, outParamOffset));

  if (f.returnsData() && JitOptions.spectreJitToCxxCalls) {
    masm.speculationBarrier();
  }

  masm.moveToStackPtr(FramePointer);
  masm.pop(FramePointer);

  // Return; the frame pointer is popped already.
  masm.retn(Imm32(sizeof(ExitFrameLayout) - sizeof(void*) +
                  f.explicitStackSlots() * sizeof(void*) + f.extraValuesToPop * sizeof(Value)));

  return true;
}

uint32_t JitRuntime::generatePreBarrier(JSContext* cx, MacroAssembler& masm, MIRType type) {
  AutoCreatedBy acb(masm, "JitRuntime::generatePreBarrier");

  uint32_t offset = startTrampolineCode(masm);

  static_assert(PreBarrierReg == a1);
  Register temp1 = a0;
  Register temp2 = d0;
  Register temp3 = d1;
  masm.push(temp1);
  masm.push(temp2);
  masm.push(temp3);

  Label noBarrier;
  masm.emitPreBarrierFastPath(type, temp1, temp2, temp3, &noBarrier);

  // Into C++ to mark the GC thing.
  masm.pop(temp3);
  masm.pop(temp2);
  masm.pop(temp1);

  LiveRegisterSet regs = LiveRegisterSet(GeneralRegisterSet(Registers::VolatileMask),
                                         FloatRegisterSet(FloatRegisters::VolatileMask));
  masm.PushRegsInMask(regs);

  masm.movePtr(ImmPtr(cx->runtime()), d1);

  masm.setupUnalignedABICall(a0);
  masm.passABIArg(d1);
  masm.passABIArg(PreBarrierReg);
  masm.callWithABI(JitPreWriteBarrier(type));

  masm.PopRegsInMask(regs);
  masm.ret();

  masm.bind(&noBarrier);
  masm.pop(temp3);
  masm.pop(temp2);
  masm.pop(temp1);
  masm.ret();

  return offset;
}

void JitRuntime::generateBailoutTailStub(MacroAssembler& masm, Label* bailoutTail) {
  AutoCreatedBy acb(masm, "JitRuntime::generateBailoutTailStub");

  masm.bind(bailoutTail);
  masm.generateBailoutTail(d3, BailoutInfoReg);
}
