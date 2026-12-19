/*
 * \brief  Per-thread cache of the slab entries of malloc
 * \date   2026-12-18
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _LIBC__INTERNAL__MALLOC_CACHE_H_
#define _LIBC__INTERNAL__MALLOC_CACHE_H_

namespace Libc {

	struct Malloc_cache;

	/**
	 * Return the cached entries to the slabs and disable the cache
	 *
	 * Called by a pthread that exits.
	 */
	void flush_malloc_cache(Malloc_cache &);
}


/*
 * Threads that allocate at the same time contend for the mutex of malloc,
 * and each contention blocks and wakes a thread. A pthread therefore keeps
 * free slab entries of each size in lists of its own and takes the mutex
 * only to move a batch of them from or to the slabs.
 */
struct Libc::Malloc_cache
{
	enum { NUM_SLABS = 7 }; /* the slabs of 'Malloc' (32 to 2048 bytes) */

	struct Entry { Entry *next; };

	Entry   *head [NUM_SLABS] { };
	unsigned count[NUM_SLABS] { };

	unsigned generation = 0;     /* of the malloc the entries belong to */
	bool     enabled    = false; /* set for threads of 'pthread_create' */
};

#endif /* _LIBC__INTERNAL__MALLOC_CACHE_H_ */
