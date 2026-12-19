/*
 * \brief  Simplistic malloc and free implementation
 * \author Norman Feske
 * \author Sebastian Sumpf
 * \date   2006-07-21
 */

/*
 * Copyright (C) 2006-2017 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/* Genode includes */
#include <base/env.h>
#include <base/log.h>
#include <base/slab.h>
#include <util/reconstructible.h>
#include <util/string.h>
#include <util/misc_math.h>

/* libc includes */
extern "C" {
#include <string.h>
#include <stdlib.h>
}

/* libc-internal includes */
#include <internal/init.h>
#include <internal/clone_session.h>
#include <internal/errno.h>
#include <internal/pthread.h>


namespace Libc {
	class Slab_alloc;
	class Malloc;
}


class Libc::Slab_alloc : public Slab
{
	private:

		size_t const _object_size;

		size_t _calculate_block_size(size_t object_size)
		{
			size_t block_size = 16*object_size;
			return align_addr(block_size, AT_PAGE);
		}

	public:

		Slab_alloc(size_t object_size, Genode::Allocator &backing_store)
		:
			Slab(object_size, _calculate_block_size(object_size), 0, &backing_store),
			_object_size(object_size)
		{ }

		void *alloc()
		{
			return Slab::try_alloc(_object_size).convert<void *>(
				[&] (Allocation &a) { a.deallocate = false; return a.ptr; },
				[&] (Alloc_error)   { return nullptr; });
		}

		void dealloc(void *ptr) { Slab::free(ptr, _object_size); }
};


/**
 * Allocator that uses slabs for small objects sizes
 */
class Libc::Malloc
{
	private:

		using size_t = Genode::size_t;
		using addr_t = Genode::addr_t;

		enum {
			SLAB_START    = 5,  /* 32 bytes (log2) */
			SLAB_STOP     = 11, /* 2048 bytes (log2) */
			NUM_SLABS     = (SLAB_STOP - SLAB_START) + 1,
			DEFAULT_ALIGN = 16
		};

		struct Metadata
		{
			size_t size;
			size_t offset;

			/**
			 * Allocation metadata
			 *
			 * \param size    allocation size
			 * \param offset  offset of pointer from allocation
			 */
			Metadata(size_t size, size_t offset)
			: size(size), offset(offset) { }
		};

		/**
		 * Allocation overhead due to alignment and metadata storage
		 *
		 * We store the metadata of the allocation right before the pointer
		 * returned to the caller and can then retrieve the information when
		 * freeing the block. Therefore, we add room for metadata and
		 * alignment.
		 *
		 * Note, the worst case is an allocation that starts at
		 * 'align' byte - sizeof(Metadata) + 1 because it misses one byte of space
		 * for the metadata and therefore increases the worst-case allocation
		 * by ('align' - 1) bytes additionally to the metadata space.
		 */
		static constexpr size_t _room(size_t align)
		{
			return sizeof(Metadata) + (align - 1);
		}

		Genode::Allocator &_backing_store; /* back-end allocator */

		Constructible<Slab_alloc> _slabs[NUM_SLABS]; /* slab allocators */

		Mutex _mutex;

		/* the caches of threads with another generation are stale */
		unsigned const _generation;

		static_assert((unsigned)Malloc_cache::NUM_SLABS == (unsigned)NUM_SLABS);

		/*
		 * Entries a cache takes from a slab at once, a cache holds up to
		 * twice as many: up to 4 KiB, 2 to 32 entries
		 */
		static unsigned _batch(unsigned slab)
		{
			return Genode::max(2u, Genode::min(32u, 4096u >> (slab + SLAB_START)));
		}

		Malloc_cache *_cache()
		{
			if (!Pthread::tls_support())
				return nullptr;

			Pthread * const myself = Pthread::myself();
			if (!myself || !myself->malloc_cache.enabled)
				return nullptr;

			Malloc_cache &cache = myself->malloc_cache;
			if (cache.generation != _generation) {
				/* entries of a former malloc (after execve) */
				cache = Malloc_cache { };
				cache.enabled    = true;
				cache.generation = _generation;
			}
			return &cache;
		}

		void *_cached_alloc(Malloc_cache &cache, unsigned slab)
		{
			Malloc_cache::Entry *&head  = cache.head[slab];
			unsigned            &count = cache.count[slab];

			if (!head) {
				Mutex::Guard guard(_mutex);

				for (unsigned n = _batch(slab); n; n--) {
					auto * const e = (Malloc_cache::Entry *)_slabs[slab]->alloc();
					if (!e)
						break;
					e->next = head;
					head    = e;
					count++;
				}
			}

			Malloc_cache::Entry * const e = head;
			if (e) {
				head = e->next;
				count--;
			}
			return e;
		}

		void _cached_free(Malloc_cache &cache, unsigned slab, void *addr)
		{
			Malloc_cache::Entry *&head  = cache.head[slab];
			unsigned            &count = cache.count[slab];

			auto * const e = (Malloc_cache::Entry *)addr;
			e->next = head;
			head    = e;
			count++;

			if (count < 2*_batch(slab))
				return;

			Mutex::Guard guard(_mutex);

			for (unsigned n = _batch(slab); n; n--) {
				Malloc_cache::Entry * const free_e = head;
				head = free_e->next;
				count--;
				_slabs[slab]->dealloc(free_e);
			}
		}

		unsigned _slab_log2(size_t size) const
		{
			uint8_t msb = Genode::log2(size, 0u);

			/* size is greater than msb */
			if (size > (1U << msb))
				msb++;

			/* use smallest slab */
			if (size < (1U << SLAB_START))
				msb = SLAB_START;

			return msb;
		}

