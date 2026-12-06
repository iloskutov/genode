/*
 * \brief  Kernel backend for virtual machines
 * \author Stefan Kalkowski
 * \author Benjamin Lamowski
 * \date   2015-02-10
 */

/*
 * Copyright (C) 2015-2023 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <cpu/vcpu_state_virtualization.h>
#include <util/mmio.h>

#include <hw/spec/arm_64/memory_map.h>
#include <map_local.h>
#include <kernel/cpu.h>
#include <kernel/vcpu.h>
#include <kernel/main.h>

#include <spec/arm_v8/hypervisor.h>

using Genode::addr_t;
using Kernel::Cpu;
using Kernel::Vcpu;


static Genode::Vcpu_state & host_context(Cpu &cpu)
{
	static Genode::Constructible<Genode::Vcpu_state>
		host_context[Board::NR_OF_CPUS];

	if (!host_context[cpu.id().value].constructed()) {
		host_context[cpu.id().value].construct();
		Genode::Vcpu_state &c = *host_context[cpu.id().value];
		c.sp_el1    = cpu.stack_start();
		c.ip        = (addr_t)&Kernel::main_handle_kernel_entry;
		c.pstate    = 0;
		Cpu::Spsr::Sp::set(c.pstate, 1); /* select non-el0 stack pointer */
		Cpu::Spsr::El::set(c.pstate, Cpu::Current_el::EL1);
		Cpu::Spsr::F::set(c.pstate, 1);
		Cpu::Spsr::I::set(c.pstate, 1);
		Cpu::Spsr::A::set(c.pstate, 1);
		Cpu::Spsr::D::set(c.pstate, 1);
		c.fpcr      = Cpu::Fpcr::read();
		c.fpsr      = 0;
		c.sctlr_el1 = Cpu::Sctlr_el1::read();
		c.actlr_el1 = Cpu::Actlr_el1::read();
		c.vbar_el1  = Cpu::Vbar_el1::read();
		c.cpacr_el1 = Cpu::Cpacr_el1::read();
		c.ttbr0_el1 = Cpu::Ttbr0_el1::read();
		c.ttbr1_el1 = Cpu::Ttbr1_el1::read();
		c.tcr_el1   = Cpu::Tcr_el1::read();
		c.mair_el1  = Cpu::Mair_el1::read();
		c.amair_el1 = Cpu::Amair_el1::read();
	}
	return *host_context[cpu.id().value];
}


Board::Vcpu_context::Vm_irq::Vm_irq(unsigned const irq, Kernel::Cpu &cpu)
:
	Kernel::Irq { irq, cpu.irq_pool(), cpu.pic() },
	_cpu        { cpu }
{ }


void Board::Vcpu_context::Vm_irq::handle(Vcpu &vcpu, unsigned irq) {
	vcpu.inject_irq(irq); }


void Board::Vcpu_context::Vm_irq::occurred()
{
	Vcpu *vcpu = dynamic_cast<Vcpu*>(&_cpu.current_context());
	if (!vcpu) Genode::raw("VM interrupt while VM is not runnning!");
	else     handle(*vcpu, _id);
}


Board::Vcpu_context::Maintainance_irq::Maintainance_irq(Kernel::Cpu &cpu)
:
	Board::Vcpu_context::Vm_irq(Board::VT_MAINTAINANCE_IRQ, cpu)
{
	//FIXME Irq::enable only enables caller cpu
	cpu.pic().unmask(_id, cpu.id());
}


Board::Vcpu_context::Virtual_timer_irq::Virtual_timer_irq(Kernel::Cpu &cpu)
:
	irq(Board::VT_TIMER_IRQ, cpu)
{ }


void Board::Vcpu_context::Virtual_timer_irq::enable() { irq.enable(); }


void Board::Vcpu_context::Virtual_timer_irq::disable()
{
	irq.disable();
	asm volatile("msr cntv_ctl_el0, xzr");
	asm volatile("msr cntkctl_el1,  %0" :: "r" (0b11));
}


