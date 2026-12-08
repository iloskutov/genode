/*
 * \brief  Context switches for user level ('Cpu_control::Sched_trace', ROM "sched_trace")
 * \author Ivan Loskutov
 * \date   2026-12-05
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__KERNEL__SCHED_TRACE_H_
#define _CORE__KERNEL__SCHED_TRACE_H_

#include <cpu_control_session/sched_trace.h>

namespace Kernel {

	enum { SCHED_TRACE_RECORDS = 4096, SCHED_TRACE_IDS = 4096 };

	/**
	 * Pages of the header, the keys and the rings, part of the kernel's
	 * data; empty (no header) without a counter, see 'cpu_stats_counter'
	 */
	void *sched_trace_base();
	Genode::size_t sched_trace_size();

	/**
	 * Key of id 'id', written by core only
	 */
	Genode::uint64_t volatile &sched_trace_key(Genode::uint16_t id);

	/**
	 * Record that CPU 'cpu' switched from 'out' to 'in', after 'out' called
	 * 'Kernel::time()' 'out_time_calls' times
	 *
	 * Called by the CPU itself only, the only writer of its ring.
	 */
	void sched_trace_switch(unsigned cpu, Genode::uint16_t out, Genode::uint16_t in,
	                        Genode::Cpu_control::Sched_trace::Out_state state,
	                        Genode::uint16_t out_time_calls);

	/**
	 * Counters of CPU 'cpu', to be changed by that CPU only
	 */
	Genode::Cpu_control::Sched_trace::Counters &kernel_counters(unsigned cpu);
}

#endif /* _CORE__KERNEL__SCHED_TRACE_H_ */
