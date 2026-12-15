/*
 * \brief  Fuzz target: the VFS pipe plugin against a model
 * \date   2026-12-15
 *
 * The input is a sequence of operations on two fifos: open a reader or a
 * writer, close, write, read, ask for read readiness, deliver the signals.
 * A model (a byte queue per fifo with the plugin's rules) predicts every
 * result: bytes written or RETRY, bytes read and their content, RETRY or
 * the end of file, readiness, stat size, read-ready responses and wakeups
 * of the VFS user. After all channels are closed, the memory of the
 * channels must be freed. A mismatch aborts.
 *
 * The model follows Linux (checked by test_vfs_pipe_linux), but for one
 * difference: a write without a reader goes into the pipe, without EPIPE
 * (see the plugin's write).
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>

#include <fuzzer/FuzzedDataProvider.h>

#include <pipe_host.h>

using namespace Pipe_host;

namespace {

	enum {
		CAPACITY     = 65536,
		POSIX_PIPE_BUF     = 4096,
		MAX_CHANNELS = 8,
		MAX_IO       = 5*POSIX_PIPE_BUF,
		NUM_FIFOS    = 2,
	};

	char const *CONFIG = "pipe\n+ fifo a\n+ fifo b\n-\n";
	char const *PATHS[NUM_FIFOS] = { "/a", "/b" };

	[[noreturn]] void mismatch(char const *what, long got, long expected)
	{
		fprintf(stderr, "mismatch: %s: got %ld, expected %ld\n", what, got, expected);
		abort();
	}

	void expect(long got, long expected, char const *what)
	{
		if (got != expected) mismatch(what, got, expected);
	}

	struct Model_fifo
	{
		std::deque<unsigned char> data { };

		unsigned num_writers         = 0;
		unsigned num_readers         = 0;
		bool     waiting_for_writers = true;
		bool     signal_pending      = false;
		unsigned char next           = 0;   /* content of the next byte written */
	};

	struct Open_channel
	{
		Channel      *channel;
		unsigned      fifo;
		bool          writer;
		bool          waiting;     /* asked for read readiness */
		unsigned long responses;   /* expected read-ready responses */
	};

	struct State
	{
		Fs &fs;

		Model_fifo fifos[NUM_FIFOS] { };

		std::vector<Open_channel> channels { };

		unsigned long wakeups = user_wakeups();

		/* a write that moved data answers the waiting readers at once */
		void answer_waiters(unsigned fifo)
		{
			for (Open_channel &c : channels)
				if (c.fifo == fifo && c.waiting) {
					c.waiting = false;
					c.responses++;
				}
		}

		void check_channels()
		{
			for (Open_channel const &c : channels) {
				Model_fifo const &f = fifos[c.fifo];
				expect(read_ready(*c.channel),  !c.writer && !f.data.empty(), "read_ready");
				expect(write_ready(*c.channel), c.writer, "write_ready");
				expect(long(read_ready_responses(*c.channel)), long(c.responses),
				       "read-ready responses");
			}
			for (unsigned i = 0; i < NUM_FIFOS; i++)
				expect(stat_size(fs, PATHS[i]), long(fifos[i].data.size()), "stat size");
			expect(long(user_wakeups()), long(wakeups), "wakeups of the VFS user");
		}

		void open_channel(unsigned fifo, bool writer)
		{
			unsigned n = 0;
			for (Open_channel const &c : channels) if (c.fifo == fifo) n++;
			if (n == MAX_CHANNELS) return;

			Channel *channel = open(fs, PATHS[fifo], writer);
			if (!channel) mismatch("open denied", 0, 1);

			Model_fifo &f = fifos[fifo];
			if (writer) {
				f.num_writers++;
				f.waiting_for_writers = false;
			} else {
				if (f.num_writers == 0 && f.data.empty())
					f.waiting_for_writers = true;
				f.num_readers++;
			}
			channels.push_back({ channel, fifo, writer, false, 0 });
		}

		void close_channel(size_t i)
		{
			Open_channel const c = channels[i];
			channels.erase(channels.begin() + long(i));
			close(*c.channel);

			Model_fifo &f = fifos[c.fifo];
			if (c.writer) {
				if (--f.num_writers == 0)
					f.signal_pending = true;
			} else {
				f.num_readers--;
				f.waiting_for_writers = false;
			}
			if (f.num_readers == 0 && f.num_writers == 0)
				f.data.clear();
		}

		void write_channel(Open_channel &c, unsigned long n)
		{
			Model_fifo &f = fifos[c.fifo];
			static unsigned char buf[MAX_IO];
			for (unsigned long i = 0; i < n; i++) buf[i] = (unsigned char)(f.next + i);

			unsigned long const avail = CAPACITY - f.data.size();
			long expected;
			if (!c.writer)                        expected = DENIED;
			else if (n == 0)                      expected = 0;
			else if (avail == 0)                  expected = RETRY;
			else if (n <= POSIX_PIPE_BUF && avail < n)  expected = RETRY;
			else                                  expected = long(n < avail ? n : avail);

			long const got = write(*c.channel, buf, n);
			expect(got, expected, "write");

			if (got > 0) {
				for (long i = 0; i < got; i++) f.data.push_back(buf[i]);
				f.next = (unsigned char)(f.next + got);
				wakeups++;
				answer_waiters(c.fifo);
			}
		}

		void read_channel(Open_channel &c, unsigned long n)
		{
			Model_fifo &f = fifos[c.fifo];
			static unsigned char buf[MAX_IO];

			long expected;
			if (c.writer)
				expected = DENIED;
			else if (n == 0)
				expected = 0;
			else if (!f.data.empty())
				expected = long(n < f.data.size() ? n : f.data.size());
			else if (f.num_writers == 0 && !f.waiting_for_writers)
				expected = 0;
			else
				expected = RETRY;

			long const got = read(*c.channel, buf, n);
			expect(got, expected, "read");

			for (long i = 0; i < got; i++) {
				expect(buf[i], f.data.front(), "content");
				f.data.pop_front();
			}
			if (got > 0) wakeups++;
		}

		void notify(Open_channel &c)
		{
			notify_read_ready(*c.channel);
			if (!c.writer) c.waiting = true;
		}

		void dispatch()
		{
			dispatch_signals();
			for (unsigned i = 0; i < NUM_FIFOS; i++)
				if (fifos[i].signal_pending) {
					fifos[i].signal_pending = false;
					answer_waiters(i);
				}
		}
	};
}


