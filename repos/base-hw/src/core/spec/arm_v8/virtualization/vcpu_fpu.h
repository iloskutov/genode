/*
 * \brief  SIMD & FP registers of a vCPU
 * \author Ivan Loskutov
 * \date   2026-12-08
 *
 * The kernel switches a guest's registers like a thread's (see
 * 'Kernel::Fpu_owner'): not on the world switch, but when another context
 * takes the CPU. They are in the VMM's vCPU state while the VMM may see
 * them, from the pause of the vCPU to its next run.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__SPEC__ARM_V8__VIRTUALIZATION__VCPU_FPU_H_
#define _CORE__SPEC__ARM_V8__VIRTUALIZATION__VCPU_FPU_H_

/* core includes */
#include <spec/arm_v8/cpu.h>

namespace Board { struct Vcpu_fpu; }


struct Board::Vcpu_fpu
{
	Cpu::Context::Fpu regs { };

	/* the VMM's vCPU state holds the registers, not 'regs' */
	bool in_state { true };
};

#endif /* _CORE__SPEC__ARM_V8__VIRTUALIZATION__VCPU_FPU_H_ */