	public:

		Malloc(Genode::Allocator &backing_store, unsigned generation)
		:
			_backing_store(backing_store), _generation(generation)
		{
			for (unsigned i = SLAB_START; i <= SLAB_STOP; i++)
				_slabs[i - SLAB_START].construct(1U << i, backing_store);
		}

		~Malloc() { warning(__func__, " unexpectedly called"); }

		/**
		 * Allocator interface
		 */

		void * alloc(size_t size, size_t align = DEFAULT_ALIGN)
		{
			size_t   const real_size = size + _room(align);
			unsigned const msb       = _slab_log2(real_size);

			void *alloc_addr = nullptr;

			Malloc_cache * const cache = (msb > SLAB_STOP) ? nullptr : _cache();

			if (cache)
				alloc_addr = _cached_alloc(*cache, msb - SLAB_START);

			/* use backing store if requested memory is larger than largest slab */
			else if (msb > SLAB_STOP) {
				Mutex::Guard guard(_mutex);
				_backing_store.try_alloc(real_size).with_result(
					[&] (Range_allocator::Allocation &a) {
						a.deallocate = false; alloc_addr = a.ptr; },
					[&] (Alloc_error) { });
			} else {
				Mutex::Guard guard(_mutex);
				alloc_addr = _slabs[msb - SLAB_START]->alloc();
			}

			if (!alloc_addr) return nullptr;

			/* correctly align the allocation address */
			Metadata * const aligned_addr =
				(Metadata *)(((addr_t)alloc_addr + _room(align)) & ~(align - 1));

			size_t const offset = (addr_t)aligned_addr - (addr_t)alloc_addr;

			*(aligned_addr - 1) = Metadata(real_size, offset);

			return aligned_addr;
		}

		void *realloc(void *ptr, size_t size)
		{
			size_t const real_size     = size + _room(DEFAULT_ALIGN);
			size_t const old_real_size = ((Metadata *)ptr - 1)->size;

			/* do not reallocate if new size is less than the current size */
			if (real_size <= old_real_size)
				return ptr;

			/* allocate new block */
			void *new_addr = alloc(size);

			if (new_addr) {
				/* copy content from old block into new block */
				::memcpy(new_addr, ptr, old_real_size - _room(DEFAULT_ALIGN));

				/* free old block */
				free(ptr);
			}

			return new_addr;
		}

		void free(void *ptr)
		{
			Metadata *md = (Metadata *)ptr - 1;

			size_t   const  real_size  = md->size;
			unsigned const  msb        = _slab_log2(real_size);

			void *alloc_addr = (void *)((addr_t)ptr - md->offset);

			/* a cached entry has offset 0, its link may overlay the size */
			if (md->offset == 0) {
				error("libc free: meta-data offset is 0 for address: ", ptr,
				      " - double free or corrupted allocation");
				return;
			}

			Malloc_cache * const cache = (msb > SLAB_STOP) ? nullptr : _cache();

			if (cache) {
				md->offset = 0;
				_cached_free(*cache, msb - SLAB_START, alloc_addr);
				return;
			}

			Mutex::Guard lock_guard(_mutex);

			if (msb > SLAB_STOP) {
				_backing_store.free(alloc_addr, real_size);
			} else {
				_slabs[msb - SLAB_START]->dealloc(alloc_addr);
			}
		}

		void flush(Malloc_cache &cache)
		{
			if (cache.generation == _generation) {
				Mutex::Guard guard(_mutex);

				for (unsigned slab = 0; slab < NUM_SLABS; slab++)
					for (Malloc_cache::Entry *e = cache.head[slab]; e; ) {
						Malloc_cache::Entry * const next = e->next;
						_slabs[slab]->dealloc(e);
						e = next;
					}
			}
			cache = Malloc_cache { };
		}
};


using namespace Libc;


static Malloc *mallocator;


extern "C" void *malloc(size_t size)
{
	return mallocator->alloc(size);
}


extern "C" void *calloc(size_t nmemb, size_t size)
{
	void *addr = malloc(nmemb*size);
	if (addr)
		Genode::bzero(addr, nmemb*size);
	return addr;
}


extern "C" void free(void *ptr)
{
	if (ptr) mallocator->free(ptr);
}


extern "C" void *realloc(void *ptr, size_t size)
{
	if (!ptr) return malloc(size);

	if (!size) {
		free(ptr);
		return nullptr;
	}

	return mallocator->realloc(ptr, size);
}


extern "C" void *aligned_alloc(size_t alignment, size_t size)
{
	return mallocator->alloc(size, alignment);
}


int posix_memalign(void **memptr, size_t alignment, size_t size)
{
	*memptr = mallocator->alloc(size, alignment);

	if (!*memptr)
		return Errno(ENOMEM);

	return 0;
}


/* space for singleton object w/o destructor */
static long _malloc_obj[(sizeof(Malloc) + sizeof(long))/sizeof(long)];


/* generation of the malloc, a new one after 'reinit_malloc' */
static unsigned malloc_generation;


void Libc::init_malloc(Genode::Allocator &heap)
{
	mallocator = construct_at<Malloc>(_malloc_obj, heap, ++malloc_generation);
}


void Libc::init_malloc_cloned(Clone_connection &clone_connection)
{
	clone_connection.object_content(_malloc_obj);
	mallocator = (Malloc *)_malloc_obj;
}


void Libc::reinit_malloc(Genode::Allocator &heap)
{
	construct_at<Libc::Malloc>(_malloc_obj, heap, ++malloc_generation);
}


void Libc::flush_malloc_cache(Malloc_cache &cache)
{
	mallocator->flush(cache);
}
