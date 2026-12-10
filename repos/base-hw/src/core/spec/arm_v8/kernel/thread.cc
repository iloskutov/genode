/*
 * \brief   Kernel backend for execution contexts in userland
 * \author  Stefan Kalkowski
 * \date    2019-05-11
 */

/*
 * Copyright (C) 2019 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <kernel/crumbs.h>
#include <kernel/cpu.h>
#include <kernel/pd.h>
#include <kernel/thread.h>

#include <hw/memory_map.h>

/* base-hw core includes */
#include <spec/arm_v8/kernel/fpu_owner.h>
#include <kernel/sched_trace.h>
#include <spec/arm_v8/kernel/id_registers.h>

extern "C" void kernel_to_user_context_switch(void *, void *);
extern "C" void kernel_fpu_save(Board::Cpu::Context::Fpu &);
extern "C" void kernel_fpu_load(Board::Cpu::Context::Fpu &);

using namespace Kernel;


static Fpu_owner fpu_owners[Board::NR_OF_CPUS];


Fpu_owner &Fpu_owner::of(Cpu &cpu) { return fpu_owners[cpu.id().value]; }


void Fpu_owner::init(Cpu &cpu)
{
	Fpu_owner &owner = of(cpu);
	owner.id = cpu.id().value;
	asm volatile ("msr tpidr_el1, %0" :: "r" (&owner));
}


void Fpu_owner::save(Fpu &f)
{
	if (holds(f))
		kernel_fpu_save(f);
}


void Fpu_owner::load(Fpu &f)
{
	if (holds(f))
		return;

	f.cpu = id;
	__atomic_store_n(&fpu, &f, __ATOMIC_RELAXED);
	kernel_fpu_load(f);
}


void Fpu_owner::save_and_drop()
{
	Fpu * const f = __atomic_load_n(&fpu, __ATOMIC_RELAXED);
	if (f && f->cpu == id)
		kernel_fpu_save(*f);
	drop();
}


void Fpu_owner::forget(Fpu &f)
{
	/* another CPU may load a state of its own meanwhile, outside the lock */
	for (Fpu_owner &owner : fpu_owners) {
		Fpu *expected = &f;
		__atomic_compare_exchange_n(&owner.fpu, &expected, nullptr, false,
		                            __ATOMIC_RELAXED, __ATOMIC_RELAXED);
	}
}


Board::Cpu::Context::~Context() { Fpu_owner::forget(fpu); }


void Thread::Syscall_arguments::_register(unsigned idx, Call_arg arg) {
	if (idx == 0) _state.r[0] = arg; }


Call_arg Thread::Syscall_arguments::_register(unsigned idx) const {
	return (idx > 5) ? 0 : _state.r[idx]; }


void Thread::Syscall_arguments::write(Kernel::time_t const t) {
	_state.r[0] = t; }


Cpu_suspend_result Core_thread::_call_cpu_suspend(unsigned const) {
	return Cpu_suspend_result::FAILED; }


