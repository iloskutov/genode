/*
 * \brief  Id of a thread in the records of context switches
 * \author Ivan Loskutov
 * \date   2026-12-05
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__SCHED_TRACE_ID_H_
#define _CORE__SCHED_TRACE_ID_H_

#include <util/noncopyable.h>
#include <base/stdint.h>

namespace Core { struct Sched_trace_id; }


/*
 * Allocates an id and writes the key of the thread ('Cpu_control::Sched_trace::key')
 * for it, ID_UNKNOWN if all ids are in use
 */
struct Core::Sched_trace_id : Genode::Noncopyable
{
	Genode::uint16_t const value;

	Sched_trace_id(char const *label, char const *name);
	~Sched_trace_id();
};

#endif /* _CORE__SCHED_TRACE_ID_H_ */