/*
 * Ticks of the counter until 'end', at most the longest timeout of 'timer'
 */
static Kernel::time_t wfi_ticks(Kernel::Timer &timer, Genode::uint64_t const end)
{
	Kernel::time_t const now  = timer.time();
	Kernel::time_t const max  = timer.us_to_ticks(timer.timeout_max_us());
	Kernel::time_t const left = end > now ? end - now : 0;
	return left < max ? left : max;
}


/*
 * End the wait of a vCPU in WFI, if it waits
 */
static void end_wfi(Board::Vcpu_context::Wfi &w)
{
	if (!w.waiting)
		return;

	w.waiting = false;
	w.timer->discard_timeout(w);
}


void Board::Vcpu_context::Wfi::timeout_triggered()
{
	if (!waiting)
		return;

	if (timer->time() < end) {
		timer->set_timeout(*this, wfi_ticks(*timer, end));
		return;
	}

	/* the virtual timer expired: its interrupt wakes the guest */
	waiting = false;
	vcpu->inject_irq(Board::VT_TIMER_IRQ);
	vcpu->run();
}


Vcpu::Vcpu(Cpu                    &cpu,
           Board::Vcpu_state      &state,
           Kernel::Signal_context &context,
           Identity               &id)
:
	Kernel::Object { *this },
	Kernel::Cpu_context(cpu, Scheduler::Group_id::BACKGROUND),
	_state(state),
	_context(context),
	_id(id),
	_vcpu_context(cpu)
{
	_vcpu_context.wfi.vcpu  = this;
	_vcpu_context.wfi.timer = &cpu.timer();

	state.with_state([&] (auto &state) {
		state.id_aa64isar0_el1 = Cpu::Id_aa64isar0_el1::read();
		state.id_aa64isar1_el1 = Cpu::Id_aa64isar1_el1::read();
		state.id_aa64mmfr0_el1 = Cpu::Id_aa64mmfr0_el1::read();
		state.id_aa64mmfr1_el1 = Cpu::Id_aa64mmfr1_el1::read();
		state.id_aa64mmfr2_el1 = /* FIXME Cpu::Id_aa64mmfr2_el1::read(); */ 0;

		Cpu::Clidr_el1::access_t clidr = Cpu::Clidr_el1::read();
		for (unsigned i = 0; i < 7; i++) {
			unsigned level = clidr >> (i*3) & 0b111;

			if (level == Cpu::Clidr_el1::NO_CACHE) break;

			if ((level == Cpu::Clidr_el1::INSTRUCTION_CACHE) ||
			    (level == Cpu::Clidr_el1::SEPARATE_CACHE)) {
				Cpu::Csselr_el1::access_t csselr = 0;
				Cpu::Csselr_el1::Instr::set(csselr, 1);
				Cpu::Csselr_el1::Level::set(csselr, level);
				Cpu::Csselr_el1::write(csselr);
				state.ccsidr_inst_el1[level] = Cpu::Ccsidr_el1::read();
			}

			if (level != Cpu::Clidr_el1::INSTRUCTION_CACHE) {
				Cpu::Csselr_el1::write(Cpu::Csselr_el1::Level::bits(level));
				state.ccsidr_data_el1[level] = Cpu::Ccsidr_el1::read();
			}
		}

		/*
		 * The state may be at a core address of a former vCPU's state,
		 * which EL2 may still translate to the former memory
		 */
		Hypervisor::invalidate_el2_tlb();

		/* once constructed, exit with a startup exception */
		_pause_vcpu();
		state.exception_type = Genode::VCPU_EXCEPTION_STARTUP;
		_context.submit(1);
	});
}


