/*
 * \brief  Latency of calls to core while core's CPU is busy
 * \author Ivan Loskutov
 * \date   2026-12-18
 *
 * A spinner thread keeps the CPU of core's entrypoint (CPU 0) busy. A
 * caller on another CPU times calls to core (Pd_session::stats). Core
 * runs them in its entrypoint on CPU 0, which must not wait behind the
 * spinner: kernel helping, which would let the caller's time run core,
 * works only between threads of the same CPU.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/* Genode includes */
#include <base/component.h>
#include <base/log.h>
#include <base/thread.h>

/* base-hw includes */
#include <kernel/interface.h>

namespace Test {

	using namespace Genode;

	struct Spinner;
	struct Caller;
	struct Main;
}


struct Test::Spinner : Thread
{
	unsigned long volatile rounds { 0 };

	Spinner(Env &env, Location location)
	: Thread(env, "spinner", Stack_size { 16*1024 }, location) { }

	void entry() override { for (;;) rounds = rounds + 1; }
};


struct Test::Caller : Thread
{
	enum { CALLS = 500, MAX_US = 2000 };

	Env &env;

	Blockade done { };

	uint64_t total_us { 0 }, max_us { 0 };

	Caller(Env &env, Location location)
	: Thread(env, "caller", Stack_size { 16*1024 }, location), env(env) { }

	void entry() override
	{
		for (unsigned i = 0; i < CALLS; i++) {
			uint64_t const start = Kernel::time();
			(void)env.pd().stats();
			uint64_t const us = Kernel::time() - start;
			total_us += us;
			max_us    = max(max_us, us);
		}
		done.wakeup();
	}
};


struct Test::Main
{
	Env &env;

	Affinity::Space const space = env.cpu().affinity_space();

	Spinner spinner { env, space.location_of_index(0) };
	Caller  caller  { env, space.location_of_index(1) };

	Main(Env &env) : env(env)
	{
		spinner.start();
		caller.start();
		caller.done.block();

		log(unsigned(Caller::CALLS), " calls to core: average ",
		    caller.total_us / Caller::CALLS, " us, max ", caller.max_us, " us");

		log(caller.max_us <= Caller::MAX_US ? "--- test succeeded ---"
		                                    : "--- test failed ---");
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
