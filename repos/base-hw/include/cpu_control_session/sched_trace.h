/*
 * \brief  Context switches recorded by the kernel
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * The hw kernel records its context switches, and core provides them as
 * ROM module "sched_trace": a header, the keys of the threads, and a ring
 * of records per CPU. The counter is that of 'Cpu_stats'. Each CPU writes only its own ring, a reader copies the records
 * between its last position and the ring's 'head'.
 *
 * Since version 2, a record also counts the 'Kernel::time()' calls of the
 * thread it leaves, and each CPU has counters of its kernel since boot
 * ('Counters', at 'Header::counters_offset'), which a reader samples.
 *
 * A record names threads by small ids. The key of an id identifies the
 * thread as a trace subject does: 'key(session label, thread name)', the
 * same value as for the subject's 'session_label()' and 'thread_name()'.
 * Two threads of the same name in one component share a key.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _INCLUDE__CPU_CONTROL_SESSION__SCHED_TRACE_H_
#define _INCLUDE__CPU_CONTROL_SESSION__SCHED_TRACE_H_

#include <base/stdint.h>

namespace Genode::Cpu_control::Sched_trace {

	enum : uint32_t { MAGIC = 0x53434854 /* "SCHT" */, VERSION = 2 };

	/* ids of a record */
	enum : uint16_t {
		ID_IDLE    = 0,        /* the idle thread of the record's CPU */
		ID_UNKNOWN = 0xffff,   /* a context without id, e.g. a vCPU   */
	};

	/* state of the thread that a context switch leaves */
	enum Out_state : uint8_t { PREEMPTED = 0, BLOCKED = 1, DEAD = 2 };

	struct Record
	{
		uint64_t time;        /* ticks of the counter, see 'counter_hz' */
		uint16_t out_id;
		uint16_t in_id;
		uint8_t  out_state;
		uint8_t  _reserved;
		uint16_t out_time_calls;   /* since it came in, at most 0xffff */
	};

	static_assert(sizeof(Record) == 16);

	/*
	 * Counters of a CPU since boot, written by that CPU only
	 */
	struct Counters
	{
		/* kernel entries by cause */
		uint64_t syscalls;
		uint64_t irqs;
		uint64_t exceptions;        /* faults and others of threads */
		uint64_t vm_exits;

		uint64_t time_calls;        /* 'Kernel::time()' */

		/* RPC calls of this CPU's threads */
		uint64_t ipc_calls;
		uint64_t ipc_calls_remote;  /* to a thread of another CPU */
		uint64_t ipc_helping;       /* run on the caller's time */

		/* the kernel's lock */
		uint64_t lock_acquired;
		uint64_t lock_contended;    /* acquisitions that waited */
		uint64_t lock_wait_ticks;   /* of the counter, while waiting */

		/* cache maintenance syscalls */
		uint64_t cache_calls;
		uint64_t cache_bytes;

		uint64_t _reserved[3];
	};

	static_assert(sizeof(Counters) == 128);

	/*
	 * Layout: Header, uint64_t keys[max_ids], Ring of each CPU, Counters of
	 * each CPU (version 2), all at offsets of the header
	 */
	struct Header
	{
		uint32_t magic;
		uint32_t version;
		uint32_t counter_hz;
		uint32_t cpus;
		uint32_t records;      /* per ring, a power of two */
		uint32_t max_ids;
		uint64_t keys_offset;
		uint64_t rings_offset;
		uint64_t ring_size;    /* bytes of a ring, header included */
		uint64_t counters_offset;
		uint64_t _reserved;
	};

	static_assert(sizeof(Header) == 64);

	struct Ring
	{
		uint64_t volatile head;        /* records written since boot */
		uint64_t          _reserved[7];

		Record records[];              /* 'Header::records' */
	};

	/**
	 * Key of a thread: FNV-1a of the session label, a zero byte and the
	 * thread name, never 0 (0 marks a free id)
	 */
	static inline uint64_t key(char const *label, char const *name)
	{
		uint64_t h = 0xcbf29ce484222325ULL;
		auto add = [&] (char c) { h = (h ^ (unsigned char)c) * 0x100000001b3ULL; };
		for (char const *s = label; s && *s; s++) add(*s);
		add(0);
		for (char const *s = name; s && *s; s++) add(*s);
		return h ? h : 1;
	}
}

#endif /* _INCLUDE__CPU_CONTROL_SESSION__SCHED_TRACE_H_ */
