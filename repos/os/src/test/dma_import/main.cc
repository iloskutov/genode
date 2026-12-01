/*
 * \brief  Test of importing foreign dataspaces into a Dma session
 * \author Ivan Loskutov
 * \date   2026-10-13
 *
 * Started twice: once with a policy that allows imports, once without
 * (config attribute 'expect_denied'). With the config attribute 'remapped',
 * the session has a device behind an IOMMU of the platform driver, with
 * 'io_mmu_missing' a device that names an IOMMU the platform driver does
 * not have, see 'run/dma_import_iommu.run'.
 */

/*
 * Copyright (C) 2026 Ivan Loskutov <ivan.loskutov@gmail.com>
 *
 * This file is distributed under the terms of the GNU Affero General Public
 * License version 3.
 */

#include <base/component.h>
#include <base/log.h>
#include <base/attached_rom_dataspace.h>
#include <base/attached_ram_dataspace.h>
#include <dma_session/connection.h>
#include <platform_session/device.h>
#include <util/reconstructible.h>

namespace Test {

	using namespace Genode;

	using Import        = Dma::Session::Import;
	using Import_error  = Dma::Session::Import_error;
	using Import_result = Dma::Session::Import_result;

	struct Main;
}


struct Test::Main
{
	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	bool const _expect_denied = _config.node().attribute_value("expect_denied", false);
	bool const _remapped      = _config.node().attribute_value("remapped",      false);
	bool const _io_mmu_missing = _config.node().attribute_value("io_mmu_missing", false);

	unsigned _failed = 0;

	void _expect(char const *name, bool condition)
	{
		if (condition) {
			log("ok: ", name);
			return;
		}
		error("check failed: ", name);
		_failed++;
	}

	static bool _is(Import_result const &r, Import_error e)
	{
		return r.convert<bool>([&] (Import) { return false; },
		                       [&] (Import_error err) { return err == e; });
	}

	static addr_t _addr(Import_result const &r)
	{
		return r.convert<addr_t>([&] (Import i) { return i.bus_addr; },
		                         [&] (Import_error) { return 0UL; });
	}

	enum { PAGE = 4096, DS_SIZE = 16*PAGE };

	/* memory of this component, foreign to the platform driver */
	Attached_ram_dataspace _ds { _env.ram(), _env.rm(), DS_SIZE };

	Constructible<Dma::Connection> _dma { };

	void denied()
	{
		_expect("denied: import refused without policy",
		        _is(_dma->import(_ds.cap(), 0, DS_SIZE), Import_error::DENIED));
	}

	/*
	 * The session's device names an IOMMU that the platform driver does
	 * not have. The device addresses of such a session are physical ones,
	 * which is not what the device was meant to get: a buffer of another
	 * component may lie where the device cannot address it. So imports
	 * are refused, twice here (the platform driver says why once).
	 */
	void io_mmu_missing()
	{
		for (unsigned i = 0; i < 2; i++) {
			Import_result const result = _dma->import(_ds.cap(), 0, DS_SIZE);

			if (addr_t const addr = _addr(result)) {
				log("io_mmu missing: import returned the address ", Hex(addr));
				_dma->release(addr);
			}
			_expect("io_mmu missing: import refused",
			        _is(result, Import_error::DENIED));
		}
	}

