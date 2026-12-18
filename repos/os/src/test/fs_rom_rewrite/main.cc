/*
 * \brief  Test of fs_rom with a report rewritten while it is read
 * \author Ivan Loskutov
 * \date   2026-12-18
 *
 * A reporter rewrites one report 16 times a millisecond, alternately
 * 3000 bytes and one, via fs_report into a RAM file system, while the ROM of fs_rom is
 * read at each change. A rewrite truncates the file, so a read of fs_rom
 * may find less than the size it learned before: the ROM must still
 * answer, with the content it got, and notify of the next version.
 *
 * Then, in rounds, a thread truncates a long report while a new ROM
 * session is opened, with a delay that sweeps the time of its reads. The
 * session installs its signal handler only later: a change during its
 * reads must still be signalled, so that the ROM ends with the short
 * report.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <base/component.h>
#include <base/thread.h>
#include <base/blockade.h>
#include <util/reconstructible.h>
#include <base/log.h>
#include <base/attached_rom_dataspace.h>
#include <os/reporter.h>
#include <timer_session/connection.h>

namespace Test {
	struct Writer;
	struct Main;
	using namespace Genode;
}


/*
 * Writes a report of 1 MiB, read by fs_rom in several packets, and
 * truncates it to one byte after a delay, from a thread of its own
 */
struct Test::Writer : Thread
{
	enum { LONG = 1024*1024 };

	Timer::Connection _timer;

	Reporter _reporter;

	char _content[LONG] { };

	Blockade _go { };

	uint64_t volatile _delay_us = 0;

	bool volatile done = true;

	Writer(Env &env)
	:
		Thread(env, "writer", Stack_size { 16*1024 }),
		_timer(env),
		_reporter(env, "rewrite", "rewrite", LONG + 4096)
	{
		for (char &c : _content) c = 'x';
		_reporter.enabled(true);
	}

	/* called while the thread waits */
	void write_long() {
		(void)_reporter.generate(Const_byte_range_ptr(_content, LONG)); }

	void truncate_after(uint64_t delay_us)
	{
		_delay_us = delay_us;
		done = false;
		_go.wakeup();
	}

	void entry() override
	{
		for (;;) {
			_go.block();
			_timer.usleep(_delay_us);
			(void)_reporter.generate(Const_byte_range_ptr(_content, 1));
			done = true;
		}
	}
};


struct Test::Main
{
	enum { DURATION_MS = 60*1000, ROUNDS = 1000, ROUND_STEP_MS = 20 };

	Env &_env;

	Timer::Connection _timer { _env };

	Reporter _reporter { _env, "rewrite", "rewrite", 4096 };

	char _content[3000] { };

	Attached_rom_dataspace _rom { _env, "rewrite" };

	unsigned long _reports = 0, _updates = 0;

	uint64_t const _start_ms = _timer.elapsed_ms();

	bool _done = false;

	/* rounds of a truncation during the reads of a new ROM session */
	unsigned _round = 0, _stale = 0;
	bool     _sigh_installed = false;

	Constructible<Writer> _writer { };

	Constructible<Attached_rom_dataspace> _fresh { };

	Signal_handler<Main> _fresh_handler { _env.ep(), *this, &Main::_handle_fresh };

	void _handle_fresh() { _fresh->update(); }

	Timer::Connection _round_timer { _env };   /* timeouts, not the periodic signal */

	Timer::One_shot_timeout<Main> _round_timeout { _round_timer, *this, &Main::_handle_round };

	bool _fresh_is_last() const
	{
		char const * const rom = _fresh->local_addr<char const>();
		size_t const size = _fresh->size();
		bool const long_one = size >= Writer::LONG && rom[Writer::LONG - 1] == 'x';
		bool const short_one = size >= 1 && rom[0] == 'x' && (size < 2 || rom[1] == 0);
		return short_one && !long_one;
	}

	void _handle_round(Duration)
	{
		if (!_sigh_installed) {
			_fresh->sigh(_fresh_handler);
			_sigh_installed = true;
			_round_timeout.schedule(Microseconds { ROUND_STEP_MS*1000 });
			return;
		}

		if (!_writer->done)
			error("truncation of round ", _round, " not done");
		if (!_fresh_is_last()) {
			_stale++;
			log("round ", _round, ": stale ROM, truncated after ", _delay_us(), " us");
		}

		if (++_round == ROUNDS) {
			_fresh.destruct();
			log(_round, " rounds, ", _stale, " with a stale ROM");
			if (_stale)
				error("a ROM session kept a stale version");
			log("--- test done ---");
			return;
		}
		_start_round();
	}

	uint64_t _delay_us() const { return (_round % 200)*20; }

	void _start_round()
	{
		_fresh.destruct();
		if (!_writer.constructed()) {
			_writer.construct(_env);
			_writer->start();
		}
		_writer->write_long();
		_writer->truncate_after(_delay_us());
		_fresh.construct(_env, "rewrite");
		_sigh_installed = false;
		_round_timeout.schedule(Microseconds { ROUND_STEP_MS*1000 });
	}

	/* alternately 3000 bytes and one */
	void _report()
	{
		size_t const n = (_reports++ & 1) ? sizeof(_content) : 1;
		(void)_reporter.generate(Const_byte_range_ptr(_content, n));
	}

	Signal_handler<Main> _rom_handler { _env.ep(), *this, &Main::_handle_rom };

	void _handle_rom()
	{
		_rom.update();
		_updates++;
	}

	/* a report each millisecond, the ROM updates in between */
	Signal_handler<Main> _report_handler { _env.ep(), *this, &Main::_handle_report };

	void _handle_report()
	{
		if (_done)
			return;

		for (unsigned i = 0; i < 16; i++)
			_report();

		if (_timer.elapsed_ms() - _start_ms >= DURATION_MS) {
			_done = true;
			_timer.trigger_periodic(0);
			log(_reports, " reports, ", _updates, " ROM updates");
			_start_round();
		}
	}

	Main(Env &env) : _env(env)
	{
		for (char &c : _content) c = 'x';
		_reporter.enabled(true);
		_rom.sigh(_rom_handler);
		_timer.sigh(_report_handler);
		_timer.trigger_periodic(1000);
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
