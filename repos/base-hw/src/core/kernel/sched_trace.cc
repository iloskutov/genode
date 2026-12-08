/*
 * \brief  Context switches for user level ('Cpu_control::Sched_trace', ROM "sched_trace")
 * \author Ivan Loskutov
 * \date   2026-12-05
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/* base-hw core includes */
#include <board.h>
#include <kernel/cpu_stats.h>
#include <kernel/sched_trace.h>

using namespace Genode;
using namespace Genode::Cpu_control;

namespace {

	enum : size_t {
		PAGE         = 4096,
		KEYS_OFFSET  = sizeof(Sched_trace::Header),
		RINGS_OFFSET = KEYS_OFFSET + 8*Kernel::SCHED_TRACE_IDS,
		RING_SIZE    = sizeof(Sched_trace::Ring) + sizeof(Sched_trace::Record)*Kernel::SCHED_TRACE_RECORDS,
		COUNTERS_OFFSET = RINGS_OFFSET + RING_SIZE*Board::NR_OF_CPUS,
		SIZE         = (COUNTERS_OFFSET + sizeof(Sched_trace::Counters)*Board::NR_OF_CPUS
		                + PAGE - 1) & ~(PAGE - 1),
	};

	alignas(PAGE) char _pages[SIZE];

	Sched_trace::Header &_header() { return *(Sched_trace::Header *)_pages; }

	Sched_trace::Ring &_ring(unsigned cpu) {
		return *(Sched_trace::Ring *)(_pages + RINGS_OFFSET + RING_SIZE*cpu); }

	bool _initialized()
	{
		Sched_trace::Header &h = _header();
		if (h.magic == Sched_trace::MAGIC)
			return true;

		/* the first switch of any CPU, all CPUs are under the kernel lock */
		uint32_t const hz = Kernel::cpu_stats_counter_hz();
		if (!hz)
			return false;

		h.version      = Sched_trace::VERSION;
		h.counter_hz   = hz;
		h.cpus         = Board::NR_OF_CPUS;
		h.records      = Kernel::SCHED_TRACE_RECORDS;
		h.max_ids      = Kernel::SCHED_TRACE_IDS;
		h.keys_offset  = KEYS_OFFSET;
		h.rings_offset = RINGS_OFFSET;
		h.ring_size    = RING_SIZE;
		h.counters_offset = COUNTERS_OFFSET;
		__atomic_thread_fence(__ATOMIC_RELEASE);
		h.magic        = Sched_trace::MAGIC;
		return true;
	}
}


void  *Kernel::sched_trace_base() { return _pages; }
size_t Kernel::sched_trace_size() { return SIZE; }


uint64_t volatile &Kernel::sched_trace_key(uint16_t id)
{
	return ((uint64_t volatile *)(_pages + KEYS_OFFSET))[id % SCHED_TRACE_IDS];
}


Sched_trace::Counters &Kernel::kernel_counters(unsigned const cpu)
{
	/* a CPU beyond the board's (none) would share the last one's */
	unsigned const i = cpu < Board::NR_OF_CPUS ? cpu : Board::NR_OF_CPUS - 1;
	return ((Sched_trace::Counters *)(_pages + COUNTERS_OFFSET))[i];
}


void Kernel::sched_trace_switch(unsigned const cpu, uint16_t const out,
                                uint16_t const in, Sched_trace::Out_state const state,
                                uint16_t const out_time_calls)
{
	if (cpu >= Board::NR_OF_CPUS || !_initialized())
		return;

	Sched_trace::Ring &ring = _ring(cpu);
	uint64_t const head = ring.head;

	Sched_trace::Record &r = ring.records[head % SCHED_TRACE_RECORDS];
	r.time      = cpu_stats_counter();
	r.out_id    = out;
	r.in_id     = in;
	r.out_state = state;
	r.out_time_calls = out_time_calls;

	/* a reader sees the record complete once it sees the new head */
	__atomic_thread_fence(__ATOMIC_RELEASE);
	ring.head = head + 1;
}
