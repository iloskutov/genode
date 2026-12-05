/*
 * \brief  The ID registers of the CPUs for user code, emulated
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * User code detects CPU features by reading the ID registers with 'mrs', as
 * Rust's std does on FreeBSD (whose ABI programs for Genode use). On an
 * ARMv8.0-8.3 CPU, such a read at EL0 is undefined: it takes an exception
 * with the class "unknown" (with FEAT_IDST, a trapped MRS), which would kill
 * the thread. As Linux and FreeBSD do, the kernel emulates the read instead:
 * the feature registers of AArch64 yield the features all CPUs have (field
 * by field the lowest value, as a thread may move between the clusters of a
 * big.LITTLE system), MIDR_EL1 the value of the CPU that executes the thread,
 * MPIDR_EL1 only its RES1 bit, and the other registers of the ID space zero.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _CORE__SPEC__ARM_V8__KERNEL__ID_REGISTERS_H_
#define _CORE__SPEC__ARM_V8__KERNEL__ID_REGISTERS_H_

/* Genode includes */
#include <cpu/cpu_state.h>

namespace Kernel { struct Id_registers; }


struct Kernel::Id_registers
{
	using uint64_t = Genode::uint64_t;
	using uint32_t = Genode::uint32_t;

	enum Index { PFR0, PFR1, ZFR0, ISAR0, ISAR1, ISAR2, MMFR0, MMFR1, MMFR2, COUNT };

	/* the registers as user code sees them, the lowest of all CPUs */
	static uint64_t _value[COUNT];
	static bool     _valid;

	/*
	 * Fields of four bits, a few of them signed (0xf: not implemented):
	 * AArch64's FP and AdvSIMD of PFR0, TGran4 and TGran64 of MMFR0
	 */
	static bool _signed(Index index, unsigned shift)
	{
		if (index == PFR0)  return shift == 16 || shift == 20;
		if (index == MMFR0) return shift == 24 || shift == 28;
		return false;
	}

	static uint64_t _lowest(Index index, uint64_t a, uint64_t b)
	{
		uint64_t result = 0;
		for (unsigned shift = 0; shift < 64; shift += 4) {
			int fa = int((a >> shift) & 0xf), fb = int((b >> shift) & 0xf);
			if (_signed(index, shift)) {
				if (fa > 7) fa -= 16;
				if (fb > 7) fb -= 16;
			}
			int const f = fa < fb ? fa : fb;
			result |= uint64_t(f & 0xf) << shift;
		}
		return result;
	}

	template <typename T>
	static uint64_t _read()
	{
		uint64_t v;
		T::read(v);
		return v;
	}

#define ID_REGISTER(NAME, ENCODING) \
	struct NAME { static void read(uint64_t &v) { asm volatile ("mrs %0, " ENCODING : "=r"(v)); } };

	ID_REGISTER(Pfr0,  "S3_0_C0_C4_0")
	ID_REGISTER(Pfr1,  "S3_0_C0_C4_1")
	ID_REGISTER(Zfr0,  "S3_0_C0_C4_4")
	ID_REGISTER(Isar0, "S3_0_C0_C6_0")
	ID_REGISTER(Isar1, "S3_0_C0_C6_1")
	ID_REGISTER(Isar2, "S3_0_C0_C6_2")
	ID_REGISTER(Mmfr0, "S3_0_C0_C7_0")
	ID_REGISTER(Mmfr1, "S3_0_C0_C7_1")
	ID_REGISTER(Mmfr2, "S3_0_C0_C7_2")
	ID_REGISTER(Midr,  "midr_el1")

#undef ID_REGISTER

	/**
	 * Add the registers of the executing CPU, called by each CPU once
	 */
	static void add_executing_cpu()
	{
		uint64_t const v[COUNT] = {
			_read<Pfr0>(),  _read<Pfr1>(),  _read<Zfr0>(),
			_read<Isar0>(), _read<Isar1>(), _read<Isar2>(),
			_read<Mmfr0>(), _read<Mmfr1>(), _read<Mmfr2>() };

		for (unsigned i = 0; i < COUNT; i++)
			_value[i] = _valid ? _lowest(Index(i), _value[i], v[i]) : v[i];

		_valid = true;
	}

	/**
	 * Emulate the 'mrs' of 'state' if it reads an ID register
	 *
	 * \return true if emulated, the thread continues after the instruction
	 */
	static bool emulate_mrs(Genode::Cpu_state &state)
	{
		/* the instruction, mapped and readable: the thread executed it */
		uint32_t insn;
		asm volatile ("ldtr %w0, [%1]" : "=r"(insn) : "r"(state.ip));

		/* MRS of op0 3, op1 0, CRn 0: the ID space */
		if ((insn & 0xfffff000u) != 0xd5380000u)
			return false;

		unsigned const crm = (insn >> 8) & 0xf,
		               op2 = (insn >> 5) & 0x7,
		               rt  =  insn       & 0x1f;

		auto feature = [&] (Index index) { return _valid ? _value[index] : 0; };

		uint64_t value = 0;
		switch (crm) {
		case 0:
			if (op2 == 0) value = _read<Midr>();
			if (op2 == 5) value = 1ull << 31;   /* MPIDR_EL1: RES1 */
			break;
		case 4:
			if (op2 == 0) value = feature(PFR0);
			if (op2 == 1) value = feature(PFR1);
			if (op2 == 4) value = feature(ZFR0);
			break;
		case 6:
			if (op2 < 3) value = feature(Index(ISAR0 + op2));
			break;
		case 7:
			if (op2 < 3) value = feature(Index(MMFR0 + op2));
			break;
		default: break;
		}

		if (rt != 31)
			state.r[rt] = value;

		state.ip += 4;
		return true;
	}
};

#endif /* _CORE__SPEC__ARM_V8__KERNEL__ID_REGISTERS_H_ */
