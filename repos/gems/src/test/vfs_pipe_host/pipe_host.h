/*
 * \brief  The VFS pipe plugin on the host: interface for tests and fuzzers
 * \date   2026-12-15
 *
 * The plugin (repos/gems/src/lib/vfs/pipe/plugin.cc) is built unmodified for
 * the host. This interface hides Genode's headers, so that the tests may use
 * the C++ standard library. Signals of the plugin (its read-notify handler)
 * are queued and delivered only by 'dispatch_signals', so a test chooses
 * when the entrypoint would have run them.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _PIPE_HOST_H_
#define _PIPE_HOST_H_

namespace Pipe_host {

	enum : long { RETRY = -1, DENIED = -2 };

	struct Fs;
	struct Channel;

	/**
	 * True for the plugin, false for the fifos of the host (pipe_linux.cc)
	 */
	bool is_plugin();

	/**
	 * File system of the plugin, configured by the HID text 'config'
	 *
	 * "pipe\n+ fifo a\n+ fifo b\n-\n" gives the fifos /a and /b,
	 * "pipe\n-\n" the file system of anonymous pipes (/new). The HID
	 * text must end with its "-" line, else the sub nodes are dropped.
	 */
	Fs  *create(char const *config);
	void destroy(Fs *);

	/**
	 * Open 'path', nullptr if denied
	 */
	Channel *open(Fs &, char const *path, bool writeable);
	void     close(Channel &);

	/**
	 * \return bytes written, RETRY or DENIED
	 */
	long write(Channel &, void const *src, unsigned long num_bytes);

	/**
	 * \return bytes read (0 at the end of file), RETRY or DENIED
	 */
	long read(Channel &, void *dst, unsigned long num_bytes);

	bool read_ready(Channel const &);
	bool write_ready(Channel const &);

	/**
	 * Ask for a read-ready response once the channel has data
	 */
	void notify_read_ready(Channel &);

	/**
	 * Read-ready responses the channel received so far
	 */
	unsigned long read_ready_responses(Channel const &);

	/**
	 * Size of 'path' by 'stat', -1 if denied
	 */
	long stat_size(Fs &, char const *path);

	/**
	 * Deliver the queued signals of the plugin
	 *
	 * \return number of signals delivered
	 */
	unsigned dispatch_signals();

	/**
	 * Calls of the plugin to 'Vfs::Env::User::wakeup_vfs_user' so far
	 */
	unsigned long user_wakeups();

	/**
	 * Bytes allocated by the plugin and not freed
	 */
	unsigned long bytes_allocated();

	/**
	 * Warnings and errors the plugin logged so far
	 */
	unsigned long warnings();

	/**
	 * Print the plugin's log messages to stderr
	 */
	void verbose(bool);
}

#endif /* _PIPE_HOST_H_ */
