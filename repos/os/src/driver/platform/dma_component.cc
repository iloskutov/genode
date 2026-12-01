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

#include <dataspace/client.h>

#include <dma_component.h>

using Driver::Dma_component;

/*
 * Remove the buffer from the IOMMU and flush the IOTLBs
 */
void Dma_component::_unmap(Dma_buffer &buf)
{
	with_io_mmu_domain([&] (auto &domain) {
		domain.remove_range({ buf.dma_addr(), buf.phys_range.size });
		for_each_io_mmu([&] (auto &io_mmu) {
			io_mmu.iotlb_flush(domain); });
	});
}


void Dma_component::_free(Dma_buffer &buf)
{
	_unmap(buf);

	_dma_buffer_alloc.destroy(buf);
}


Genode::Attempt<Genode::Ok, Genode::Alloc_error> Dma_component::_update_iommu_costs()
{
	using Result = Attempt<Ok, Alloc_error>;

	if (!_pd._dma_remapable())
		return Ok();

	auto costs = _pd._domain.costs(_dma_address_list);
	Ram_quota const ram  { (costs.ram  > _costs.ram)  ? costs.ram-_costs.ram   : 0 };
	Cap_quota const caps { (costs.caps > _costs.caps) ? costs.caps-_costs.caps : 0 };

	return _ram_quota_guard().reserve(ram).convert<Result>(
		[&] (Ram_quota_guard::Reservation &reserved_ram) {
			return _cap_quota_guard().reserve(caps).convert<Result>(
				[&] (Cap_quota_guard::Reservation &reserved_caps) {
					reserved_ram.deallocate  = false;
					reserved_caps.deallocate = false;
					_costs = costs;
					return Ok();
				},
				[&] (Cap_quota_guard::Error) {
					return Alloc_error::OUT_OF_CAPS;
				});
		},
		[&] (Ram_quota_guard::Error) {
			return Alloc_error::OUT_OF_RAM;
		});
}


Dma::Session::Alloc_result Dma_component::alloc(size_t const size, Cache cache)
{
	auto res = _dma_buffer_alloc.create(_dma_buffers, _env_ram, size, cache,
	                                    _env.pd(), _pd._dma_address_alloc,
	                                    _dma_address_list, _pd._dma_remapable());

	return res.convert<Alloc_result>(
		[&] (auto &a) {
			return a.obj.constructed().template convert<Alloc_result>(
				[&] (auto) {
					return _update_iommu_costs().convert<Alloc_result>(
					[&] (auto) -> Alloc_result {
						auto &buf = a.obj;
						if (_pd._domain.add_range({buf.dma_addr(),
						                          buf.phys_range.size},
						                          buf.phys_range.start,
						                          buf.cap).failed()) {
							if (!_alloc_map_failed_warned)
								warning(_pd.label(), ": allocation denied, "
								        "the IOMMU failed to map ",
								        Hex(buf.phys_range.size), " bytes at ",
								        Hex(buf.dma_addr()));
							_alloc_map_failed_warned = true;

							/*
							 * The device would use an address that nothing
							 * translates, or that translates to the memory of
							 * someone else. So there is no buffer: what the
							 * backend mapped of it before it failed is removed,
							 * and the buffer is freed with its device addresses
							 * when 'a' goes out of scope, as by '_free'.
							 *
							 * A quota upgrade of the session does not cure the
							 * failure, hence 'DENIED'.
							 */
							_unmap(buf);
							return Alloc_error::DENIED;
						}
						a.deallocate = false;
						return a.obj.cap;
					},
					[&] (auto e) { return e; });
				},
				[&] (auto e) { return e; });
		},
		[&] (auto &e) { return e; });
}


void Dma_component::free(Ram_dataspace_capability ram_cap)
{
	if (!ram_cap.valid()) { return; }

	_dma_buffers.with_element({ram_cap},
		[&] (Dma_buffer &buf) { _free(buf); },
		[] () { /* ignore wrong capability argument */ });
}


Genode::addr_t Dma_component::bus_addr(Ram_dataspace_capability ram_cap)
{
	addr_t ret = 0;

	if (!ram_cap.valid())
		return ret;

	_dma_buffers.with_element({ram_cap},
		[&] (Dma_buffer &buf) { ret = buf.dma_addr(); },
		[] () { /* ignore wrong capability argument */ });

	return ret;
}


