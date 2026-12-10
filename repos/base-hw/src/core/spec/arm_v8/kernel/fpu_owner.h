/*
 * \brief  SIMD & FP state in the registers of a CPU
 * \author Ivan Loskutov
 * \date   2026-12-07
 *
 * The kernel leaves the SIMD & FP registers alone on its entry and exit. It
 * saves a thread's state on a switch to another context and loads it before
 * the thread runs again, unless the CPU still holds it: so a thread that
 * waits while its CPU idles keeps its registers.
 *
 * The owner of a CPU is the state its registers hold, the thread's own if
 * it runs, else an equal copy. It is valid only if the state names the CPU
 * too: a state that moved on to another CPU leaves stale owners behind.
 * Within the kernel FP access traps: the first use by library code saves the
 * owner's state and drops the owner (exception_vector.s).
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__SPEC__ARM_V8__KERNEL__FPU_OWNER_H_
#define _CORE__SPEC__ARM_V8__KERNEL__FPU_OWNER_H_

/* core includes */
#include <kernel/cpu.h>

namespace Kernel { struct Fpu_owner; }


/* layout known to exception_vector.s, found there by TPIDR_EL1 */
struct Kernel::Fpu_owner
{
	using Fpu = Board::Cpu::Context::Fpu;

	Fpu      *fpu { nullptr };
	unsigned  id  { 0 };

	static Fpu_owner &of(Cpu &cpu);

	/**
	 * Owner of the executing CPU, the only one whose registers a save can
	 * reach: a context migrated within this kernel entry names its new CPU
	 * already, while its state is still in the registers of this one
	 */
	static Fpu_owner &executing()
	{
		Fpu_owner *owner;
		asm volatile ("mrs %0, tpidr_el1" : "=r" (owner));
		return *owner;
	}

	/**
	 * Point TPIDR_EL1 of the executing CPU 'cpu' to its owner
	 */
	static void init(Cpu &cpu);

	bool holds(Fpu const &f) const {
		return __atomic_load_n(&fpu, __ATOMIC_RELAXED) == &f && f.cpu == id; }

	/**
	 * The registers no longer hold any thread's state
	 */
	void drop() { __atomic_store_n(&fpu, nullptr, __ATOMIC_RELAXED); }

	/**
	 * Save the registers to 'f' if they hold it
	 */
	void save(Fpu &f);

	/**
	 * Load 'f' into the registers unless they hold it
	 */
	void load(Fpu &f);

	/**
	 * Save the registers to the state they hold and drop it, before the
	 * CPU loses its registers (kernel lock held)
	 */
	void save_and_drop();

	/**
	 * Forget 'f' on all CPUs, before its memory goes
	 */
	static void forget(Fpu &f);
};

#endif /* _CORE__SPEC__ARM_V8__KERNEL__FPU_OWNER_H_ */
