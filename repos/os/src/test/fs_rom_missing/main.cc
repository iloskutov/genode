/*
 * \brief  Test of fs_rom with a ROM whose file does not exist
 * \author Ivan Loskutov
 * \date   2026-12-21
 *
 * Each ROM session of fs_rom reads its file at once. Of a missing file,
 * the vfs server cannot open it: the failed open must not keep memory of
 * the File_system session of fs_rom, else fs_rom runs out of RAM after
 * some thousand sessions and blocks, with all its clients.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <base/component.h>
#include <base/log.h>
#include <base/attached_rom_dataspace.h>

namespace Test { struct Main; using namespace Genode; }


struct Test::Main
{
	enum { SESSIONS = 10000 };

	Main(Env &env)
	{
		for (unsigned i = 0; i < SESSIONS; i++) {
			Attached_rom_dataspace rom { env, "missing" };
			if (rom.size() && rom.local_addr<char const>()[0])
				error("ROM of a missing file has content");
		}
		log(unsigned(SESSIONS), " sessions of a missing file");
		log("--- test done ---");
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