	void granted()
	{
		addr_t const whole = _addr(_dma->import(_ds.cap(), 0, DS_SIZE));
		_expect("import: address returned", whole != 0);

		addr_t const part = _addr(_dma->import(_ds.cap(), 4*PAGE, 2*PAGE));
		_expect("import: a range starts at its offset", part == whole + 4*PAGE);

		_dma->release(part);
		_dma->release(whole);

		/* bad ranges */
		_expect("bad_range: size 0",
		        _is(_dma->import(_ds.cap(), 0, 0), Import_error::INVALID));
		_expect("bad_range: offset not page-aligned",
		        _is(_dma->import(_ds.cap(), 100, PAGE), Import_error::INVALID));
		_expect("bad_range: size not page-aligned",
		        _is(_dma->import(_ds.cap(), 0, PAGE + 1), Import_error::INVALID));
		_expect("bad_range: beyond the dataspace",
		        _is(_dma->import(_ds.cap(), 15*PAGE, 2*PAGE), Import_error::INVALID));
		_expect("bad_range: offset + size overflows",
		        _is(_dma->import(_ds.cap(), ~0UL & ~(addr_t)(PAGE - 1), 2*PAGE),
		            Import_error::INVALID));
		_expect("bad_range: invalid capability",
		        _is(_dma->import(Dataspace_capability(), 0, PAGE), Import_error::INVALID));

		/* release of something that was not imported is ignored */
		{
			addr_t const held   = _addr(_dma->import(_ds.cap(), 0, DS_SIZE));
			size_t const before = _ram_quota();

			_dma->release(0x1000);         /* never handed out */
			_dma->release(held + PAGE);    /* inside an import, not its address */
			_dma->release(0);

			addr_t const second = _addr(_dma->import(_ds.cap(), 2*PAGE, PAGE));
			_expect("ignored_release: session keeps working",
			        held != 0 && second == held + 2*PAGE);
			_dma->release(second);
			_dma->release(second);         /* twice */
			_dma->release(held);
			_dma->release(held);

			addr_t const third = _addr(_dma->import(_ds.cap(), 0, DS_SIZE));
			_expect("ignored_release: import after double release", third == held);
			_dma->release(third);

			_expect("ignored_release: no quota taken from the client",
			        _ram_quota() == before);
		}

		/* closing the session releases what is still imported */
		addr_t const kept = _addr(_dma->import(_ds.cap(), 0, DS_SIZE));
		_expect("session_close: imported", kept != 0);
		_dma.destruct();
		_dma.construct(_env);
		addr_t const again = _addr(_dma->import(_ds.cap(), 0, DS_SIZE));
		_expect("session_close: import works in a new session", again == kept);
		_dma->release(again);

		bad_range_undone();
		many_ranges();
		release_effective();
		session_close_effective();
		against_allocated_buffer();
	}

	/*
	 * Without an effective release, 'ROUNDS' imports of 'SMALL_SIZE' (12.8 MiB)
	 * exceed the quota of this client (4 MiB) and of the platform driver
	 * (8 MiB). A leak shows up as quota upgrades, which drain this component:
	 * the loops give up once 'LEAK_LIMIT' is gone instead of running dry.
	 */
	enum { ROUNDS = 200, SMALL_SIZE = 16*PAGE, LEAK_LIMIT = 16*SMALL_SIZE };

	Attached_ram_dataspace _small { _env.ram(), _env.rm(), SMALL_SIZE };

	/* shrinks with each quota upgrade of a session, grows back at its close */
	size_t _ram_quota() { return _env.pd().stats().ram.limit.value; }

