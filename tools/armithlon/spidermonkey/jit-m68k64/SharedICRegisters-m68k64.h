/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef jit_m68k64_SharedICRegisters_m68k64_h
#define jit_m68k64_SharedICRegisters_m68k64_h

#include "jit/m68k64/Assembler-m68k64.h"
#include "jit/Registers.h"
#include "jit/RegisterSets.h"

namespace js {
namespace jit {

// R0 is JSReturnOperand and R2 ReturnReg, as on x64.
static constexpr ValueOperand R0(d1);
static constexpr ValueOperand R1(d2);
static constexpr ValueOperand R2(d0);

// The return address of an IC call (popped), and the stub.
static constexpr Register ICTailCallReg = a3;
static constexpr Register ICStubReg = a4;

// FloatReg0 must be equal to ReturnFloatReg.
static constexpr FloatRegister FloatReg0 = fp0;
static constexpr FloatRegister FloatReg1 = fp1;
static constexpr FloatRegister FloatReg2 = fp2;
static constexpr FloatRegister FloatReg3 = fp3;

}  // namespace jit
}  // namespace js

#endif /* jit_m68k64_SharedICRegisters_m68k64_h */
