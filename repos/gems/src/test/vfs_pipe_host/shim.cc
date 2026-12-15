/*
 * \brief  The parts of Genode's base library the pipe plugin needs on the host
 * \date   2026-12-15
 *
 * Single-threaded: locks and mutexes do nothing. A local submit of a signal
 * context is queued until 'Pipe_host::dispatch_signals' delivers it to the
 * dispatcher the entrypoint manages for that context. The log goes to
 * stderr if asked for, warnings and errors are counted.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <base/allocator.h>
#include <base/entrypoint.h>
#include <base/log.h>
#include <base/mutex.h>
#include <base/lock.h>
#include <base/signal.h>
#include <base/thread.h>

#include "shim.h"

extern "C" int  write(int, void const *, unsigned long);
extern "C" void abort();

using namespace Genode;


/*************
 ** Signals **
 *************/

namespace {

	enum { MAX_DISPATCHERS = 256, MAX_PENDING = 1024 };

	Signal_dispatcher_base *_shim_dispatchers[MAX_DISPATCHERS];
	Signal_context         *_shim_pending[MAX_PENDING];
	unsigned                _shim_num_pending;

	void _fatal(char const *msg)
	{
		write(2, msg, Genode::strlen(msg));
		abort();
	}
}


Signal_context_capability Entrypoint::manage(Signal_dispatcher_base &d)
{
	for (Signal_dispatcher_base *&slot : _shim_dispatchers)
		if (!slot) { slot = &d; return { }; }

	_fatal("shim: too many signal dispatchers\n");
	return { };
}


void Entrypoint::dissolve(Signal_dispatcher_base &d)
{
	for (Signal_dispatcher_base *&slot : _shim_dispatchers)
		if (slot == &d) slot = nullptr;

	/* a dissolved context receives no queued signal */
	for (unsigned i = 0; i < _shim_num_pending; i++)
		if (_shim_pending[i] == static_cast<Signal_context *>(&d))
			_shim_pending[i] = nullptr;
}


Signal_context::~Signal_context() { }


void Signal_context::local_submit()
{
	/* signals of a context coalesce, as with Genode's signals */
	for (unsigned i = 0; i < _shim_num_pending; i++)
		if (_shim_pending[i] == this) return;

	if (_shim_num_pending == MAX_PENDING)
		_fatal("shim: too many pending signals\n");

	_shim_pending[_shim_num_pending++] = this;
}


unsigned Shim::dispatch_signals()
{
	unsigned delivered = 0;

	while (_shim_num_pending) {

		Signal_context *ctx = _shim_pending[0];
		for (unsigned i = 1; i < _shim_num_pending; i++)
			_shim_pending[i - 1] = _shim_pending[i];
		_shim_num_pending--;

		if (!ctx) continue;

		for (Signal_dispatcher_base *d : _shim_dispatchers)
			if (d && static_cast<Signal_context *>(d) == ctx) {
				d->dispatch(1);
				delivered++;
				break;
			}
	}
	return delivered;
}


/*********************
 ** Locks, mutexes  **
 *********************/

Lock::Lock(Lock::State) : _owner(nullptr) { }
void Lock::lock()   { }
void Lock::unlock() { }

void Mutex::acquire() { }
void Mutex::release() { }

Thread *Thread::myself() { return nullptr; }

Native_capability::Native_capability() { }
void Native_capability::_dec() { }


/*********
 ** Log **
 *********/

namespace {

	struct Stderr_output : Output
	{
		void out_char(char c) override
		{
			if (Shim::verbose) write(2, &c, 1);
		}

		void out_string(char const *s, size_t n) override
		{
			if (Shim::verbose) write(2, s, n);
		}
	};
}

bool          Shim::verbose  = false;
unsigned long Shim::warnings = 0;


void Log::_acquire(Type type)
{
	_type = type;
	if (type != LOG) Shim::warnings++;

	static char const *prefix[] = { "", "Warning: ", "Error: " };
	_output.out_string(prefix[type]);
}


void Log::_release() { _output.out_char('\n'); }


Log &Log::log()
{
	static Stderr_output output;
	static Log log { output };
	return log;
}


/*************************
 ** C++ runtime helpers **
 *************************/

void *operator new (__SIZE_TYPE__ s, Allocator &a) { return a.alloc(s); }

void operator delete (void *ptr, Deallocator &dealloc)
{
	if (dealloc.need_size_for_free())
		_fatal("shim: delete with an allocator that needs the size\n");

	dealloc.free(ptr, 0);
}


void Genode::raise(Alloc_error)
{
	_fatal("shim: allocation failed\n");
	for (;;);
}
