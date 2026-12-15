/*
 * \brief  The VFS pipe plugin on the host
 * \date   2026-12-15
 *
 * Implements 'pipe_host.h' with Genode's VFS interface: a 'Vfs::Env' whose
 * allocator counts the bytes in use, whose user counts its wakeups, and
 * whose Genode environment has nothing but an entrypoint, which the plugin
 * only passes to its signal handler (see shim.cc).
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <vfs/env.h>
#include <util/hid.h>

#include "pipe_host.h"
#include "shim.h"

extern "C" void *malloc(unsigned long);
extern "C" void  free(void *);
extern "C" void  abort();

extern "C" Genode::Vfs::File_system::Factory *vfs_file_system_factory(void);

using namespace Genode;


namespace {

	/* blocks with their size in front, for the count of bytes in use */
	struct Host_alloc : Allocator
	{
		unsigned long used = 0;

		Alloc_result try_alloc(size_t num_bytes) override
		{
			size_t *block = (size_t *)::malloc(num_bytes + sizeof(size_t)*2);
			if (!block)
				return Alloc_error::OUT_OF_RAM;

			block[0] = num_bytes;
			used += num_bytes;
			return { *this, { .ptr = block + 2, .num_bytes = num_bytes } };
		}

		void _free(Allocation &a) override { free(a.ptr, a.num_bytes); }

		void free(void *ptr, size_t) override
		{
			if (!ptr) return;
			size_t *block = (size_t *)ptr - 2;
			used -= block[0];
			::free(block);
		}

		bool   need_size_for_free() const override { return false; }
		size_t overhead(size_t)     const override { return 0; }
	};

	Host_alloc _alloc;

	unsigned long _user_wakeups;

	/*
	 * Genode environment: the plugin uses 'ep()' only, to construct its
	 * signal handler. The entrypoint is never accessed (shim.cc), so it is
	 * storage only.
	 */
	/* for what the plugin never uses */
	template <typename T> T &_never() { abort(); __builtin_unreachable(); }

	struct Host_genode_env : Genode::Env
	{
		alignas(16) char _ep_storage[sizeof(Entrypoint)];


		Parent        &parent() override { return _never<Parent>(); }
		Cpu_session   &cpu()    override { return _never<Cpu_session>(); }
		Local_rm      &rm()     override { return _never<Local_rm>(); }
		Pd_session    &pd()     override { return _never<Pd_session>(); }
		Ram_allocator &ram()    override { return _never<Ram_allocator>(); }
		Runtime       &runtime() override { return _never<Runtime>(); }
		Entrypoint    &ep()     override { return *(Entrypoint *)_ep_storage; }

		Cpu_session_capability cpu_session_cap() override { abort(); return { }; }
		Pd_session_capability  pd_session_cap()  override { abort(); return { }; }

		Id_space<Parent::Client> &id_space() override {
			return _never<Id_space<Parent::Client>>(); }

		Session_capability session(Parent::Service_name const &, Parent::Client::Id,
		                           Parent::Session_args const &,
		                           Affinity const &) override { abort(); return { }; }

		Session_result try_session(Parent::Service_name const &, Parent::Client::Id,
		                           Parent::Session_args const &,
		                           Affinity const &) override { abort(); return Session_error::DENIED; }

		void upgrade(Parent::Client::Id, Parent::Upgrade_args const &) override { abort(); }
		void close(Parent::Client::Id) override { abort(); }
		void exec_static_constructors() override { }
	};

	struct Host_vfs_env : Vfs::Env, Vfs::Env::User
	{
		Host_genode_env _genode_env { };

		Genode::Env &env()   override { return _genode_env; }
		Allocator   &alloc() override { return _alloc; }
		User        &user()  override { return *this; }

		void wakeup_vfs_user() override { _user_wakeups++; }

		/* not used by the plugin */
		Vfs::Root                    &root()             override { return _never<Vfs::Root>(); }
		Vfs::File_system             &fs()               override { return _never<Vfs::File_system>(); }
		Vfs::File_handles            &file_handles()     override { return _never<Vfs::File_handles>(); }
		Vfs::Dir_handles             &dir_handles()      override { return _never<Vfs::Dir_handles>(); }
		Vfs::Watch_handles           &watch_handles()    override { return _never<Vfs::Watch_handles>(); }
		Vfs::Remote_io::Deferred_wakeups &deferred_wakeups() override { return _never<Vfs::Remote_io::Deferred_wakeups>(); }
		Io                           &io()               override { return _never<Io>(); }
	};

	Host_vfs_env _vfs_env;

	/* the pipe plugin has no watchers and detaches no channels */
	struct Parent_fs_none : Vfs::Parent_fs
	{
		void notify_watchers(Span const &) override { }
		void detach_channels(Span const &) override { }
	};
}


