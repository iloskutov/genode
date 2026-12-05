/*
 * \brief  Test that user code can read the ID registers with 'mrs'
 * \author Ivan Loskutov
 * \date   2026-12-05
 *
 * Rust's std detects CPU features on FreeBSD/aarch64 by reading the ID
 * registers at EL0, which the kernel emulates (see the kernel's
 * id_registers.h). The test reads them, and a register of the ID space
 * outside the emulated ones, and checks the values: the CRC32 instructions
 * are there on every ARMv8.1 CPU and on the cores Qemu emulates, MPIDR_EL1
 * holds only its RES1 bit, the other register reads zero.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <base/component.h>
#include <base/log.h>

using namespace Genode;

#define READ(ENCODING) \
	({ uint64_t v; asm volatile ("mrs %0, " ENCODING : "=r"(v)); v; })


void Component::construct(Env &)
{
	uint64_t const isar0 = READ("S3_0_C0_C6_0");   /* ID_AA64ISAR0_EL1 */
	uint64_t const isar1 = READ("S3_0_C0_C6_1");   /* ID_AA64ISAR1_EL1 */
	uint64_t const pfr0  = READ("S3_0_C0_C4_0");   /* ID_AA64PFR0_EL1  */
	uint64_t const mmfr0 = READ("S3_0_C0_C7_0");   /* ID_AA64MMFR0_EL1 */
	uint64_t const midr  = READ("S3_0_C0_C0_0");   /* MIDR_EL1         */
	uint64_t const mpidr = READ("S3_0_C0_C0_5");   /* MPIDR_EL1        */
	uint64_t const afr0  = READ("S3_0_C0_C5_4");   /* ID_AA64AFR0_EL1  */

	log("ISAR0 ", Hex(isar0), " ISAR1 ", Hex(isar1), " PFR0 ", Hex(pfr0),
	    " MMFR0 ", Hex(mmfr0));
	log("MIDR ", Hex(midr), " MPIDR ", Hex(mpidr), " AFR0 ", Hex(afr0));

	bool const crc32 = ((isar0 >> 16) & 0xf) >= 1;
	bool const ok    = crc32 && midr != 0 && mpidr == (1ull << 31) && afr0 == 0;

	log(ok ? "id_registers test passed" : "id_registers test failed");
}
