/*
 * \brief  Id of a thread in the records of context switches
 * \author Ivan Loskutov
 * \date   2026-12-05
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/* base-internal includes */
#include <base/internal/spin_lock.h>

/* base-hw core includes */
#include <sched_trace_id.h>
#include <kernel/sched_trace.h>

using namespace Core;
using namespace Genode;

/*
 * Zero-initialized only: the first core threads exist before any static
 * constructor ran
 */
static uint64_t     _used[Kernel::SCHED_TRACE_IDS / 64];
static int volatile _lock = SPINLOCK_UNLOCKED;


static uint16_t _alloc(uint64_t const key)
{
	uint16_t id = Cpu_control::Sched_trace::ID_UNKNOWN;

	spinlock_lock(&_lock);

	/* id 0 is the idle thread's */
	for (unsigned i = 1; i < Kernel::SCHED_TRACE_IDS; i++) {
		uint64_t const bit = 1ULL << (i % 64);
		if (_used[i / 64] & bit)
			continue;
		_used[i / 64] |= bit;
		id = uint16_t(i);
		Kernel::sched_trace_key(id) = key;
		break;
	}

	spinlock_unlock(&_lock);
	return id;
}


Sched_trace_id::Sched_trace_id(char const *label, char const *name)
:
	value(_alloc(Cpu_control::Sched_trace::key(label, name)))
{ }


Sched_trace_id::~Sched_trace_id()
{
	if (value == Cpu_control::Sched_trace::ID_UNKNOWN)
		return;

	spinlock_lock(&_lock);
	Kernel::sched_trace_key(value) = 0;
	_used[value / 64] &= ~(1ULL << (value % 64));
	spinlock_unlock(&_lock);
}