Vcpu::~Vcpu()
{
	_vcpu_context.wfi.timer->discard_timeout(_vcpu_context.wfi);

	_id.id.with_result([&] (auto const id) {
		Cpu::Vttbr_el2::access_t vttbr_el2 =
			Cpu::Vttbr_el2::Ba::masked((Cpu::Vttbr_el2::access_t)_id.table);
		Cpu::Vttbr_el2::Asid::set(vttbr_el2, id);
		Hypervisor::invalidate_tlb(vttbr_el2);
	}, [] (auto&) { /* no ID, do nothing */ });
}


void Vcpu::exception(Genode::Cpu_state&)
{
	_state.with_state([&] (auto &state) {

		/*
		 * The guest's end of the timer interrupt, the kernel's only: first,
		 * a WFI must not take the ended one for one still handled
		 */
		_cpu().pic().ack_timer_irq(_vcpu_context.ic_context);

		/*
		 * A WFI of the guest waits in the kernel, not with an exit to the
		 * VMM: until the virtual timer expires (its interrupt, injected by
		 * the kernel) or the VMM runs the vCPU again, e.g. with an
		 * interrupt to inject. False if the trap is no WFI.
		 */
		auto wfi = [&]
		{
			enum : Genode::uint64_t {
				EC_SHIFT = 26, EC_MASK = 0x3f, EC_WFX = 0x01, ISS_WFE = 1,
				LR_PENDING = 1ULL << 62, TIMER_ENABLE = 1, TIMER_IMASK = 2 };

			if (((state.esr_el2 >> EC_SHIFT) & EC_MASK) != EC_WFX
			 || (state.esr_el2 & ISS_WFE))
				return false;

			state.ip += 4;

			/* the VMM does not see the trap, an interrupt exit for it */
			state.exception_type = Cpu::IRQ_LEVEL_EL0;

			/* an interrupt pending in a list register ends a WFI at once */
			auto const &ic = _vcpu_context.ic_context;
			if ((ic.lr | ic.lr_timer) & LR_PENDING)
				return true;

			Board::Vcpu_context::Wfi &w = _vcpu_context.wfi;

			/* a timer interrupt the guest still handles fires no other */
			bool const timer = state.timer.irq && !ic.lr_timer
			                && (state.timer.control & TIMER_ENABLE)
			                && !(state.timer.control & TIMER_IMASK);
			if (timer) {
				Genode::uint64_t const off  = state.timer.offset,
				                       cval = state.timer.compare;
				w.end = (cval > ~0ULL - off) ? ~0ULL : cval + off;

				if (w.timer->time() >= w.end) {
					inject_irq(Board::VT_TIMER_IRQ);
					return true;
				}
				w.timer->set_timeout(w, wfi_ticks(*w.timer, w.end));
			}
			w.waiting = true;
			_pause_vcpu();
			return true;
		};

		/*
		 * A read of CTR_EL0, trapped with the cache ID registers (TID2),
		 * is answered here with the host's value, as the VMM did: user
		 * space reads it for each cache maintenance (Android: about a
		 * quarter of all exits at start-up). False if the trap is another.
		 */
		auto ctr_el0 = [&]
		{
			enum : Genode::uint64_t {
				EC_SHIFT = 26, EC_MASK = 0x3f, EC_SYSREG = 0x18,
				ISS_READ = 1, RT_SHIFT = 5, RT_MASK = 0x1f,

				/* op0, op2, op1, CRn, CRm of the ISS, CTR_EL0: 3, 1, 3, 0, 0 */
				ENCODING_MASK = 0x3ffc1e, CTR_EL0 = 0x32c000 };

			Genode::uint64_t const esr = state.esr_el2;
			if (((esr >> EC_SHIFT) & EC_MASK) != EC_SYSREG
			 || (esr & ENCODING_MASK) != CTR_EL0 || !(esr & ISS_READ))
				return false;

			unsigned const rt = unsigned((esr >> RT_SHIFT) & RT_MASK);
			if (rt < 31)
				state.r[rt] = Cpu::Ctr_el0::read();
			state.ip += 4;

			/* the VMM does not see the trap, an interrupt exit for it */
			state.exception_type = Cpu::IRQ_LEVEL_EL0;
			return true;
		};

		switch (state.exception_type) {
		case Cpu::IRQ_LEVEL_EL0: [[fallthrough]];
		case Cpu::IRQ_LEVEL_EL1: [[fallthrough]];
		case Cpu::FIQ_LEVEL_EL0: [[fallthrough]];
		case Cpu::FIQ_LEVEL_EL1:
			_interrupt();
			break;
		case Cpu::SYNC_LEVEL_EL0: [[fallthrough]];
		case Cpu::SYNC_LEVEL_EL1:
			if (wfi() || ctr_el0())
				break;
			pause();
			_context.submit(1);
			break;
		case Cpu::SERR_LEVEL_EL0: [[fallthrough]];
		case Cpu::SERR_LEVEL_EL1:
			pause();
			_context.submit(1);
			break;
		default:
			Genode::raw("Exception vector: ", (void*)state.exception_type,
			            " not implemented!");
		};

		if (_cpu().pic().ack_virtual_irq(_vcpu_context.ic_context))
			inject_irq(Board::VT_MAINTAINANCE_IRQ);
		_vcpu_context.vtimer_irq.disable();
	});
}