Dma_component::Pinned *Dma_component::_pinned_at(addr_t addr)
{
	Pinned *found = nullptr;
	_pinned.for_each([&] (Pinned &p) {
		if (!found && p.addr == addr)
			found = &p; });
	return found;
}


void Dma_component::_unpin_unused(Pinned &pinned)
{
	if (pinned.refs)
		return;

	_pinned_alloc.destroy(pinned);
}


Dma::Session::Import_result
Dma_component::_map(Imported &imported, Dataspace_capability ds)
{
	/*
	 * Neither a lack of device addresses nor a failure of the IOMMU is
	 * cured by a quota upgrade of the session: both deny the import.
	 */
	_pd._dma_address_alloc.alloc(imported.size, {12}, imported.address,
	                             _dma_address_list);

	if (!imported.address.constructed()) {
		if (!_import_no_address_warned)
			warning(_pd.label(), ": import denied, no device-address range "
			        "of ", Hex(imported.size), " bytes left");
		_import_no_address_warned = true;
		return Import_error::DENIED;
	}

	/* what the IOMMU charges for the session's ranges, as for 'alloc' */
	Import_result result = _update_iommu_costs().convert<Import_result>(
		[&] (Ok) -> Import_result {
			return Import { .bus_addr = imported.address->start }; },
		[&] (Alloc_error e) -> Import_result {
			switch (e) {
			case Alloc_error::OUT_OF_CAPS: return Import_error::OUT_OF_CAPS;
			case Alloc_error::DENIED:      return Import_error::DENIED;
			default:                       break;
			}
			return Import_error::OUT_OF_RAM; });

	if (result.ok() && _pd._domain.add_range({ imported.address->start,
	                                           imported.size },
	                                         imported.phys, ds).failed()) {
		if (!_import_map_failed_warned)
			warning(_pd.label(), ": import denied, the IOMMU failed to map ",
			        Hex(imported.size), " bytes at ",
			        Hex(imported.address->start));
		_import_map_failed_warned = true;

		/*
		 * The backend may have mapped a part of the range before it
		 * failed. Nothing of it may stay: the caller drops the pin, and
		 * the device addresses are handed out again.
		 */
		_unmap(imported);

		return Import_error::DENIED;
	}

	/* nothing was mapped: give the device addresses back */
	if (result.failed())
		imported.address.destruct();

	return result;
}


/*
 * Remove the range from the IOMMU, flush the IOTLBs, free the device addresses
 */
void Dma_component::_unmap(Imported &imported)
{
	if (!imported.address.constructed())
		return;

	with_io_mmu_domain([&] (auto &domain) {
		domain.remove_range({ imported.address->start, imported.size });
		for_each_io_mmu([&] (auto &io_mmu) {
			io_mmu.iotlb_flush(domain); });
	});

	imported.address.destruct();
}


void Dma_component::_release(Imported &imported)
{
	Pinned &pinned = imported.pinned;

	/*
	 * The order matters: with the last reference, the pin goes and the
	 * memory may get a new owner. The device must not reach it any more
	 * by then. So the range is unmapped and the IOTLBs are flushed first.
	 * Its device addresses are free for a new mapping only after that.
	 */
	_unmap(imported);

	_imported_alloc.destroy(imported);

	/* the last range of the dataspace is gone */
	_unpin_unused(pinned);
}


Dma::Session::Import_result
Dma_component::_import_range(Pinned &pinned, addr_t offset, size_t size,
                             Dataspace_capability ds)
{
	return _imported_alloc.create(_imported, pinned, pinned.addr + offset, size)
	                      .convert<Import_result>(
		[&] (auto &a) -> Import_result {

			/* without an IOMMU, the device uses the physical address */
			if (!_pd._dma_remapable()) {
				a.deallocate = false;
				return Import { .bus_addr = a.obj.bus_addr() };
			}

			/* a failure destroys the record, which drops its reference */
			Import_result const result = _map(a.obj, ds);
			a.deallocate = result.failed();
			return result;
		},
		[&] (Alloc_error e) -> Import_result {
			switch (e) {
			case Alloc_error::OUT_OF_CAPS: return Import_error::OUT_OF_CAPS;
			case Alloc_error::DENIED:      return Import_error::DENIED;
			default:                       break;
			}
			return Import_error::OUT_OF_RAM; });
}