struct Pipe_host::Fs
{
	Vfs::File_system &fs;
};


struct Pipe_host::Channel : Vfs::Read_ready_response_handler
{
	Vfs::File_channel &channel;

	unsigned long responses = 0;

	Channel(Vfs::File_channel &c) : channel(c) { channel.handler(*this); }

	void read_ready_response() override { responses++; }
};


Pipe_host::Fs *Pipe_host::create(char const *config)
{
	Node const node { Const_byte_range_ptr(config, strlen(config)) };

	static Parent_fs_none parent_fs;

	return vfs_file_system_factory()->create(_vfs_env, parent_fs, node).convert<Fs *>(
		[&] (Vfs::File_system::Factory::Instance &instance) -> Fs * {
			instance.deallocate = false;   /* freed by 'destroy' */
			return new (_alloc) Fs { instance.fs }; },
		[&] (auto) -> Fs * { return nullptr; });
}


void Pipe_host::destroy(Fs *fs)
{
	if (!fs) return;
	fs->fs.destruct();   /* as the factory's '_free' */
	Genode::destroy(_alloc, fs);
}


Pipe_host::Channel *Pipe_host::open(Fs &fs, char const *path, bool writeable)
{
	return fs.fs.open(path, { .writeable = writeable, .create = false }, _alloc)
		.convert<Channel *>(
			[&] (Vfs::File_channel &c) -> Channel * { return new (_alloc) Channel(c); },
			[&] (Vfs::Open_error)      -> Channel * { return nullptr; });
}


void Pipe_host::close(Channel &c)
{
	c.channel.destruct();
	Genode::destroy(_alloc, &c);
}


long Pipe_host::write(Channel &c, void const *src, unsigned long num_bytes)
{
	return c.channel.write({ }, Const_byte_range_ptr((char const *)src, num_bytes))
		.convert<long>(
			[&] (size_t n) { return long(n); },
			[&] (Vfs::File_channel::Write_error e) {
				return e == Vfs::File_channel::Write_error::RETRY ? RETRY : DENIED; });
}


long Pipe_host::read(Channel &c, void *dst, unsigned long num_bytes)
{
	return c.channel.read({ }, Byte_range_ptr((char *)dst, num_bytes))
		.convert<long>(
			[&] (size_t n) { return long(n); },
			[&] (Vfs::File_channel::Read_error e) {
				return e == Vfs::File_channel::Read_error::RETRY ? RETRY : DENIED; });
}


bool Pipe_host::read_ready (Channel const &c) { return c.channel.read_ready(); }
bool Pipe_host::write_ready(Channel const &c) { return c.channel.write_ready(); }

void Pipe_host::notify_read_ready(Channel &c) { c.channel.notify_read_ready(); }

unsigned long Pipe_host::read_ready_responses(Channel const &c) { return c.responses; }


long Pipe_host::stat_size(Fs &fs, char const *path)
{
	Vfs::File_system::Stat st { };
	if (fs.fs.stat(path, st) != Vfs::Stat_result::OK)
		return -1;
	return long(st.size);
}


bool          Pipe_host::is_plugin()        { return true; }
unsigned      Pipe_host::dispatch_signals() { return Shim::dispatch_signals(); }
unsigned long Pipe_host::user_wakeups()     { return _user_wakeups; }
unsigned long Pipe_host::bytes_allocated()  { return _alloc.used; }
unsigned long Pipe_host::warnings()         { return Shim::warnings; }
void          Pipe_host::verbose(bool v)    { Shim::verbose = v; }
