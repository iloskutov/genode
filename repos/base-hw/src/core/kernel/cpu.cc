/*
 * \brief   Class for kernel data that is needed to manage a specific CPU
 * \author  Martin Stein
 * \author  Stefan Kalkowski
 * \date    2014-01-14
 */

/*
 * Copyright (C) 2014-2017 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <cpu/consts.h>

/* core includes */
#include <kernel/crumbs.h>
#include <kernel/cpu.h>
#include <kernel/cpu_power.h>
#include <kernel/cpu_stats.h>
#include <kernel/sched_trace.h>
#include <kernel/thread.h>
#include <kernel/irq.h>
#include <kernel/pd.h>
#include <board.h>
#include <kernel/assert.h>
#include <hw/boot_info.h>
#include <hw/memory_consts.h>

/* for backtrace */
#include <util/string.h>
namespace Genode {
	void for_each_return_address(Const_byte_range_ptr const &, auto const &);
}
#include <os/for_each_return_address.h>

using namespace Kernel;


/*****************
 ** Cpu_context **
 *****************/

void Cpu_context::_activate() { _cpu().assign(*this); }


unsigned Cpu_context::cpu_id() const { return _cpu().id().value; }


void Cpu_context::_deactivate()
{
	ASSERT(!remotely_running());
	_cpu().scheduler().unready(*this);
}


void Cpu_context::_yield()
{
	ASSERT(_cpu().id() == Cpu::executing_id());
	_cpu().scheduler().yield();
}


void Cpu_context::_interrupt()
{
	/*
	 * The IRQ may move this context to another CPU (inter-processor work),
	 * the IRQ is finished on the CPU that took it
	 */
	Cpu &cpu = _cpu();

	/* let the IRQ controller take a pending IRQ for handling, if any */
	unsigned irq_id;
	if (cpu.pic().take_request(irq_id)) {

		crumb(Step::IRQ, irq_id);

		/*
		 * let the CPU of this context handle the IRQ,
		 * if it is a CPU-local one, otherwise use the global pool
		 */
		if (!cpu.handle_if_cpu_local_interrupt(irq_id))
			cpu._pool.irq_pool().with(irq_id,
				[] (Irq &irq) { irq.occurred(); },
				[&] { Genode::raw("Unknown interrupt ", irq_id); });
	}

	/* let the IRQ controller finish the currently taken IRQ */
	cpu.pic().finish_request();
}


void Cpu_context::_help(Cpu_context &context) {
	_cpu().scheduler().help(*this, context); }


void Cpu_context::helping_finished() {
	_cpu().scheduler().helping_finished(*this); }


void Cpu_context::_account_helping_change() {
	_cpu().scheduler().account_helping_change(*this); }


void Cpu_context::_move_to(Cpu &cpu)
{
	_cpu_ptr = &cpu;
	cpu.scheduler().join(*this);
}


bool Cpu_context::remotely_assigned()
{
	return _cpu().id() != Cpu::executing_id();
}


bool Cpu_context::remotely_running()
{
	return remotely_assigned() &&
	       _cpu().scheduler().current_helping_destination(*this);
}


Cpu_context::Cpu_context(Cpu &cpu, Group_id const id)
:
	Context(id), _cpu_ptr(&cpu) { }


Cpu_context::~Cpu_context()
{
	if (&_cpu().current_context() == this)
		_cpu()._current_context_deleted = true;
	_deactivate();
}


/*********
 ** Cpu **
 *********/

void Cpu::assign(Context &context)
{
	_scheduler.ready(static_cast<Scheduler::Context&>(context));
	if (_id != executing_id()) trigger_ip_interrupt();
}


void Cpu::backtrace()
{
	using namespace Genode;

	log("");
	log("Backtrace of kernel context on cpu ", _id.value, ":");

	Const_byte_range_ptr const stack {
		(char const*)stack_base(), Hw::Mm::KERNEL_STACK_SIZE };
	for_each_return_address(stack, [&] (void **p) { log(*p); });
}


bool Cpu::handle_if_cpu_local_interrupt(unsigned const irq_id)
{
	bool found = false;

	Irq::Pool::with(irq_id,
		[&] (auto &irq) {
			irq.occurred();
			found = true;
		}, [] { });

	return found;
}


