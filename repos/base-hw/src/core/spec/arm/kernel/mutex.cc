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
#include <kernel/crumbs.h>
#include <kernel/mutex.h>
#include <kernel/sched_trace.h>

using Genode::uint64_t;


namespace Kernel {

	struct Crumb
	{
		uint64_t volatile         time;
		uint64_t volatile         arg;
		char const * volatile     label;
		Genode::uint16_t volatile sched_trace_id;
		Step volatile             step;
	};

	static Crumb _crumbs[Board::NR_OF_CPUS];

	static Crumb *_crumb()
	{
		unsigned const cpu = Cpu::executing_id().value;
		return cpu < Board::NR_OF_CPUS ? &_crumbs[cpu] : nullptr;
	}

	static char const *_step_name(Step step)
	{
		switch (step) {
		case Step::NONE:      return "none";
		case Step::LOCKED:    return "locked";
		case Step::IRQ:       return "irq";
		case Step::SYSCALL:   return "syscall";
		case Step::EXCEPTION: return "exception";
		case Step::VM_EXIT:   return "vm exit";
		case Step::SCHEDULE:  return "schedule";
		case Step::UNLOCKED:  return "unlocked";
		case Step::WAITING:   return "waiting since";
		}
		return "?";
	}
}


void Kernel::crumb(Step step, uint64_t arg, char const *label,
                   Genode::uint16_t sched_trace_id)
{
	if (Crumb *c = _crumb()) {
		c->label          = label;
		c->sched_trace_id = sched_trace_id;
		c->arg            = arg;
		c->time           = cpu_stats_counter();
		c->step           = step;
	}
}


void Kernel::crumb(Step step, uint64_t arg)
{
	if (Crumb *c = _crumb()) {
		c->arg  = arg;
		c->time = cpu_stats_counter();
		c->step = step;
	}
}


/*
 * Report of a CPU that waits for the lock too long, with the last step of
 * each CPU: one waiting CPU reports, and polls the serial reset of the
 * board if it has one, as no CPU handles interrupts while the lock is held
 */
void Kernel::Mutex::_waited_too_long(int const cpu, uint64_t const start,
                                     uint64_t &report)
{
	if (_reporter != cpu
	 && !Genode::cmpxchg((volatile int*)&_reporter, INVALID_CPU_ID, cpu))
		return;

#ifdef BOARD_POLL_SERIAL_RESET
	Board::poll_serial_reset();
#endif

	uint64_t const now = cpu_stats_counter();
	if (now < report)
		return;

	uint64_t const hz = cpu_stats_counter_hz();
	report = now + 5*hz;

	auto ms = [&] (uint64_t ticks) { return ticks*1000/hz; };

	Genode::raw("Kernel lock: CPU ", cpu, " waits ", ms(now - start),
	            " ms, held by CPU ", _current_cpu, ", ticket ", _serving,
	            " of ", _next_ticket);

	for (unsigned i = 0; i < Board::NR_OF_CPUS; i++) {
		Crumb const &c = _crumbs[i];
		char const *label = c.label;
		uint64_t const time = c.time;   /* may be later than 'now' */
		Genode::raw("  CPU ", i, ": ", _step_name(c.step), " ", Genode::Hex(c.arg),
		            " ", label ? label : "-", " (id ", c.sched_trace_id, "), ",
		            time && time < now ? ms(now - time) : 0, " ms ago");
	}
}


void Kernel::Mutex::_end_of_waiting(int const cpu, uint64_t const start)
{
	if (_reporter != cpu)
		return;

	Genode::raw("Kernel lock: CPU ", cpu, " got it after ",
	            (cpu_stats_counter() - start)*1000/cpu_stats_counter_hz(), " ms");
	_reporter = INVALID_CPU_ID;
}


#ifdef __aarch64__

/*
 * Wait until 'ticket' is served: WFE until the store of '_serving' by the
 * unlock (it clears the exclusive monitor that LDAXR set, an event) or the
 * counter's event stream. After 1 s, report.
 */
void Kernel::Mutex::_wait_for_ticket(int const cpu, unsigned const ticket,
                                     uint64_t const start)
{
	uint64_t const hz        = cpu_stats_counter_hz();
	uint64_t const limit     = start + hz;
	uint64_t       report    = limit;
	bool           long_wait = false;

	asm volatile ("sevl" ::: "memory");
	for (;;) {
		unsigned serving;
		asm volatile ("wfe                \n"
		              "ldaxr %w0, [%1]    \n"
		              : "=&r" (serving) : "r" (&_serving) : "memory");
		if (serving == ticket)
			break;

		if (!hz)
			continue;
		if (!long_wait && cpu_stats_counter() >= limit) {
			long_wait = true;
			crumb(Step::WAITING, 0);
		}
		if (long_wait)
			_waited_too_long(cpu, start, report);
	}
	if (long_wait)
		_end_of_waiting(cpu, start);
}


bool Kernel::Mutex::_lock()
{
	int current_id = (int)Cpu::executing_id().value;

	if (_current_cpu == current_id)
		return false;

	Genode::Cpu_control::Sched_trace::Counters &counters =
		kernel_counters(unsigned(current_id));

	unsigned const ticket = __atomic_fetch_add(&_next_ticket, 1u, __ATOMIC_RELAXED);

	if (__atomic_load_n(&_serving, __ATOMIC_ACQUIRE) == ticket) {
		counters.lock_acquired++;
		_current_cpu = current_id;
		crumb(Step::LOCKED, 0);
		return true;
	}

	uint64_t const start = cpu_stats_counter();
	_wait_for_ticket(current_id, ticket, start);

	_current_cpu = current_id;
	crumb(Step::LOCKED, 0);

	counters.lock_acquired++;
	counters.lock_contended++;
	counters.lock_wait_ticks += cpu_stats_counter() - start;
	return true;
}


void Kernel::Mutex::_unlock()
{
	crumb(Step::UNLOCKED, 0);
	_current_cpu = INVALID_CPU_ID;

	/* the next ticket, a store-release that wakes the waiters from WFE */
	__atomic_store_n(&_serving, _serving + 1, __ATOMIC_RELEASE);
}

#else /* 32-bit arm: test-and-set */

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
		crumb(Step::LOCKED, 0);
		return true;
	}

	uint64_t const start = cpu_stats_counter();

	Cpu::wait_for_xchg((volatile int*)&_locked, LOCKED, UNLOCKED);

	_current_cpu = current_id;
	crumb(Step::LOCKED, 0);

	counters.lock_acquired++;
	counters.lock_contended++;
	counters.lock_wait_ticks += cpu_stats_counter() - start;
	return true;
}


void Kernel::Mutex::_unlock()
{
	crumb(Step::UNLOCKED, 0);
	_current_cpu = INVALID_CPU_ID;

	Genode::memory_barrier();
	_locked = UNLOCKED;
	Cpu::wakeup_waiting_cpus();
}

#endif /* __aarch64__ */