void Thread::exception(Genode::Cpu_state &state)
{
	using namespace Genode;

	uint64_t type = static_cast<Board::Cpu::Context&>(state).exception_type;

	crumb(Step::EXCEPTION, (type << 32) | Cpu::Esr::Ec::get(state.esr_el1),
	      label(), sched_trace_id);

	Genode::Cpu_control::Sched_trace::Counters &counters =
		kernel_counters(_cpu().id().value);

	switch (type) {
	case Cpu::RESET:         return;
	case Cpu::IRQ_LEVEL_EL0: [[fallthrough]];
	case Cpu::IRQ_LEVEL_EL1: [[fallthrough]];
	case Cpu::FIQ_LEVEL_EL0: [[fallthrough]];
	case Cpu::FIQ_LEVEL_EL1:
		counters.irqs++;
		_interrupt();
		return;
	case Cpu::SYNC_LEVEL_EL0: [[fallthrough]];
	case Cpu::SYNC_LEVEL_EL1:
		{
			if (Cpu::Esr::Ec::get(state.esr_el1) != Cpu::Esr::Ec::SVC)
				counters.exceptions++;   /* syscalls count in '_call' */

			switch (Cpu::Esr::Ec::get(state.esr_el1)) {
			case Cpu::Esr::Ec::SVC:
				_call(state);
				return;
			case Cpu::Esr::Ec::INST_ABORT_SAME_LEVEL: [[fallthrough]];
			case Cpu::Esr::Ec::DATA_ABORT_SAME_LEVEL:
				raw("Fault in kernel/core ESR=", Hex(state.esr_el1));
				[[fallthrough]];
			case Cpu::Esr::Ec::INST_ABORT_LOW_LEVEL:  [[fallthrough]];
			case Cpu::Esr::Ec::DATA_ABORT_LOW_LEVEL:
				_mmu_exception(state);
				return;
			case Cpu::Esr::Ec::SOFTWARE_STEP_LOW_LEVEL: [[fallthrough]];
			case Cpu::Esr::Ec::BRK:
				_exception();
				return;
			case Cpu::Esr::Ec::UNKNOWN: [[fallthrough]];
			case Cpu::Esr::Ec::MSR_MRS:
				/* user code that reads the ID registers */
				if (type == Cpu::SYNC_LEVEL_EL0 && Id_registers::emulate_mrs(state))
					return;
				[[fallthrough]];
			default:
				raw("Unknown cpu exception EC=", Cpu::Esr::Ec::get(state.esr_el1),
				    " ISS=", Cpu::Esr::Iss::get(state.esr_el1),
				    " ip=", (void*)state.ip);
			};
			
			/*
			 * If the machine exception is caused by a non-privileged
			 * component, mark it dead, and continue execution.
			 */
			if (type == Cpu::SYNC_LEVEL_EL0) {
				_die("Unhandled machine exception caused.");
				return;
			}
			break;
		}
	case Cpu::SERR_LEVEL_EL0:
		/*
		 * An external abort reported asynchronously, typically a bus
		 * error of a write to a device. Taken from EL0, it belongs to
		 * the interrupted thread (posted writes complete late, so 'ip'
		 * is after the access): halt the thread, not the machine.
		 */
		counters.exceptions++;
		_die("SError ESR=", Hex(state.esr_el1), " ip=", (void*)state.ip,
		     " lr=", (void*)state.r[30], " sp=", (void*)state.sp);
		return;
	default:
		raw("Exception vector: ", (void*)type, " not implemented!");
	};

	_cpu().panic(state);
}


/**
 * on ARM with multiprocessing extensions, maintainance operations on TLB,
 * and caches typically work coherently across CPUs when using the correct
 * coprocessor registers (there might be ARM SoCs where this is not valid,
 * with several shareability domains, but until now we do not support them)
 */
void Kernel::Core_thread::Tlb_invalidation::execute(Cpu &) { }


void Core_thread::Flush_and_stop_cpu::execute(Cpu &) { }


void Cpu::Halt_job::load() { }


bool Kernel::Pd::invalidate_tlb(Cpu &cpu, addr_t addr, size_t size)
{
	using namespace Genode;

	/* only apply to the active cpu */
	if (cpu.id() != Cpu::executing_id())
		return false;

	/* the page-table walks of all CPUs see the changed entries */
	asm volatile ("dsb ishst" ::: "memory");

	/**
	 * The kernel part of the address space is mapped as global
	 * therefore we have to invalidate it differently
	 */
	if (addr >= Hw::Mm::supervisor_exception_vector().base) {
		for (addr_t end = addr+size; addr < end; addr += PAGE_SIZE)
			asm volatile ("tlbi vaae1is, %0" :: "r" (addr >> 12));

	/**
	 * Too big mappings will result in long running invalidation loops,
	 * just invalidate the whole tlb for the ASID then.
	 */
	} else if (size > 8*PAGE_SIZE) {
		asm volatile ("tlbi aside1is, %0"
					  :: "r" ((uint64_t)mmu_regs.id() << 48));

	} else {
		for (addr_t end = addr+size; addr < end; addr += PAGE_SIZE)
			asm volatile ("tlbi vae1is, %0"
						  :: "r" (addr >> 12 | (uint64_t)mmu_regs.id() << 48));
	}

	/* core may reuse the memory once the call returns */
	Cpu::tlb_invalidation_complete();
	return false;
}


void Thread::save(Cpu_state &state)
{
	/* the idle thread starts anew each time and uses no FP registers */
	if (this == &_cpu().idle_thread())
		return;

	Genode::memcpy(&*regs, &state, Board::Cpu::Context::FRAME_SIZE);
	Fpu_owner::executing().save(regs->fpu);
}


void Thread::load(Cpu_state &state)
{
	if (this != &_cpu().idle_thread())
		Fpu_owner::of(_cpu()).load(regs->fpu);

	kernel_to_user_context_switch((&state), (void*)_cpu().stack_start());
}


void Thread::load()
{
	if (!_cpu().active(_pd.mmu_regs) && !_privileged())
		_cpu().switch_to(_pd.mmu_regs);

	load(*regs);
}
