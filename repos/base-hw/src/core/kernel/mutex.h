/*
 * \brief   Kernel mutex
 * \author  Stefan Kalkowski
 * \date    2024-11-22
 */

/*
 * Copyright (C) 2024 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__KERNEL__MUTEX_H_
#define _CORE__KERNEL__MUTEX_H_

#include <kernel/cpu.h>

namespace Kernel { class Mutex; }


class Kernel::Mutex
{
	private:

		enum State { UNLOCKED, LOCKED };

		State volatile _locked { UNLOCKED };

		/*
		 * Ticket lock of arm64 (spec/arm/kernel/mutex.cc): each CPU takes
		 * the next ticket, the lock goes to the tickets in order
		 */
		unsigned volatile _next_ticket { 0 };
		unsigned volatile _serving     { 0 };

		static constexpr int INVALID_CPU_ID = (int)Cpu::Id::max()+1;

		int volatile _current_cpu { INVALID_CPU_ID };

		/* the CPU that reports a too long wait for the lock */
		int volatile _reporter { INVALID_CPU_ID };

		void _waited_too_long(int cpu, Genode::uint64_t start, Genode::uint64_t &report);
		void _end_of_waiting(int cpu, Genode::uint64_t start);
		void _wait_for_ticket(int cpu, unsigned ticket, Genode::uint64_t start);

		bool _lock();
		void _unlock();

	public:

		/**
		 * Execute exclusively some critical section with lambda 'fn',
		 * if the critical section is called recursively by the same cpu
		 * lambda 'reentered' is called instead.
		 */
		void execute_exclusive(auto const &fn,
		                       auto const &reentered)
		{
			/*
			 * If the lock cannot get acquired, it is already taken by this cpu.
			 * That means implicitely that most probably some machine exception
			 * during kernel execution forced the cpu to re-enter this critical
			 * section.
			 */
			if (!_lock()) {
				reentered();

				/* block forever */
				while (!_lock()) ;
			}

			fn();
			_unlock();
		}
};

#endif /* _CORE__KERNEL__MUTEX_H_ */