Cpu::Context_change Cpu::schedule_next_context(Context &former)
{
	crumb(Step::SCHEDULE, 0);
	_scheduler.update();

	bool const idle = (&current_context() == &_idle);
	if (idle != _stats_idle) {
		_stats_idle = idle;
		cpu_stats_switch(_id.value, idle);
	}

	_power_down = idle &&
		cpu_power_down_wanted(*this, _timer.ticks_to_first_timeout(_scheduler.timeout()));

	if (&current_context() != &former || _current_context_deleted) {
		using namespace Genode::Cpu_control;
		Sched_trace::Out_state const state =
			_current_context_deleted ? Sched_trace::DEAD
			                         : former.ready() ? Sched_trace::PREEMPTED
			                                          : Sched_trace::BLOCKED;
		Genode::uint16_t const in = current_context().sched_trace_id;
		Genode::uint16_t const time_calls =
			_current_context_deleted ? 0 : former.sched_trace_time_calls;
		if (!_current_context_deleted)
			former.sched_trace_time_calls = 0;
		sched_trace_switch(_id.value, _sched_trace_last, in, state, time_calls);
		_sched_trace_last = in;
	}

	if (_current_context_deleted) {
		_current_context_deleted = false;
		return Context_change::DELETED;
	}

	if (_state == SUSPEND || _state == HALT)
		return Context_change::CHANGED;

	return (&current_context() == &former) ? Context_change::UNCHANGED
	                                       : Context_change::CHANGED;
}


/* boards that power down idle CPUs define these */
__attribute__((weak)) bool Kernel::cpu_power_down_wanted(Cpu &, time_t) { return false; }
__attribute__((weak)) void Kernel::cpu_power_down(Cpu &) { }
__attribute__((weak)) void Kernel::cpu_power_up(Cpu &) { }


void Cpu::power_down_if_wanted(Context const &next)
{
	if (&next != &_idle || !_power_down)
		return;

	_power_down   = false;
	_powered_down = true;
	cpu_power_down(*this);
	_powered_down = false;
}


void Cpu::power_up()
{
	_powered_down = false;
	_arch_init();
	_timer.init();
	cpu_power_up(*this);

	/*
	 * An IPI sent around the power-down may be lost with the CPU's
	 * interrupt state, and no CPU sends another while it is pending
	 */
	_ipi_irq.occurred();
}


addr_t Cpu::stack_base()
{
	return Hw::Mm::cpu_local_memory().base +
	       Hw::Mm::CPU_LOCAL_MEMORY_SLOT_SIZE * _id.value;
}


addr_t Cpu::stack_start()
{
	return Abi::stack_align(stack_base() + Hw::Mm::KERNEL_STACK_SIZE);
}


Cpu::Cpu(Cpu_pool &cpu_pool, Pd &core_pd)
:
	_pool      { cpu_pool },
	_pic       { cpu_pool._global_irq_ctrl, *this },
	_timer     { *this },
	_idle      { *this, core_pd },
	_scheduler { _timer, _idle },
	_ipi_irq   { *this }
{
	_arch_init();

	/*
	 * We insert the cpu objects in order into the cpu_pool's list
	 * to ensure that the cpu with the lowest given id is the first
	 * one.
	 */
	Cpu * cpu = cpu_pool._cpus.first();
	while (cpu && cpu->next() && rear(*cpu->next()))
		cpu = cpu->next();
	cpu = (cpu && rear(*cpu)) ? cpu : nullptr;
	cpu_pool._cpus.insert(this, cpu);

	/* the idle thread and the halted CPU appear as idle in the records */
	_idle.sched_trace_id     = Genode::Cpu_control::Sched_trace::ID_IDLE;
	_halt_job.sched_trace_id = Genode::Cpu_control::Sched_trace::ID_IDLE;
}


/**************
 ** Cpu_pool **
 **************/

void Cpu_pool::initialize_executing_cpu(Pd &core_pd)
{
	using namespace Hw::Mm;

	Cpu::Id id = Cpu::executing_id();
	addr_t base = CPU_LOCAL_MEMORY_AREA_START +
	              id.value * CPU_LOCAL_MEMORY_SLOT_SIZE
	              + CPU_LOCAL_MEMORY_SLOT_OBJECT_OFFSET;
	Genode::construct_at<Cpu>((void*)base, *this, core_pd);
}


void Cpu_pool::print(Genode::Output &output) const
{
	for (Cpu const *cpu = _cpus.first(); cpu; cpu = cpu->next())
		Genode::print(output, *cpu, "\n");
}
