/*
 * \brief  Platform driver with an IOMMU made of software, for tests
 * \author Ivan Loskutov
 * \date   2026-10-13
 *
 * The generic platform driver plus an IOMMU backend for the device type
 * "test_iommu". The backend has no hardware. It keeps the ranges mapped
 * into its one domain in a list and logs each call in one line, which the
 * run script 'dma_import_iommu.run' evaluates.
 *
 * A range of exactly 3 pages is refused after its first page got inserted,
 * as a backend does that runs out of table memory on the way. The caller
 * has to remove such a range.
 */

/*
 * Copyright (C) 2026 Ivan Loskutov <ivan.loskutov@gmail.com>
 *
 * This file is distributed under the terms of the GNU Affero General Public
 * License version 3.
 */

#include <base/component.h>
#include <common.h>

namespace Driver {
	class  Test_io_mmu;
	class  Test_io_mmu_factory;
	struct Main;
}


class Driver::Test_io_mmu : public Io_mmu
{
	private:

		enum : size_t { PAGE = 4096, REFUSED_SIZE = 3*PAGE };

		/*
		 * A range the domain was told to map
		 *
		 * 'inserted' is the part that is in place: all of it, or less if
		 * the range was refused.
		 */
		struct Mapping : Registry<Mapping>::Element
		{
			Range const range;
			Range const inserted;

			Mapping(Registry<Mapping> &registry, Range const &range,
			        Range const &inserted)
			:
				Registry<Mapping>::Element(registry, *this),
				range(range), inserted(inserted)
			{ }

			bool overlaps(Range const &other) const
			{
				return other.start < inserted.start + inserted.size
				    && inserted.start < other.start + other.size;
			}

			bool equals(Range const &other) const
			{
				return other.start == range.start && other.size == range.size;
			}
		};

		struct Domain : Io_mmu::Domain
		{
			Allocator        &_alloc;
			Registry<Mapping> _mappings { };

			Domain(Allocator &alloc) : _alloc(alloc) { }

			Result add_range(Range const &range, addr_t const phys,
			                 Dataspace_capability const) override
			{
				log("iommu: add_range iova=", Hex(range.start),
				    " size=", Hex(range.size), " phys=", Hex(phys));

				bool overlap = false;
				_mappings.for_each([&] (Mapping const &m) {
					if (m.overlaps(range)) overlap = true; });

				/*
				 * A refused range is kept with the part that got inserted,
				 * so the caller's 'remove_range' for it is known as such.
				 */
				if (overlap) {
					error("iommu: overlap of add_range iova=", Hex(range.start),
					      " size=", Hex(range.size), " with a mapped range");
					new (_alloc) Mapping(_mappings, range, Range { range.start, 0 });
					return Error::INVALID_RANGE;
				}

				if (range.size == REFUSED_SIZE) {
					log("iommu: partial iova=", Hex(range.start),
					    " size=", Hex(range.size), " inserted=", Hex((size_t)PAGE));
					new (_alloc) Mapping(_mappings, range, Range { range.start, PAGE });
					return Error::OUT_OF_RAM;
				}

				new (_alloc) Mapping(_mappings, range, range);
				return Ok();
			}

			void remove_range(Range const &range) override
			{
				log("iommu: remove_range iova=", Hex(range.start),
				    " size=", Hex(range.size));

				bool found = false;
				_mappings.for_each([&] (Mapping &m) {
					if (found || !m.equals(range))
						return;
					found = true;
					destroy(_alloc, &m);
				});

				if (!found)
					error("iommu: overlap, remove_range iova=", Hex(range.start),
					      " size=", Hex(range.size), " is not a mapped range");
			}
		};

		Domain _domain;

	public:

		Test_io_mmu(Allocator &alloc, Io_mmu_devices &io_mmu_devices,
		            Device_name const &name)
		:
			Io_mmu(io_mmu_devices, name), _domain(alloc)
		{ }

		/* all sessions share the one domain */
		Io_mmu::Domain & create_domain() override { return _domain; }

		void destroy_domain(Io_mmu::Domain &) override { }

		void enregister(Device const &, Io_mmu::Domain &) override {
			log("iommu: enregister"); }

		void deregister(Device const &, Io_mmu::Domain &) override {
			log("iommu: deregister"); }

		void iotlb_flush(Io_mmu::Domain &) override { log("iommu: flush"); }
};


class Driver::Test_io_mmu_factory : public Io_mmu_factory
{
	public:

		Test_io_mmu_factory(Registry<Io_mmu_factory> &registry)
		:
			Io_mmu_factory(registry, Device::Type { "test_iommu" })
		{ }

		void create(Allocator &alloc, Io_mmu_devices &io_mmu_devices,
		            Device const &device, Device_model &) override
		{
			new (alloc) Test_io_mmu(alloc, io_mmu_devices, device.name());
		}
};


struct Driver::Main
{
	Env                   &_env;
	Attached_rom_dataspace _config_rom     { _env, "config"        };
	Common                 _common         { _env, _config_rom     };
	Signal_handler<Main>   _config_handler { _env.ep(), *this,
	                                         &Main::_handle_config };

	Test_io_mmu_factory _io_mmu_factory { _common.devices()._io_mmu_factories };

	void _handle_config();

	Main(Genode::Env &env) : _env(env)
	{
		_config_rom.sigh(_config_handler);
		_handle_config();

		/* creates the IOMMU of each "test_iommu" device of the devices ROM */
		_common.devices().finalize_devices_preparation();
		_common.announce_service();
	}
};


void Driver::Main::_handle_config()
{
	_config_rom.update();
	_common.handle_config(_config_rom.node());
}


void Component::construct(Genode::Env &env) {
	static Driver::Main main(env); }
