/*
 * \brief  Connection to DMA service
 * \author Stefan Kalkowski
 * \date   2026-05-05
 */

/*
 * Copyright (C) 2026 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _INCLUDE__DMA_SESSION__CONNECTION_H_
#define _INCLUDE__DMA_SESSION__CONNECTION_H_

#include <base/connection.h>
#include <base/env.h>
#include <base/rpc_client.h>
#include <dma_session/dma_session.h>

namespace Dma {
	struct Buffer;
	struct Connection;
}


class Dma::Connection : public Genode::Connection<Session>,
                        public Genode::Rpc_client<Session>
{
	private:

		/* 'Buffer' accesses the '_env' member */
		friend class Buffer;

		Env &_env;

	public:

		Connection(Env &env, Label label = Label())
		:
			Genode::Connection<Session>(env, label, Ram_quota { RAM_QUOTA }, Args()),
			Rpc_client<Session>(cap()),
			_env(env)
		{ }

		Alloc_result alloc(size_t size, Cache cache) override
		{
			return retry(Ram_quota{max((size_t)4096, size)}, Cap_quota{2}, [&] () {
				return call<Rpc_alloc>(size, cache); });
		}

		void free(Ram_dataspace_capability cap) override {
			call<Rpc_free>(cap); }

		addr_t bus_addr(Ram_dataspace_capability cap) override
		{
			addr_t const result = call<Rpc_bus_addr>(cap);

			/* the platform driver may lack the 'managing_system' role */
			if (!result)
				warning("unable to obtain DMA address from platform driver");

			return result;
		}

		/**
		 * Import a range of a dataspace, upgrade the session on demand
		 *
		 * The session pays for the size of the whole dataspace when the
		 * first range of it is imported, not for the range. The size of the
		 * dataspace is not asked for: its owner may have freed it, and an
		 * RPC to a dataspace that is gone ends the calling thread. If the
		 * session lacks RAM quota, it is upgraded by the size of the range
		 * (at least 4096 bytes), several times for a small range of a large
		 * dataspace.
		 */
		Import_result import(Dataspace_capability ds, addr_t offset, size_t size) override
		{
			for (;;) {
				Import_result const result = call<Rpc_import>(ds, offset, size);

				bool const out_of_ram = result.convert<bool>(
					[&] (Import)         { return false; },
					[&] (Import_error e) { return e == Import_error::OUT_OF_RAM; });
				bool const out_of_caps = result.convert<bool>(
					[&] (Import)         { return false; },
					[&] (Import_error e) { return e == Import_error::OUT_OF_CAPS; });

				if      (out_of_ram)  upgrade_ram(max((size_t)4096, size));
				else if (out_of_caps) upgrade_caps(2);
				else                  return result;
			}
		}

		void release(addr_t bus_addr) override { call<Rpc_release>(bus_addr); }
};

#endif /* _INCLUDE__PLATFORM_SESSION__CONNECTION_H_ */
