/*
 * \brief  Power-down of idle CPUs, hooks of the board
 * \author Ivan Loskutov
 * \date   2026-12-09
 *
 * A board that can power down an idle CPU defines these functions, the
 * kernel's defaults never power down. When the idle thread is scheduled,
 * the kernel asks 'cpu_power_down_wanted' (kernel lock held). If wanted,
 * it calls 'cpu_power_down' right before the idle thread would run, with
 * the lock released and interrupts masked. That call returns if the CPU
 * did not power down. If it did, the CPU comes back through the board's
 * start of a secondary CPU and core's entry, where the kernel calls
 * 'cpu_power_up' (lock held) and schedules anew.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__KERNEL__CPU_POWER_H_
#define _CORE__KERNEL__CPU_POWER_H_

#include <kernel/types.h>

namespace Kernel {

	class Cpu;

	/**
	 * Whether 'cpu' powers down for an idle time of 'idle_ticks'
	 *
	 * The idle time ends at the first timeout other than the scheduler's,
	 * it is 'Timer::NO_TIMEOUT' if there is none.
	 *
	 * Prepares the power-down if so, e.g., saves state that the CPU's
	 * registers hold for others.
	 */
	bool cpu_power_down_wanted(Cpu &cpu, time_t idle_ticks);

	/**
	 * Power the executing CPU down, returns if it did not
	 */
	void cpu_power_down(Cpu &cpu);

	/**
	 * Restore what the CPU lost by its power-down
	 */
	void cpu_power_up(Cpu &cpu);
}

#endif /* _CORE__KERNEL__CPU_POWER_H_ */
