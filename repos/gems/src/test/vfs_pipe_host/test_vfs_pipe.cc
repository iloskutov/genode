/*
 * \brief  Unit tests of the VFS pipe plugin on the host
 * \date   2026-12-15
 *
 * Each test states what a FIFO does on Linux (pipe(7), fifo(7)), as the
 * Android daemons on Genode expect it, and checks the plugin against it.
 * A failing check names the test and the expectation. All tests run, the
 * exit code is the number of failed ones.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <functional>
#include <vector>

#include <pipe_host.h>

using namespace Pipe_host;

namespace {

	unsigned    _checks, _failed_tests;
	bool        _test_failed;
	char const *_test;

	void check(bool ok, char const *what, long got = 0, long expected = 0)
	{
		_checks++;
		if (ok) return;
		_test_failed = true;
		printf("  FAIL %s: %s (got %ld, expected %ld)\n", _test, what, got, expected);
	}

	#define CHECK_EQ(got, expected, what) \
		do { long const g = (got), e = (expected); check(g == e, what, g, e); } while (0)

	enum { LINUX_PIPE_CAPACITY = 65536, PIPE_BUF = 4096 };

	char const *FIFOS = "pipe\n+ fifo a\n+ fifo b\n-\n";

	/* a fifo file system with an open reader and writer of /a */
	struct Fifo
	{
		Fs      &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		Channel &wr = *open(fs, "/a", true);

		~Fifo() { close(rd); close(wr); destroy(&fs); }
	};

	/*
	 * Fill until the pipe takes no more, in chunks of PIPE_BUF: Linux keeps
	 * a pipe in page-sized slots, chunks of another size leave slots partly
	 * empty, and only a whole page read frees a slot.
	 */
	long fill(Channel &wr)
	{
		static char chunk[PIPE_BUF];
		long total = 0;
		for (;;) {
			long const n = write(wr, chunk, sizeof(chunk));
			if (n == RETRY) {
				/* the rest, byte by byte (a write <= PIPE_BUF is all or nothing) */
				while (write(wr, chunk, 1) == 1) total++;
				return total;
			}
			if (n <= 0) return total;
			total += n;
		}
	}

	/*
	 * A POSIX test runs against Linux fifos too (test_vfs_pipe_linux). A
	 * PLUGIN test checks what only the plugin has: its stat size, its
	 * wakeups of the VFS user, its memory, its anonymous pipes, and its
	 * choices where it differs from Linux on purpose. A LINUX test records
	 * such a difference on the side of Linux and runs there only.
	 */
	enum Kind { POSIX, PLUGIN, LINUX };

	struct Test { Kind kind; char const *name; std::function<void()> fn; };

	std::vector<Test> const tests = {

	{ POSIX, "data arrives in order", [] {
		Fifo f;
		char out[100], in[100];
		for (unsigned i = 0; i < sizeof(out); i++) out[i] = char(i);
		CHECK_EQ(write(f.wr, out, 60), 60, "first write");
		CHECK_EQ(write(f.wr, out + 60, 40), 40, "second write");
		CHECK_EQ(read(f.rd, in, sizeof(in)), 100, "read all");
		check(memcmp(in, out, sizeof(in)) == 0, "content");
	} },

	{ POSIX, "a read returns what is there, up to its size", [] {
		Fifo f;
		char buf[10] = { };
		write(f.wr, "abc", 3);
		CHECK_EQ(read(f.rd, buf, sizeof(buf)), 3, "short read");
		write(f.wr, "0123456789abcdef", 16);
		CHECK_EQ(read(f.rd, buf, 10), 10, "read of 10");
		CHECK_EQ(read(f.rd, buf, 10), 6, "the rest");
	} },

	{ POSIX, "an empty pipe with a writer: the read would block", [] {
		Fifo f;
		char c;
		CHECK_EQ(read(f.rd, &c, 1), RETRY, "read");
	} },

	{ POSIX, "end of file once the last writer closed and the pipe is empty", [] {
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		Channel *wr = open(fs, "/a", true);
		write(*wr, "xy", 2);
		close(*wr);
		char buf[4];
		CHECK_EQ(read(rd, buf, sizeof(buf)), 2, "data before the end");
		CHECK_EQ(read(rd, buf, sizeof(buf)), 0, "end of file");
		close(rd); destroy(&fs);
	} },

	{ POSIX, "capacity as on Linux (64 KiB)", [] {
		Fifo f;
		CHECK_EQ(fill(f.wr), LINUX_PIPE_CAPACITY, "bytes taken by a full pipe");
	} },

	{ POSIX, "a write of up to PIPE_BUF bytes is all or nothing", [] {
		Fifo f;
		fill(f.wr);
		static char buf[PIPE_BUF];
		CHECK_EQ(write(f.wr, buf, 1), RETRY, "write of 1 into a full pipe");
		CHECK_EQ(read(f.rd, buf, PIPE_BUF), PIPE_BUF, "make room of PIPE_BUF");
		CHECK_EQ(write(f.wr, buf, 100), 100, "write of 100");
		CHECK_EQ(write(f.wr, buf, PIPE_BUF), RETRY, "write of PIPE_BUF into PIPE_BUF - 100");
		CHECK_EQ(write(f.wr, buf, PIPE_BUF - 100), PIPE_BUF - 100, "write of the rest");
	} },

	{ POSIX, "a write above PIPE_BUF may be partial", [] {
		Fifo f;
		fill(f.wr);
		static char buf[2*PIPE_BUF];
		CHECK_EQ(read(f.rd, buf, PIPE_BUF), PIPE_BUF, "make room of PIPE_BUF");
		CHECK_EQ(write(f.wr, buf, sizeof(buf)), PIPE_BUF, "partial write");
	} },

	{ POSIX, "data stays when a writer closes and another opens", [] {
		/* fifo(7): the data of a FIFO stays while it is open */
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		Channel *wr = open(fs, "/a", true);
		write(*wr, "message", 7);
		close(*wr);
		wr = open(fs, "/a", true);
		char buf[8] = { };
		CHECK_EQ(read(rd, buf, sizeof(buf)), 7, "unread data after the reopen");
		close(*wr); close(rd); destroy(&fs);
	} },

	{ POSIX, "a write wakes a reader that asked for readiness", [] {
		Fifo f;
		notify_read_ready(f.rd);
		unsigned long const before = read_ready_responses(f.rd);
		write(f.wr, "x", 1);
		dispatch_signals();
		CHECK_EQ(read_ready_responses(f.rd) - before, 1, "read-ready responses");
		check(read_ready(f.rd), "read_ready after the write");
	} },

	{ POSIX, "the close of the last writer wakes a waiting reader", [] {
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		Channel *wr = open(fs, "/a", true);
		notify_read_ready(rd);
		unsigned long const before = read_ready_responses(rd);
		close(*wr);
		dispatch_signals();
		CHECK_EQ(read_ready_responses(rd) - before, 1, "read-ready responses");
		char c;
		CHECK_EQ(read(rd, &c, 1), 0, "end of file");
		close(rd); destroy(&fs);
	} },

	{ POSIX, "readiness asked for while data is there is answered", [] {
		/* poll(2) reports POLLIN at once if data is there */
		Fifo f;
		write(f.wr, "x", 1);
		unsigned long const before = read_ready_responses(f.rd);
		notify_read_ready(f.rd);
		dispatch_signals();
		bool const answered = read_ready_responses(f.rd) > before || read_ready(f.rd);
		check(answered, "data there, but no response and not read-ready");
	} },

	{ PLUGIN, "a read that makes room wakes the VFS user (a waiting writer)", [] {
		Fifo f;
		fill(f.wr);
		unsigned long const before = user_wakeups();
		char buf[16];
		read(f.rd, buf, sizeof(buf));
		check(user_wakeups() > before, "no wakeup after the read made room");
	} },

	{ PLUGIN, "stat of a fifo: the bytes to read", [] {
		Fifo f;
		CHECK_EQ(stat_size(f.fs, "/a"), 0, "empty");
		write(f.wr, "12345", 5);
		CHECK_EQ(stat_size(f.fs, "/a"), 5, "after a write of 5");
		char buf[2];
		read(f.rd, buf, 2);
		CHECK_EQ(stat_size(f.fs, "/a"), 3, "after a read of 2");
	} },

	{ POSIX, "fifos are independent", [] {
		Fs &fs = *create(FIFOS);
		Channel &ra = *open(fs, "/a", false), &wa = *open(fs, "/a", true);
		Channel &rb = *open(fs, "/b", false), &wb = *open(fs, "/b", true);
		fill(wa);
		CHECK_EQ(write(wb, "b", 1), 1, "write to b while a is full");
		char c = 0;
		CHECK_EQ(read(rb, &c, 1), 1, "read of b");
		CHECK_EQ(c, 'b', "content of b");
		close(ra); close(wa); close(rb); close(wb); destroy(&fs);
	} },

	{ POSIX, "data wraps around the buffer intact", [] {
		Fifo f;
		unsigned char out = 0, in = 0;
		unsigned char buf[3000];
		for (unsigned round = 0; round < 200; round++) {
			for (unsigned i = 0; i < sizeof(buf); i++) buf[i] = out++;
			long const n = write(f.wr, buf, sizeof(buf));
			if (n != long(sizeof(buf))) { check(false, "write", n, sizeof(buf)); return; }
			long const r = read(f.rd, buf, sizeof(buf));
			for (long i = 0; i < r; i++)
				if (buf[i] != in++) { check(false, "content after wrap"); return; }
		}
	} },

	/* edge cases and errors */

	{ POSIX, "a write of 0 bytes returns 0, also into a full pipe", [] {
		Fifo f;
		char c = 0;
		CHECK_EQ(write(f.wr, &c, 0), 0, "into an empty pipe");
		fill(f.wr);
		CHECK_EQ(write(f.wr, &c, 0), 0, "into a full pipe");
	} },

	{ POSIX, "a read of 0 bytes returns 0, also from an empty pipe", [] {
		Fifo f;
		char c;
		CHECK_EQ(read(f.rd, &c, 0), 0, "from an empty pipe");
		write(f.wr, "x", 1);
		CHECK_EQ(read(f.rd, &c, 0), 0, "with data");
		CHECK_EQ(read(f.rd, &c, 1), 1, "the data is still there");
	} },

	{ POSIX, "a write above the capacity into an empty pipe takes the capacity", [] {
		Fifo f;
		static char buf[2*LINUX_PIPE_CAPACITY];
		CHECK_EQ(write(f.wr, buf, sizeof(buf)), LINUX_PIPE_CAPACITY, "bytes taken");
		CHECK_EQ(write(f.wr, buf, sizeof(buf)), RETRY, "then full");
	} },

	{ POSIX, "a reader of a fifo no writer opened yet: no data, but no hang-up", [] {
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		char c;
		long const n = read(rd, &c, 1);
		check(n == 0 || n == RETRY, "end of file or would block", n, 0);
		close(rd); destroy(&fs);
	} },

	{ POSIX, "with two writers, the end of file comes after both closed", [] {
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		Channel *w1 = open(fs, "/a", true), *w2 = open(fs, "/a", true);
		write(*w1, "1", 1);
		write(*w2, "2", 1);
		char buf[4] = { };
		CHECK_EQ(read(rd, buf, sizeof(buf)), 2, "data of both");
		check(buf[0] == '1' && buf[1] == '2', "in the order of the writes");
		close(*w1);
		CHECK_EQ(read(rd, buf, 1), RETRY, "one writer left: would block");
		close(*w2);
		CHECK_EQ(read(rd, buf, 1), 0, "end of file");
		close(rd); destroy(&fs);
	} },

	{ POSIX, "with two readers, each byte is read once", [] {
		Fs &fs = *create(FIFOS);
		Channel &r1 = *open(fs, "/a", false), &r2 = *open(fs, "/a", false);
		Channel &wr = *open(fs, "/a", true);
		write(wr, "abcd", 4);
		char buf[4];
		CHECK_EQ(read(r1, buf, 3), 3, "first reader");
		CHECK_EQ(read(r2, buf, 4), 1, "second reader gets the rest");
		CHECK_EQ(buf[0], 'd', "the rest");
		CHECK_EQ(read(r1, buf, 1), RETRY, "nothing left");
		close(r1); close(r2); close(wr); destroy(&fs);
	} },

	{ POSIX, "after the end of file, a new writer makes the reader wait again", [] {
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		close(*open(fs, "/a", true));
		char c;
		CHECK_EQ(read(rd, &c, 1), 0, "end of file");
		Channel &wr = *open(fs, "/a", true);
		CHECK_EQ(read(rd, &c, 1), RETRY, "would block with the new writer");
		write(wr, "y", 1);
		CHECK_EQ(read(rd, &c, 1), 1, "data of the new writer");
		close(wr); close(rd); destroy(&fs);
	} },

	{ POSIX, "data stays when the reader closes and another opens", [] {
		Fs &fs = *create(FIFOS);
		Channel *rd = open(fs, "/a", false);
		Channel &wr = *open(fs, "/a", true);
		write(wr, "keep", 4);
		close(*rd);
		rd = open(fs, "/a", false);
		char buf[8];
		CHECK_EQ(read(*rd, buf, sizeof(buf)), 4, "data after the reader's reopen");
		close(*rd); close(wr); destroy(&fs);
	} },

	{ POSIX, "data is gone once all ends of a fifo closed", [] {
		Fs &fs = *create(FIFOS);
		Channel *rd = open(fs, "/a", false);
		Channel *wr = open(fs, "/a", true);
		write(*wr, "stale", 5);
		close(*wr); close(*rd);
		rd = open(fs, "/a", false);
		char buf[8];
		long const n = read(*rd, buf, sizeof(buf));
		check(n == 0 || n == RETRY, "no stale data", n, 0);
		close(*rd); destroy(&fs);
	} },

	{ LINUX, "a write without a reader fails (EPIPE)", [] {
		Fs &fs = *create(FIFOS);
		Channel &rd = *open(fs, "/a", false);
		Channel &wr = *open(fs, "/a", true);
		close(rd);
		CHECK_EQ(write(wr, "x", 1), DENIED, "write");
		close(wr); destroy(&fs);
	} },

	{ POSIX, "no write to a reader, no read of a writer", [] {
		Fifo f;
		char c = 0;
		CHECK_EQ(write(f.rd, &c, 1), DENIED, "write to the reader");
		CHECK_EQ(read(f.wr, &c, 1), DENIED, "read of the writer");
	} },

	{ POSIX, "a fifo not configured does not open", [] {
		Fs &fs = *create(FIFOS);
		check(!open(fs, "/c", false), "reader of /c");
		check(!open(fs, "/c", true),  "writer of /c");
		destroy(&fs);
	} },

	/* the plugin's choice where it differs from Linux on purpose */

	{ PLUGIN, "a write without a reader goes into the pipe (no EPIPE)", [] {
		/* libc would report a denied write as EINVAL, a daemon retries at once */
		Fs &fs = *create(FIFOS);
		Channel &wr = *open(fs, "/a", true);
		CHECK_EQ(write(wr, "x", 1), 1, "write before any reader");
		Channel *rd = open(fs, "/a", false);
		CHECK_EQ(write(wr, "y", 1), 1, "write with the reader");
		close(*rd);
		CHECK_EQ(write(wr, "z", 1), 1, "write after the reader left");
		rd = open(fs, "/a", false);
		char buf[4] = { };
		CHECK_EQ(read(*rd, buf, sizeof(buf)), 3, "all of it for the next reader");
		close(*rd); close(wr); destroy(&fs);
	} },

	{ PLUGIN, "the anonymous pipe: /new names a pipe, its in and out", [] {
		Fs &fs = *create("pipe\n-\n");
		Channel &n = *open(fs, "/new", false);
		char name[16] = { };
		long const len = read(n, name, sizeof(name) - 1);
		check(len > 0, "name of the new pipe", len, 1);
		char in[32], out[32];
		snprintf(in,  sizeof(in),  "/%s/in",  name);
		snprintf(out, sizeof(out), "/%s/out", name);
		Channel *wr = open(fs, in, true), *rd = open(fs, out, false);
		check(wr && rd, "open of in and out");
		if (wr && rd) {
			write(*wr, "hi", 2);
			char buf[2];
			CHECK_EQ(read(*rd, buf, 2), 2, "read of out");
		}
		check(!open(fs, in, false), "in is not readable");
		check(!open(fs, out, true), "out is not writeable");
		if (wr) close(*wr);
		if (rd) close(*rd);
		close(n); destroy(&fs);
	} },

	{ PLUGIN, "no memory left after all is closed", [] {
		unsigned long const before = bytes_allocated();
		{
			Fifo f;
			write(f.wr, "x", 1);
		}
		Fs &fs = *create("pipe\n-\n");
		Channel &n = *open(fs, "/new", false);
		close(n);
		destroy(&fs);
		CHECK_EQ(bytes_allocated(), before, "bytes allocated");
	} },
	};
}


int main()
{
	verbose(getenv("VERBOSE") != nullptr);

	/* a write without a reader raises SIGPIPE on Linux */
	signal(SIGPIPE, SIG_IGN);

	unsigned skipped = 0;
	for (Test const &t : tests) {
		if ((t.kind == PLUGIN && !is_plugin()) || (t.kind == LINUX && is_plugin())) {
			skipped++; continue; }
		_test = t.name;
		_test_failed = false;
		t.fn();
		printf("%s %s\n", _test_failed ? "FAIL" : "ok  ", t.name);
		if (_test_failed) _failed_tests++;
	}
	printf("%s: %zu tests, %u skipped, %u checks, %u failed\n",
	       is_plugin() ? "plugin" : "linux", tests.size(), skipped, _checks, _failed_tests);
	return int(_failed_tests);
}
