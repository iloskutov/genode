/*
 * \brief  DMA session interface
 * \author Stefan Kalkowski
 * \date   2026-05-05
 */

/*
 * Copyright (C) 2026 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _INCLUDE__DMA_SESSION__DMA_SESSION_H_
#define _INCLUDE__DMA_SESSION__DMA_SESSION_H_

#include <base/rpc_args.h>
#include <base/cache.h>
#include <base/ram_allocator.h>
#include <session/session.h>
#include <util/attempt.h>

namespace Dma {

	using namespace Genode;

	struct Session;
}


struct Dma::Session : Genode::Session
{
	/**
	 * \noapi
	 */
	static const char *service_name() { return "Dma"; }

	static constexpr unsigned RAM_QUOTA = 84*1024;
	static constexpr unsigned CAP_QUOTA = 18;

	virtual ~Session() { }

	using Alloc_result = Attempt<Ram_dataspace_capability, Alloc_error>;

	/**
	  * Allocate memory suitable for DMA
	  */
	virtual Alloc_result alloc(size_t, Cache) = 0;

	/**
	 * Free previously allocated DMA memory
	 */
	virtual void free(Ram_dataspace_capability) = 0;

	/**
	 * Return the bus address of the previously allocated DMA memory
	 */
	virtual addr_t bus_addr(Ram_dataspace_capability) = 0;

	struct Import { addr_t bus_addr; };

	enum class Import_error { DENIED, INVALID, OUT_OF_RAM, OUT_OF_CAPS };

	using Import_result = Attempt<Import, Import_error>;

	/**
	 * Make a range of a dataspace reachable by the session's devices
	 *
	 * \param offset  start of the range within the dataspace, page-aligned
	 * \param size    size of the range, page-aligned, not 0
	 *
	 * In contrast to 'alloc', the memory is not the platform driver's: the
	 * dataspace may belong to any component. It stays reachable by the
	 * device until 'release', even if its owner frees it meanwhile.
	 * Granted by the session's policy only ('dma_import').
	 *
	 * The session pays for the size of the whole dataspace, once: from the
	 * import of the first range of a dataspace until the release of its
	 * last range, however many ranges are imported.
	 *
	 * The returned address is the one the device has to use. Without an
	 * IOMMU, it is the physical address of the range. If the DMA of the
	 * session's devices is remapped by an IOMMU that the platform driver
	 * manages itself, the range is mapped into the IOMMU and the address
	 * is the one of the mapping: each import gets a device-address range
	 * of its own, also two imports of the same range.
	 *
	 * Refused with 'DENIED' if the DMA of the session's devices is remapped
	 * by the IOMMU managed by the kernel, if no device-address range of
	 * the size is left, or if the IOMMU fails to map the range. A quota
	 * upgrade does not help in these cases.
	 */
	virtual Import_result import(Dataspace_capability, addr_t offset, size_t size) = 0;

	/**
	 * Release an import by the bus address returned by 'import'
	 *
	 * A mapping of the import in the IOMMU is removed before the memory
	 * may get a new owner.
	 */
	virtual void release(addr_t bus_addr) = 0;


	/*********************
	 ** RPC declaration **
	 *********************/

	GENODE_RPC(Rpc_alloc, Alloc_result, alloc, size_t, Cache);
	GENODE_RPC(Rpc_free, void, free, Ram_dataspace_capability);
	GENODE_RPC(Rpc_bus_addr, addr_t, bus_addr, Ram_dataspace_capability);

	GENODE_RPC(Rpc_import, Import_result, import, Dataspace_capability, addr_t, size_t);
	GENODE_RPC(Rpc_release, void, release, addr_t);

	GENODE_RPC_INTERFACE(Rpc_alloc, Rpc_free, Rpc_bus_addr, Rpc_import,
	                     Rpc_release);
};

#endif /* _INCLUDE__DMA_SESSION__DMA_SESSION_H_ */

