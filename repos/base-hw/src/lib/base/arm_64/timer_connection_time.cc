/*
 * \brief  Connection to timer service and timeout scheduler
 * \author Martin Stein
 * \author Ivan Loskutov
 * \date   2016-11-04
 *
 * As base/src/lib/timeout/hw/timer_connection_time.cc, with the local
 * timestamps read from the physical counter at user level instead of the
 * syscall 'Kernel::time()': interpolating the clock enters no kernel. Core
 * lets user level read the counter (CNTKCTL_EL1.EL0PCTEN). The timestamps
 * count 10 ns, as the kernel's 100 per microsecond did: 'Local_clock'
 * expects at least 100 MHz, the counter may run slower.
 */

/*
 * Copyright (C) 2016-2017 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/* Genode includes */
#include <timer_session/connection.h>

using namespace Genode;
using namespace Genode::Trace;


static Tsc counter_tsc()
{
	uint64_t count, hz;
	asm volatile ("isb; mrs %0, cntpct_el0" : "=r" (count) :: "memory");
	asm volatile ("mrs %0, cntfrq_el0" : "=r" (hz));

	enum : uint64_t { TSC_HZ = 100'000'000 };

	/* in two steps, as the product would overflow after hours */
	return Tsc { (count / hz)*TSC_HZ + (count % hz)*TSC_HZ / hz };
}


void Timer::Connection::_set_alarm(Duration deadline)
{
	Mutex::Guard guard (_local_clock_mutex);

	Tsc const start_ts = counter_tsc();
	_last_clock_value  = Remote_clock { trigger_at(deadline.trunc_to_plain_us().value) };
	Tsc const end_ts   = counter_tsc();

	_local_clock.add_data_point(_last_clock_value, start_ts, end_ts);
}


Duration Timer::Connection::curr_time()
{
	_switch_to_timeout_framework_mode();

	Mutex::Guard guard (_local_clock_mutex);

	_last_clock_value = _local_clock.predicted(
		[&] () -> Remote_clock { return Remote_clock { elapsed_us() }; },
		[&] () -> Tsc          { return counter_tsc(); });

	return Duration { Microseconds { _last_clock_value.us }};
}
