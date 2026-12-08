/*
 * \brief  Last step of the kernel per CPU, for the report of a held lock
 * \author Ivan Loskutov
 * \date   2026-12-08
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__KERNEL__CRUMBS_H_
#define _CORE__KERNEL__CRUMBS_H_

#include <base/stdint.h>

namespace Kernel {

	enum class Step : unsigned {
		NONE, LOCKED, IRQ, SYSCALL, EXCEPTION, VM_EXIT, SCHEDULE, UNLOCKED,
		WAITING };

	/**
	 * Step of the executing CPU, with the context it works for
	 *
	 * Written by the CPU itself, read by a CPU that waits for the kernel
	 * lock too long (see 'Mutex').
	 */
	void crumb(Step, Genode::uint64_t arg, char const *label,
	           Genode::uint16_t sched_trace_id);

	/**
	 * Step of the executing CPU for the context of its last step
	 */
	void crumb(Step, Genode::uint64_t arg);
}

#endif /* _CORE__KERNEL__CRUMBS_H_ */
