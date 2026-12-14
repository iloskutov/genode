/*
 * \brief  Test for closing a VFS-server session with a written file open
 * \author Ivan Loskutov
 * \date   2026-12-14
 *
 * The session's client writes a file and ends the session with the file
 * still open, as a client does that is killed. Above an 'fs' plugin, the
 * server has to finish the file's sync before the file goes. Each round
 * opens a new session, which a crashed server would never answer, and
 * checks the file of the round before.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <base/component.h>
#include <base/heap.h>
#include <base/allocator_avl.h>
#include <file_system_session/connection.h>
#include <util/reconstructible.h>

namespace Test {
	using namespace Genode;
	struct Main;
}


struct Test::Main
{
	Env &_env;

	Heap          _heap { _env.ram(), _env.rm() };
	Allocator_avl _avl  { &_heap };

	Constructible<File_system::Connection> _fs { };

	Signal_handler<Main> _ack_handler { _env.ep(), *this, &Main::_handle_ack };

	static constexpr unsigned ROUNDS = 3;

	unsigned _round = 0;

	using Name = String<32>;

	static Name _name(unsigned round) { return { "lock-", round }; }

	static constexpr char const content[] = "1234";

	static constexpr size_t CONTENT_LEN = sizeof(content) - 1;

	void _check_previous()
	{
		if (_round == 0)
			return;

		String<File_system::MAX_PATH_LEN> const path { "/", _name(_round - 1) };

		File_system::Node_handle node = _fs->node(path.string());

		size_t const size = _fs->status(node).size;
		_fs->close(node);

		if (size != CONTENT_LEN) {
			error("file of round ", _round - 1, " has ", size, " bytes");
			_env.parent().exit(-1);
			return;
		}
		log("file of round ", _round - 1, " kept");
	}

	void _start_round()
	{
		_fs.construct(_env, _avl, "/", true);
		_fs->sigh(_ack_handler);

		_check_previous();

		if (_round == ROUNDS) {
			log("--- test complete ---");
			_env.parent().exit(0);
			return;
		}

		File_system::Dir_handle dir = _fs->dir("/", false);
		File_system::File_handle file =
			_fs->file(dir, _name(_round).string(), File_system::WRITE_ONLY, true);

		File_system::Session::Tx::Source &tx = *_fs->tx();

		File_system::Packet_descriptor packet(tx.alloc_packet(CONTENT_LEN),
			file, File_system::Packet_descriptor::WRITE, CONTENT_LEN, 0);

		memcpy(tx.packet_content(packet), content, CONTENT_LEN);
		tx.submit_packet(packet);
	}

	void _handle_ack()
	{
		File_system::Session::Tx::Source &tx = *_fs->tx();

		if (!tx.ack_avail())
			return;

		tx.release_packet(tx.get_acked_packet());

		/* end the session with the file and its directory still open */
		log("round ", _round, ": session closed with the file open");
		_fs.destruct();
		_round++;
		_start_round();
	}

	Main(Env &env) : _env(env) { _start_round(); }
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