Dma::Session::Import_result
Dma_component::import(Dataspace_capability ds, addr_t offset, size_t size)
{
	enum : addr_t { PAGE_MASK = 4095 };

	/* no message: the client is free to repeat the request */
	if (!_pd.dma_import())
		return Import_error::DENIED;

	/*
	 * An import is mapped into an IOMMU that the platform driver manages
	 * itself. The ranges of the kernel-managed IOMMU are mapped by core
	 * ('attach_dma'), which drops the mapping when the owner of the
	 * dataspace frees it, whereas the pin lets the memory outlive that:
	 * the device would fault on memory the session still holds.
	 */
	if (_pd._dma_remapable() && !_pd.dma_import_mappable()) {
		if (!_import_kernel_io_mmu_warned)
			warning(_pd.label(), ": import denied, the DMA of the session's "
			        "devices is remapped by the kernel-managed IOMMU");
		_import_kernel_io_mmu_warned = true;
		return Import_error::DENIED;
	}

	/*
	 * A device that is meant to be behind an IOMMU the platform driver does
	 * not have (its backend refused to drive it, or the name is wrong) uses
	 * physical addresses. That works for the session's own buffers, which
	 * the platform driver allocates where devices reach them, but not for
	 * the memory of others: it may lie beyond what the device can address.
	 */
	if (_pd.dma_io_mmu_missing()) {
		if (!_import_io_mmu_missing_warned)
			warning(_pd.label(), ": import denied, the IOMMU named by a "
			        "device of the session is not available");
		_import_io_mmu_missing_warned = true;
		return Import_error::DENIED;
	}

	if (!ds.valid() || !size || (offset & PAGE_MASK) || (size & PAGE_MASK)
	 || offset + size < offset)
		return Import_error::INVALID;

	/*
	 * Physical address and size of the dataspace, without a pin by core
	 * (core's PD interface stays as released): nothing keeps the memory
	 * from going back to core while it is imported. The owner of the
	 * dataspace must not free it before the session released the import.
	 */
	addr_t const phys = _env.pd().dma_addr(static_cap_cast<Ram_dataspace>(ds));
	if (!phys) {
		static bool warned = false;
		if (!warned)
			warning("import denied: no RAM dataspace, or the platform "
			        "driver lacks the managing-system role");
		warned = true;
		return Import_error::DENIED;
	}
	size_t const ds_size = Dataspace_client(ds).size();

	/* a further range of a dataspace the session imported already */
	if (Pinned * const pinned = _pinned_at(phys)) {
		if (offset + size > pinned->size)
			return Import_error::INVALID;

		return _import_range(*pinned, offset, size, ds);
	}

	if (offset + size > ds_size)
		return Import_error::INVALID;

	Pinned *pinned_ptr = nullptr;
	Import_result result = Import_error::OUT_OF_RAM;

	_pinned_alloc.create(_pinned, phys, ds_size).with_result(
		[&] (auto &a) {
			a.deallocate = false;
			pinned_ptr   = &a.obj;
		},
		[&] (Alloc_error e) {
			if (e == Alloc_error::OUT_OF_CAPS)
				result = Import_error::OUT_OF_CAPS;
			if (e == Alloc_error::DENIED)
				result = Import_error::DENIED;
		});

	if (!pinned_ptr)
		return result;

	result = _import_range(*pinned_ptr, offset, size, ds);

	if (result.failed())
		_unpin_unused(*pinned_ptr);

	return result;
}


void Dma_component::release(addr_t bus_addr)
{
	Imported *found = nullptr;
	_imported.for_each([&] (Imported &i) {
		if (!found && i.bus_addr() == bus_addr)
			found = &i; });

	if (found)
		_release(*found);
}


Dma_component::Dma_component(Env &env, Pd &pd, Device_model &devices,
                             Resources const &resources)
:
	Session_object<Dma::Session>(env.ep(), resources, pd.label()),
	Session_registry::Element(pd._dma_sessions, *this),
	_env(env), _pd(pd), _devices(devices)
{ }


Dma_component::~Dma_component()
{
	/* release what the client left imported, unmapped before unpinned */
	_imported.for_each([&] (Imported &i) { _release(i); });

	/* free up dma buffers */
	while (_dma_buffers.with_any_element([&] (Dma_buffer &buf) {
		_free(buf); })) ;

	_cap_quota_guard().replenish({_costs.caps});
	_ram_quota_guard().replenish({_costs.ram});
}
