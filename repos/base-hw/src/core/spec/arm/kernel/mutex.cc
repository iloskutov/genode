/*
 * \brief  Kernel mutex
 * \author Stefan Kalkowski
 * \date   2018-11-20
 */

/*
 * Copyright (C) 2019-2024 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/* Genode includes */
#include <cpu/atomic.h>
#include <cpu/memory_barrier.h>

/* base-hw core includes */
#include <kernel/cpu.h>
#include <kernel/cpu_stats.h>
#include <kernel/mutex.h>
#include <kernel/sched_trace.h>


bool Kernel::Mutex::_lock()
{
	int current_id = (int)Cpu::executing_id().value;

	if (_current_cpu == current_id)
		return false;

	Genode::Cpu_control::Sched_trace::Counters &counters =
		kernel_counters(unsigned(current_id));

	if (Genode::cmpxchg((volatile int*)&_locked, UNLOCKED, LOCKED)) {
		counters.lock_acquired++;
		_current_cpu = current_id;
		return true;
	}

	Genode::uint64_t const start = cpu_stats_counter();
	Cpu::wait_for_xchg((volatile int*)&_locked, LOCKED, UNLOCKED);
	_current_cpu = current_id;

	counters.lock_acquired++;
	counters.lock_contended++;
	counters.lock_wait_ticks += cpu_stats_counter() - start;
	return true;
}


void Kernel::Mutex::_unlock()
{
	_current_cpu = INVALID_CPU_ID;

	Genode::memory_barrier();
	_locked = UNLOCKED;
	Cpu::wakeup_waiting_cpus();
}
