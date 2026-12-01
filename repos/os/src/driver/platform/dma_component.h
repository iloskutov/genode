/*
 * \brief  Platform driver - dma session component
 * \author Stefan Kalkowski
 * \date   2026-05-05
 */

/*
 * Copyright (C) 2026 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _SRC__DRIVER__PLATFORM__DMA_COMPONENT_H_
#define _SRC__DRIVER__PLATFORM__DMA_COMPONENT_H_

#include <base/env.h>
#include <base/heap.h>
#include <base/quota_guard.h>
#include <base/registry.h>
#include <base/session_object.h>
#include <dma_session/dma_session.h>

#include <device.h>
#include <dma_buffer.h>
#include <io_mmu.h>
#include <pd.h>

namespace Driver {
	class Dma_component;
	template <typename> class Root;
}


class Driver::Dma_component
:
	public  Session_object<Dma::Session>,
	private Registry<Driver::Dma_component>::Element
{
	private:

		friend class Root<Dma_component>;

		Env          &_env;
		Pd           &_pd;
		Device_model &_devices;

		Accounted_ram_allocator _env_ram { _env.ram(), _ram_quota_guard(),
		                                   _cap_quota_guard()  };

		Heap _md_alloc { _env_ram, _env.rm() };

		Memory::Constrained_obj_allocator<Dma_buffer>
			_dma_buffer_alloc { _md_alloc };

		Dma_address_list _dma_address_list { };

		Dictionary<Dma_buffer, Dma_buffer_name> _dma_buffers {};

		Cost _costs { 0, 0 };

		Attempt<Ok, Alloc_error> _update_iommu_costs();

		void _unmap(Dma_buffer &buf);

		void _free(Dma_buffer &buf);

		/*
		 * Foreign dataspaces imported by the session, one record per
		 * dataspace however many ranges of it are imported, keyed by its
		 * physical address (not pinned by core, see '_map')
		 */
		struct Pinned : Registry<Pinned>::Element
		{
			addr_t const addr;      /* physical */
			size_t const size;      /* of the dataspace */
			unsigned     refs = 0;  /* imported ranges */

			Pinned(Registry<Pinned> &registry, addr_t addr, size_t size)
			:
				Registry<Pinned>::Element(registry, *this), addr(addr), size(size)
			{ }
		};

		/*
		 * Imported ranges
		 *
		 * If the DMA of the session's devices is remapped by an IOMMU, each
		 * import has a device-address range of its own ('address'), which
		 * is mapped to the physical range in the session's IOMMU domain.
		 */
		struct Imported : Registry<Imported>::Element
		{
			Pinned      &pinned;
			addr_t const phys;
			size_t const size;

			Constructible<Dma_address> address { };

			/* returned to the client */
			addr_t bus_addr() const {
				return address.constructed() ? address->start : phys; }

			Imported(Registry<Imported> &registry, Pinned &pinned,
			         addr_t phys, size_t size)
			:
				Registry<Imported>::Element(registry, *this),
				pinned(pinned), phys(phys), size(size)
			{ pinned.refs++; }

			~Imported() { pinned.refs--; }
		};

		Registry<Pinned>   _pinned   { };
		Registry<Imported> _imported { };

		Memory::Constrained_obj_allocator<Pinned>   _pinned_alloc   { _md_alloc };
		Memory::Constrained_obj_allocator<Imported> _imported_alloc { _md_alloc };

		/* cause of a denied allocation, said once per session */
		bool _alloc_map_failed_warned = false;

		/* causes of denied imports, each said once per session */
		bool _import_kernel_io_mmu_warned = false;
		bool _import_io_mmu_missing_warned = false;
		bool _import_no_address_warned    = false;
		bool _import_map_failed_warned    = false;

		Pinned *_pinned_at(addr_t);

		Import_result _import_range(Pinned &, addr_t offset, size_t size,
		                            Dataspace_capability);

		Import_result _map(Imported &, Dataspace_capability);

		void _unmap(Imported &);

		void _unpin_unused(Pinned &);

		void _release(Imported &);

		/*
		 * Noncopyable
		 */
		Dma_component(Session_component const &);
		Dma_component &operator = (Session_component const &);

	public:

		using Session_registry = Registry<Dma_component>;

		Dma_component(Env &env, Pd &pd, Device_model &devices,
		              Resources const &resources);

		~Dma_component();

		void with_io_mmu_domain(auto const &fn) {
			_pd.with_io_mmu_domain(fn); }

		void for_each_io_mmu(auto const &fn) {
			_pd.for_each_io_mmu(fn); }


		/*****************
		 ** Session API **
		 *****************/

		Alloc_result alloc(size_t, Cache) override;
		void free(Ram_dataspace_capability ram_cap) override;
		addr_t bus_addr(Ram_dataspace_capability) override;
		Import_result import(Dataspace_capability, addr_t, size_t) override;
		void release(addr_t) override;
};

#endif /* _SRC__DRIVER__PLATFORM__DMA_COMPONENT_H_ */
