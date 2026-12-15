/*
 * \brief  'pipe_host.h' with Linux fifos, to check the tests themselves
 * \date   2026-12-15
 *
 * The tests marked as POSIX run against the fifos of the host as well: a
 * test that fails here expects what Linux does not do. Each fifo of the
 * configuration is made with mkfifo in a fresh directory, channels are
 * non-blocking descriptors, a read-ready response is a poll that reports
 * the descriptor readable (or hung up) after 'notify_read_ready'.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pipe_host.h"

struct Pipe_host::Fs
{
	std::string              dir;
	std::vector<std::string> fifos;
};


struct Pipe_host::Channel
{
	int           fd;
	bool          waiting   = false;
	unsigned long responses = 0;
};


bool Pipe_host::is_plugin() { return false; }


Pipe_host::Fs *Pipe_host::create(char const *config)
{
	char dir[] = "/tmp/vfs_pipe_linux.XXXXXX";
	if (!mkdtemp(dir)) return nullptr;

	Fs *fs = new Fs { dir, { } };

	/* the "+ fifo <name>" lines of the HID text */
	std::string const text { config };
	for (size_t pos = 0; (pos = text.find("+ fifo ", pos)) != std::string::npos; ) {
		pos += 7;
		std::string const name = text.substr(pos, text.find('\n', pos) - pos);
		if (mkfifo((fs->dir + "/" + name).c_str(), 0600) == 0)
			fs->fifos.push_back(name);
	}
	return fs;
}


void Pipe_host::destroy(Fs *fs)
{
	if (!fs) return;
	for (std::string const &name : fs->fifos)
		unlink((fs->dir + "/" + name).c_str());
	rmdir(fs->dir.c_str());
	delete fs;
}


Pipe_host::Channel *Pipe_host::open(Fs &fs, char const *path, bool writeable)
{
	int const fd = ::open((fs.dir + path).c_str(),
	                      (writeable ? O_WRONLY : O_RDONLY) | O_NONBLOCK);
	return fd < 0 ? nullptr : new Channel { fd };
}


void Pipe_host::close(Channel &c) { ::close(c.fd); delete &c; }


long Pipe_host::write(Channel &c, void const *src, unsigned long num_bytes)
{
	long const n = ::write(c.fd, src, num_bytes);
	if (n >= 0) return n;
	return errno == EAGAIN ? RETRY : DENIED;
}


long Pipe_host::read(Channel &c, void *dst, unsigned long num_bytes)
{
	long const n = ::read(c.fd, dst, num_bytes);
	if (n >= 0) return n;
	return errno == EAGAIN ? RETRY : DENIED;
}


static short poll_events(int fd, short events)
{
	pollfd p { fd, events, 0 };
	return ::poll(&p, 1, 0) == 1 ? p.revents : 0;
}


bool Pipe_host::read_ready (Channel const &c) { return poll_events(c.fd, POLLIN)  & POLLIN; }
bool Pipe_host::write_ready(Channel const &c) { return poll_events(c.fd, POLLOUT) & POLLOUT; }

void Pipe_host::notify_read_ready(Channel &c) { c.waiting = true; }


unsigned long Pipe_host::read_ready_responses(Channel const &c)
{
	Channel &m = const_cast<Channel &>(c);
	if (m.waiting && (poll_events(m.fd, POLLIN) & (POLLIN | POLLHUP))) {
		m.waiting = false;
		m.responses++;
	}
	return m.responses;
}


long Pipe_host::stat_size(Fs &fs, char const *path)
{
	struct stat st { };
	return ::stat((fs.dir + path).c_str(), &st) == 0 ? long(st.st_size) : -1;
}


unsigned      Pipe_host::dispatch_signals() { return 0; }
unsigned long Pipe_host::user_wakeups()     { return 0; }
unsigned long Pipe_host::bytes_allocated()  { return 0; }
unsigned long Pipe_host::warnings()         { return 0; }
void          Pipe_host::verbose(bool)      { }