	void release_effective()
	{
		/* let the session get the quota for one import */
		_dma->release(_addr(_dma->import(_small.cap(), 0, SMALL_SIZE)));

		size_t const before = _ram_quota();

		unsigned ok = 0;
		for (unsigned i = 0; i < ROUNDS; i++) {
			if (_ram_quota() + LEAK_LIMIT < before)
				break;
			addr_t const a = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));
			if (a) ok++;
			_dma->release(a);
		}
		_expect("release: all rounds of import and release succeed", ok == ROUNDS);
		_expect("release: no quota taken from the client", _ram_quota() == before);
	}

	/*
	 * A range beyond the dataspace is detected only after core pinned the
	 * dataspace, as the platform driver learns the size by the pin. A pin
	 * that is not undone stays with the platform driver, 'ROUNDS' of them
	 * exceed its quota like the leaks above.
	 */
	void bad_range_undone()
	{
		/* 'held': the same with the dataspace imported by the session */
		for (unsigned held = 0; held < 2; held++) {

			addr_t const whole = held ? _addr(_dma->import(_ds.cap(), 0, DS_SIZE)) : 0;

			size_t const before = _ram_quota();

			unsigned invalid = 0;
			for (unsigned i = 0; i < ROUNDS; i++) {
				if (_ram_quota() + LEAK_LIMIT < before)
					break;
				if (_is(_dma->import(_ds.cap(), 15*PAGE, 2*PAGE), Import_error::INVALID))
					invalid++;
			}
			_expect(held ? "bad_range: all rounds refused, dataspace imported"
			             : "bad_range: all rounds refused",
			        invalid == ROUNDS);
			_expect("bad_range: no quota taken from the client",
			        _ram_quota() == before);

			if (held) {
				_expect("bad_range: the import is still in place",
				        whole && _addr(_dma->import(_ds.cap(), PAGE, PAGE)) == whole + PAGE);
				_dma->release(whole + PAGE);
				_dma->release(whole);
			}
		}
	}

	/*
	 * A session pays for an imported dataspace once, however many ranges
	 * of it are imported, and gets the quota back with the release of the
	 * last range.
	 *
	 * The client sees the session's quota only by the upgrades it has to
	 * pay: 'Dma::Connection::import' upgrades by the size of the requested
	 * range when the session runs out of quota, until the import succeeds.
	 */
	enum { BIG_PAGES = 64, BIG_SIZE = BIG_PAGES*PAGE };

	Attached_ram_dataspace _big  { _env.ram(), _env.rm(), BIG_SIZE },
	                       _big2 { _env.ram(), _env.rm(), BIG_SIZE },
	                       _big3 { _env.ram(), _env.rm(), BIG_SIZE };

	void many_ranges()
	{
		/* a session without imports and without quota left from upgrades */
		_dma.destruct();
		_dma.construct(_env);

		size_t const before = _ram_quota();

		/* all single-page ranges of the dataspace, held at once */
		addr_t   addr[BIG_PAGES] { };
		unsigned ok = 0;
		for (unsigned i = 0; i < BIG_PAGES; i++) {

			/* paying per range would drain this component: give up */
			if (_ram_quota() + 4*BIG_SIZE < before)
				break;

			addr[i] = _addr(_dma->import(_big.cap(), i*PAGE, PAGE));
			if (addr[i] && addr[i] == addr[0] + i*PAGE)
				ok++;
		}
		_expect("many_ranges: each range imported at its offset", ok == BIG_PAGES);

		/*
		 * Tolerance: the quota a new session comes with (84 KiB) is
		 * smaller than the dataspace, the rest comes by page-sized upgrades
		 * of the first import, so the client pays more than half of
		 * 'BIG_SIZE'. The session's meta data (one record per import)
		 * needs some more. Paying per range would cost 64 times 'BIG_SIZE'.
		 */
		size_t const cost = before - _ram_quota();
		log("many_ranges: ", ok, " ranges of a ", (size_t)BIG_SIZE, "-byte "
		    "dataspace cost the client ", cost, " bytes");
		_expect("many_ranges: the client pays for the dataspace once",
		        cost >= BIG_SIZE/2 && cost <= 2*BIG_SIZE);

		/* release the range first that was imported first */
		_dma->release(addr[0]);
		_expect("many_ranges: import after the release of the first range",
		        _addr(_dma->import(_big.cap(), 0,      PAGE)) == addr[0] &&
		        _addr(_dma->import(_big.cap(), 5*PAGE, PAGE)) == addr[5]);
		_dma->release(addr[5]);   /* one of the two imports of this range */
		_dma->release(addr[0]);

		/* all but the last, and the first some more times, to be ignored */
		for (unsigned i = 1; i < BIG_PAGES - 1; i++)
			_dma->release(addr[i]);
		for (unsigned i = 0; i < BIG_PAGES; i++)
			_dma->release(addr[0]);

		_expect("many_ranges: no quota moved by releases", before - _ram_quota() == cost);

		/*
		 * One range is left, so the session still pays for the dataspace:
		 * a second dataspace of the same size needs an upgrade.
		 */
		size_t const one_left = _ram_quota();
		addr_t const second   = _addr(_dma->import(_big2.cap(), 0, BIG_SIZE));
		_expect("many_ranges: quota held while one range is left",
		        second && _ram_quota() + BIG_SIZE <= one_left);

		_expect("many_ranges: the last range is still in place",
		        _addr(_dma->import(_big.cap(), 7*PAGE, PAGE)) == addr[7]);
		_dma->release(addr[7]);

		/*
		 * With the last range released, the quota of the first dataspace
		 * is back in the session: a third dataspace needs no upgrade.
		 */
		size_t const none_left_before = _ram_quota();
		_dma->release(addr[BIG_PAGES - 1]);
		addr_t const third = _addr(_dma->import(_big3.cap(), 0, BIG_SIZE));
		_expect("many_ranges: quota back after the last release",
		        third && _ram_quota() == none_left_before);

		_dma->release(third);
		_dma->release(second);

		addr_t const again = _addr(_dma->import(_big.cap(), 0, BIG_SIZE));
		_expect("many_ranges: import of the whole dataspace afterwards",
		        again && again == addr[0]);
		_dma->release(again);
	}

	void session_close_effective()
	{
		/* one round, which leaves the session open as each round does */
		_dma.destruct();
		_dma.construct(_env);
		_addr(_dma->import(_small.cap(), 0, SMALL_SIZE));

		size_t const before = _ram_quota();

		unsigned ok = 0;
		for (unsigned i = 0; i < ROUNDS; i++) {
			if (_ram_quota() + LEAK_LIMIT < before)
				break;
			_dma.destruct();
			_dma.construct(_env);
			addr_t const whole = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));
			addr_t const part  = _addr(_dma->import(_small.cap(), PAGE, PAGE));
			if (whole && part == whole + PAGE) ok++;
			/* no release: closing the session has to do it */
		}
		_expect("session_close: all rounds of open, import, close succeed",
		        ok == ROUNDS);
		_expect("session_close: no quota taken from the client",
		        _ram_quota() == before);

		/* start over with a session without imports */
		_dma.destruct();
		_dma.construct(_env);
	}

	void against_allocated_buffer()
	{
		/* independent source of the bus address: the session's own buffer */
		_dma->alloc(4*PAGE, CACHED).with_result(
			[&] (Ram_dataspace_capability cap) {
				addr_t const bus = _dma->bus_addr(cap);
				_expect("alloc: bus address known", bus != 0);

				addr_t const imp = _addr(_dma->import(cap, 0, 4*PAGE));
				_expect("import: address equals bus_addr of the buffer", imp == bus);

				addr_t const imp2 = _addr(_dma->import(cap, 2*PAGE, PAGE));
				_expect("import: range address is bus_addr + offset",
				        imp2 == bus + 2*PAGE);

				/* releasing the buffer's own address must not hurt it */
				_dma->release(bus);
				_expect("release of a buffer address: buffer still known",
				        _dma->bus_addr(cap) == bus);

				_dma->release(imp2);
				_dma->release(imp);
				_dma->free(cap);

				/* the connection warns about the address 0, as intended */
				_expect("free after import and release works",
				        _dma->bus_addr(cap) == 0);
			},
			[&] (Alloc_error) { _expect("alloc: buffer", false); });
	}

	/*
	 * Imports of a session whose device is behind an IOMMU that the
	 * platform driver manages
	 *
	 * The import is mapped into the IOMMU and the client gets the address
	 * of the mapping, not the physical one. What the IOMMU is told (the
	 * physical address of a mapping, the unmapping at the release) is
	 * visible in the log of the platform driver only, which the run script
	 * checks.
	 */
	Constructible<Platform::Connection> _platform { };
	Constructible<Platform::Device>     _device   { };

	static bool _device_addr(addr_t addr)
	{
		return addr && !(addr & (PAGE - 1)) && addr < (1UL << 32);
	}

	static bool _disjunct(addr_t a, size_t a_size, addr_t b, size_t b_size)
	{
		return a + a_size <= b || b + b_size <= a;
	}

	void remapped()
	{
		/* acquiring the device attaches it to the IOMMU domain of the session */
		_platform.construct(_env);
		_device.construct(*_platform);

		addr_t const whole = _addr(_dma->import(_ds.cap(),    0, DS_SIZE));
		addr_t const other = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));
		addr_t const twice = _addr(_dma->import(_ds.cap(),    0, DS_SIZE));

		_expect("remapped: device address returned",
		        _device_addr(whole) && _device_addr(other) && _device_addr(twice));
		_expect("remapped: dataspaces get device ranges of their own",
		        _disjunct(whole, DS_SIZE, other, SMALL_SIZE));
		_expect("remapped: each import gets a device range of its own",
		        _disjunct(whole, DS_SIZE, twice, DS_SIZE) &&
		        _disjunct(other, SMALL_SIZE, twice, DS_SIZE));

		_dma->release(twice);
		_dma->release(other);
		_dma->release(whole);

		/*
		 * The run script compares the physical addresses of these two
		 * mappings: the only import of 2 pages of the test, and the mapping
		 * made right before it.
		 */
		{
			addr_t const all  = _addr(_dma->import(_ds.cap(), 0,      DS_SIZE));
			addr_t const part = _addr(_dma->import(_ds.cap(), 4*PAGE, 2*PAGE));

			_expect("remapped: a range gets a device range of its own",
			        _device_addr(all) && _device_addr(part) &&
			        _disjunct(all, DS_SIZE, part, 2*PAGE));

			/* released twice, and by an address that is not an import's */
			_dma->release(part);
			_dma->release(part);
			_dma->release(all + PAGE);
			_dma->release(0);
			_dma->release(all);
			_dma->release(all);
		}

		/* a refused import leaves no mapping behind */
		_expect("remapped: bad range refused",
		        _is(_dma->import(_ds.cap(), 15*PAGE, 2*PAGE),
		            Import_error::INVALID) &&
		        _is(_dma->import(_ds.cap(), 100, PAGE), Import_error::INVALID));

		remapped_map_failure();
		remapped_alloc_failure();
		remapped_release_effective();
		remapped_session_close_effective();
		remapped_allocated_buffer();

		/* the run script expects all mappings to be gone at the end */
		_dma.destruct();
		_device.destruct();
		_platform.destruct();
	}

	/*
	 * The IOMMU of the test refuses a range of 'REFUSED_SIZE' after it
	 * inserted the first page of it. The failed import has to leave nothing
	 * behind: no device addresses taken, no pin (as with the leaks above,
	 * 'ROUNDS' pins of the dataspace exceed the quota of the platform
	 * driver), no quota of the session. That the inserted page is removed
	 * from the IOMMU is checked by the run script.
	 */
	enum { REFUSED_SIZE = 3*PAGE };

	void remapped_map_failure()
	{
		/* the device address the next import gets */
		addr_t const free_addr = _addr(_dma->import(_ds.cap(), 0, PAGE));
		_dma->release(free_addr);

		/* 'held': the same with the dataspace imported by the session */
		for (unsigned held = 0; held < 2; held++) {

			addr_t const whole = held ? _addr(_dma->import(_small.cap(), 0, SMALL_SIZE)) : 0;
			addr_t const next  = _addr(_dma->import(_small.cap(), 0, PAGE));
			_dma->release(next);

			size_t const before = _ram_quota();

			unsigned denied = 0;
			for (unsigned i = 0; i < ROUNDS; i++) {
				if (_ram_quota() + LEAK_LIMIT < before)
					break;
				if (_is(_dma->import(_small.cap(), PAGE, REFUSED_SIZE), Import_error::DENIED))
					denied++;
			}
			_expect(held ? "remapped map failure: all rounds denied, dataspace imported"
			             : "remapped map failure: all rounds denied",
			        denied == ROUNDS);
			_expect("remapped map failure: no quota taken from the client",
			        _ram_quota() == before);

			addr_t const after = _addr(_dma->import(_small.cap(), 0, PAGE));
			_expect("remapped map failure: the device addresses are free again",
			        _device_addr(next) && after == next);
			_dma->release(after);

			if (held) {
				_expect("remapped map failure: the import is still in place",
				        _device_addr(whole) && _disjunct(whole, SMALL_SIZE, next, PAGE));
				_dma->release(whole);
			}
		}

		addr_t const again = _addr(_dma->import(_ds.cap(), 0, PAGE));
		_expect("remapped map failure: nothing left of the session's imports",
		        _device_addr(free_addr) && again == free_addr);
		_dma->release(again);
	}

	/*
	 * A buffer of 'REFUSED_SIZE' cannot be mapped either. The session must
	 * not hand out a buffer whose device address nothing translates: the
	 * allocation fails and leaves nothing behind, neither the device
	 * addresses nor the RAM of the buffer ('ROUNDS' buffers that stay
	 * exceed 'LEAK_LIMIT'). That the inserted page is removed from the
	 * IOMMU is checked by the run script.
	 */
	void remapped_alloc_failure()
	{
		auto denied = [&] (Dma::Session::Alloc_result const &result)
		{
			return result.convert<bool>(
				[&] (Ram_dataspace_capability) { return false; },
				[&] (Alloc_error e) { return e == Alloc_error::DENIED; });
		};

		/* the device address the next buffer gets */
		auto next_buffer_addr = [&]
		{
			addr_t addr = 0;
			_dma->alloc(PAGE, CACHED).with_result(
				[&] (Ram_dataspace_capability cap) {
					addr = _dma->bus_addr(cap);
					_dma->free(cap);
				},
				[&] (Alloc_error) { });
			return addr;
		};

		addr_t const next = next_buffer_addr();

		/* let the session get the quota for one buffer */
		_expect("remapped alloc failure: allocation denied",
		        denied(_dma->alloc(REFUSED_SIZE, CACHED)));

		size_t const before = _ram_quota();

		unsigned count = 0;
		for (unsigned i = 0; i < ROUNDS; i++) {
			if (_ram_quota() + LEAK_LIMIT < before)
				break;
			if (denied(_dma->alloc(REFUSED_SIZE, CACHED)))
				count++;
		}
		_expect("remapped alloc failure: all rounds denied", count == ROUNDS);
		_expect("remapped alloc failure: no quota taken from the client",
		        _ram_quota() == before);
		_expect("remapped alloc failure: the device addresses are free again",
		        _device_addr(next) && next_buffer_addr() == next);
	}

	/*
	 * As 'release_effective'. In addition, each round has to get the device
	 * address of the round before: the platform driver hands out the lowest
	 * free device range, so another address means that the release left the
	 * range allocated.
	 */
	void remapped_release_effective()
	{
		addr_t const first = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));
		_dma->release(first);

		size_t const before = _ram_quota();

		unsigned ok = 0, same = 0;
		for (unsigned i = 0; i < ROUNDS; i++) {
			if (_ram_quota() + LEAK_LIMIT < before)
				break;
			addr_t const a = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));
			if (a)          ok++;
			if (a == first) same++;
			_dma->release(a);
		}
		_expect("remapped release: all rounds of import and release succeed",
		        first && ok == ROUNDS);
		_expect("remapped release: each round gets the same device address",
		        first && same == ROUNDS);
		_expect("remapped release: no quota taken from the client",
		        _ram_quota() == before);
	}

	/*
	 * As 'session_close_effective'. The device addresses are those of the
	 * session's protection domain, which outlives the Dma session because
	 * of the Platform session: a closed Dma session has to give them back.
	 */
	void remapped_session_close_effective()
	{
		_dma.destruct();
		_dma.construct(_env);
		addr_t const first = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));

		size_t const before = _ram_quota();

		unsigned ok = 0;
		for (unsigned i = 0; i < ROUNDS; i++) {
			if (_ram_quota() + LEAK_LIMIT < before)
				break;
			_dma.destruct();
			_dma.construct(_env);
			addr_t const whole = _addr(_dma->import(_small.cap(), 0, SMALL_SIZE));
			addr_t const part  = _addr(_dma->import(_small.cap(), PAGE, PAGE));
			if (whole && whole == first && _device_addr(part)
			 && _disjunct(whole, SMALL_SIZE, part, PAGE))
				ok++;
			/* no release: closing the session has to do it */
		}
		_expect("remapped session_close: all rounds of open, import, close succeed",
		        first && ok == ROUNDS);
		_expect("remapped session_close: no quota taken from the client",
		        _ram_quota() == before);

		_dma.destruct();
		_dma.construct(_env);
	}

	/* a buffer of the session and an import of it are two mappings */
	void remapped_allocated_buffer()
	{
		_dma->alloc(4*PAGE, CACHED).with_result(
			[&] (Ram_dataspace_capability cap) {
				addr_t const bus = _dma->bus_addr(cap);
				addr_t const imp = _addr(_dma->import(cap, 0, 4*PAGE));

				_expect("remapped buffer: import gets a device range of its own",
				        _device_addr(bus) && _device_addr(imp) &&
				        _disjunct(bus, 4*PAGE, imp, 4*PAGE));

				/* releasing the buffer's own address must not hurt it */
				_dma->release(bus);
				_expect("remapped buffer: still known after a release of its address",
				        _dma->bus_addr(cap) == bus);

				_dma->release(imp);
				_dma->free(cap);
			},
			[&] (Alloc_error) { _expect("remapped buffer: alloc", false); });
	}

	Main(Env &env) : _env(env)
	{
		log("--- dma import test ---");
		_dma.construct(_env);

		if      (_expect_denied)  denied();
		else if (_io_mmu_missing) io_mmu_missing();
		else if (_remapped)       remapped();
		else                      granted();

		if (_failed)
			error("--- dma import test failed: ", _failed, " ---");
		else
			log("--- dma import test finished ---");
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