extern "C" int LLVMFuzzerTestOneInput(uint8_t const *data, size_t size)
{
	FuzzedDataProvider in(data, size);

	Fs *fs = create(CONFIG);
	if (!fs) mismatch("create", 0, 1);

	unsigned long const fs_bytes = bytes_allocated();

	{
		State s { *fs };

		while (in.remaining_bytes()) {

			unsigned const op   = in.ConsumeIntegralInRange<unsigned>(0, 6);
			unsigned const fifo = in.ConsumeIntegralInRange<unsigned>(0, NUM_FIFOS - 1);

			Open_channel *c = nullptr;
			size_t index = 0;
			if (!s.channels.empty()) {
				index = in.ConsumeIntegralInRange<size_t>(0, s.channels.size() - 1);
				c = &s.channels[index];
			}

			switch (op) {
			case 0: s.open_channel(fifo, false); break;
			case 1: s.open_channel(fifo, true);  break;
			case 2: if (c) s.close_channel(index); break;
			case 3: if (c) s.write_channel(*c, in.ConsumeIntegralInRange<unsigned long>(0, MAX_IO)); break;
			case 4: if (c) s.read_channel (*c, in.ConsumeIntegralInRange<unsigned long>(0, MAX_IO)); break;
			case 5: if (c) s.notify(*c); break;
			case 6: s.dispatch(); break;
			}
			s.check_channels();
		}

		while (!s.channels.empty())
			s.close_channel(s.channels.size() - 1);
		s.dispatch();
	}

	expect(long(bytes_allocated()), long(fs_bytes), "bytes left after all channels closed");

	destroy(fs);
	return 0;
}