void Vcpu::save(Cpu_state &) {}


void Vcpu::load(Cpu_state &)
{
	load();
}


void Vcpu::load()
{
	_state.with_state([&] (auto &state) {
		/* the timer fires anew after the guest's end of its interrupt */
		if (state.timer.irq && !_vcpu_context.ic_context.lr_timer)
			_vcpu_context.vtimer_irq.enable();

		_cpu().pic().insert_virtual_irq(_vcpu_context.ic_context,
		                                state.irqs.virtual_irq);

		/*
		 * the following values have to be enforced by the hypervisor
		 */
		Cpu::Vttbr_el2::access_t vttbr_el2 =
			Cpu::Vttbr_el2::Ba::masked((Cpu::Vttbr_el2::access_t)_id.table);
		addr_t guest      = Hw::Mm::el2_addr(&state);
		addr_t ic_context = Hw::Mm::el2_addr(&_vcpu_context.ic_context);
		addr_t host       = Hw::Mm::el2_addr(&host_context(_cpu()));

		/*
		 * Return to the address space active now, not to the one of the
		 * first switch on this CPU: that PD may be gone, its tables and
		 * its ASID reused by another PD
		 */
		host_context(_cpu()).ttbr0_el1 = Cpu::Ttbr0_el1::read();

		_id.id.with_result([&] (auto const id) {
			Cpu::Vttbr_el2::Asid::set(vttbr_el2, id);
			Hypervisor::switch_world(guest, host, ic_context, vttbr_el2);
		}, [] (auto&) { /* no ID, do nothing */ });
	});
}


void Vcpu::run()
{
	end_wfi(_vcpu_context.wfi);

	if (_scheduled != ACTIVE) Cpu_context::_activate();
	_scheduled = ACTIVE;
}


void Vcpu::pause()
{
	if (_cpu().id() != Cpu::executing_id()) {
		Genode::error("vCPU pause called from remote core.");
		return;
	}

	/* the VMM handles the vCPU now: no timer of its WFI may run it */
	end_wfi(_vcpu_context.wfi);
	_pause_vcpu();
}


void Vcpu::inject_irq(unsigned irq)
{
	/*
	 * The virtual timer's interrupt goes into the guest from here, without
	 * an exit to the VMM: the VMM's model of the GIC never sees it (the
	 * VMM's 'timer.irq' still enables it, the timer of its 'Vcpu_state')
	 */
	if (irq == Board::VT_TIMER_IRQ) {
		_cpu().pic().insert_timer_irq(_vcpu_context.ic_context, irq);
		return;
	}

	_state.with_state([&] (auto &state) {

		/* the VMM sees one interrupt per exit, the end of the injected one */
		state.irqs.last_irq = irq;

		pause();
		_context.submit(1);
	});
}
