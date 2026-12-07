/*
 * \brief  Exception vector for ARMv8
 * \author Stefan Kalkowski
 * \date   2019-05-11
 */

/*
 * Copyright (C) 2019 Genode Labs GmbH
 *
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

/*
 * SIMD & FP registers are not part of a kernel entry: the kernel switches
 * them between threads only (Kernel::Fpu_owner). Within the kernel, FP
 * access traps (CPACR_EL1.FPEN = 0), so that library code using the
 * registers first saves the state they hold (_kernel_fp_trap).
 */
.set CPACR_FP_ON,  3 << 20
.set CONTEXT_SIZE, 0x350 /* Board::Cpu::Context */
.set FRAME_SIZE,   0x130 /* Board::Cpu::Context::FRAME_SIZE */

.section .text.crt0

/* save x0...x29 into a new frame, x5 becomes the exception type */
.macro _save_frame_begin
	sub  sp,  sp,  #CONTEXT_SIZE
	stp  x0,  x1,   [sp], #16
	stp  x2,  x3,   [sp], #16
	stp  x4,  x5,   [sp], #16
	stp  x6,  x7,   [sp], #16
	stp  x8,  x9,   [sp], #16
	stp  x10, x11,  [sp], #16
	stp  x12, x13,  [sp], #16
	stp  x14, x15,  [sp], #16
	stp  x16, x17,  [sp], #16
	stp  x18, x19,  [sp], #16
	stp  x20, x21,  [sp], #16
	stp  x22, x23,  [sp], #16
	stp  x24, x25,  [sp], #16
	stp  x26, x27,  [sp], #16
	stp  x28, x29,  [sp], #16
.endm

/* the rest of the frame, with the exception type in x5 */
.macro _save_frame_end
	mrs  x0, sp_el0
	mrs  x1, elr_el1
	mrs  x2, esr_el1
	mrs  x3, spsr_el1
	mrs  x4, mdscr_el1
	mrs  x6, tpidr_el0
	stp  x30, x0, [sp], #16
	stp  x1,  x2, [sp], #16
	stp  x3,  x4, [sp], #16
	stp  x5,  x6, [sp], #16
	b _kernel_entry
.endm

.macro _vector
	_save_frame_begin
	adr  x5, .
	and  x5, x5, #0xf80
	_save_frame_end
	.balign 128
.endm

	/* current EL with SP_EL0: core and idle threads */
	.rept 4
	_vector
	.endr

	/* current EL with SP_ELx, synchronous: the kernel itself */
	b _kernel_sync
	.balign 128

	/* current EL with SP_ELx, other, and lower ELs */
	.rept 11
	_vector
	.endr

_kernel_sync:
	stp  x0, x1, [sp, #-16]!
	mrs  x0, esr_el1
	lsr  x0, x0, #26
	cmp  x0, #0x07 /* EC: access to SIMD or FP registers */
	b.eq _kernel_fp_trap
	ldp  x0, x1, [sp], #16
	_save_frame_begin
	mov  x5, #0x200
	_save_frame_end

/*
 * The kernel used an FP register: the state the registers hold goes into
 * its owner's context, then the kernel goes on with FP access.
 * TPIDR_EL1 points to the CPU's Kernel::Fpu_owner.
 */
_kernel_fp_trap:
	mov  x0, #CPACR_FP_ON
	msr  cpacr_el1, x0
	isb
	mrs  x0, tpidr_el1
	ldr  x1, [x0]       /* owner's Fpu */
	cbz  x1, 1f
	str  xzr, [x0]
	stp  x2, x3, [sp, #-16]!
	ldr  w2, [x0, #8]   /* id of this CPU */
	ldr  w3, [x1, #528] /* CPU of the owner's state */
	cmp  w2, w3
	ldp  x2, x3, [sp], #16
	b.ne 1f
	stp  q0,  q1,  [x1], #32
	stp  q2,  q3,  [x1], #32
	stp  q4,  q5,  [x1], #32
	stp  q6,  q7,  [x1], #32
	stp  q8,  q9,  [x1], #32
	stp  q10, q11, [x1], #32
	stp  q12, q13, [x1], #32
	stp  q14, q15, [x1], #32
	stp  q16, q17, [x1], #32
	stp  q18, q19, [x1], #32
	stp  q20, q21, [x1], #32
	stp  q22, q23, [x1], #32
	stp  q24, q25, [x1], #32
	stp  q26, q27, [x1], #32
	stp  q28, q29, [x1], #32
	stp  q30, q31, [x1], #32
	mrs  x0, fpsr
	str  x0, [x1], #8
	mrs  x0, fpcr
	str  x0, [x1]
1:	ldp  x0, x1, [sp], #16
	eret

_kernel_entry:
	msr  cpacr_el1, xzr /* FP access traps within the kernel */
	isb
	sub  sp,  sp,  #FRAME_SIZE
	mov  x0,  sp
	bl _ZN6Kernel24main_handle_kernel_entryERN6Genode9Cpu_stateE


.section .text

	/*******************************
	 ** idle loop for idle thread **
	 *******************************/

	.global idle_thread_main
	idle_thread_main:
	wfi
	b idle_thread_main


	/*****************************
	 ** kernel to userland switch **
	 *******************************/

	.global kernel_to_user_context_switch
	kernel_to_user_context_switch:
	mov  sp, x1               /* reset stack */
	add  x1, x0, #8*31
	ldp  x2, x3, [x1], #16+8  /* load sp, ip, skip esr_el1 */
	ldp  x4, x5, [x1], #16+8  /* load pstate, mdscr_el1, skip exception_type */
	msr  sp_el0,   x2
	msr  elr_el1,  x3
	msr  spsr_el1, x4
	msr  mdscr_el1, x5
	ldr  x3,  [x1]
	msr  tpidr_el0, x3
	mov  x2,  #CPACR_FP_ON    /* the thread's FP state is in the registers */
	msr  cpacr_el1, x2
	add  x0,  x0,  #8
	ldp  x1,  x2,  [x0], #16
	ldp  x3,  x4,  [x0], #16
	ldp  x5,  x6,  [x0], #16
	ldp  x7,  x8,  [x0], #16
	ldp  x9,  x10, [x0], #16
	ldp  x11, x12, [x0], #16
	ldp  x13, x14, [x0], #16
	ldp  x15, x16, [x0], #16
	ldp  x17, x18, [x0], #16
	ldp  x19, x20, [x0], #16
	ldp  x21, x22, [x0], #16
	ldp  x23, x24, [x0], #16
	ldp  x25, x26, [x0], #16
	ldp  x27, x28, [x0], #16
	ldp  x29, x30, [x0]
	ldr  x0,  [x0, #-29*8]
	eret


	/*************************************************
	 ** SIMD & FP state of a thread, see fpu_owner.h **
	 *************************************************/

	/* x0: Board::Cpu::Context::Fpu, FP access traps again afterwards */
	.global kernel_fpu_save
	kernel_fpu_save:
	mov  x1, #CPACR_FP_ON
	msr  cpacr_el1, x1
	isb
	stp  q0,  q1,  [x0], #32
	stp  q2,  q3,  [x0], #32
	stp  q4,  q5,  [x0], #32
	stp  q6,  q7,  [x0], #32
	stp  q8,  q9,  [x0], #32
	stp  q10, q11, [x0], #32
	stp  q12, q13, [x0], #32
	stp  q14, q15, [x0], #32
	stp  q16, q17, [x0], #32
	stp  q18, q19, [x0], #32
	stp  q20, q21, [x0], #32
	stp  q22, q23, [x0], #32
	stp  q24, q25, [x0], #32
	stp  q26, q27, [x0], #32
	stp  q28, q29, [x0], #32
	stp  q30, q31, [x0], #32
	mrs  x1, fpsr
	str  x1, [x0], #8
	mrs  x1, fpcr
	str  x1, [x0]
	msr  cpacr_el1, xzr
	isb
	ret

	/* x0: Board::Cpu::Context::Fpu, FP access stays on for the exit */
	.global kernel_fpu_load
	kernel_fpu_load:
	mov  x1, #CPACR_FP_ON
	msr  cpacr_el1, x1
	isb
	ldp  q0,  q1,  [x0], #32
	ldp  q2,  q3,  [x0], #32
	ldp  q4,  q5,  [x0], #32
	ldp  q6,  q7,  [x0], #32
	ldp  q8,  q9,  [x0], #32
	ldp  q10, q11, [x0], #32
	ldp  q12, q13, [x0], #32
	ldp  q14, q15, [x0], #32
	ldp  q16, q17, [x0], #32
	ldp  q18, q19, [x0], #32
	ldp  q20, q21, [x0], #32
	ldp  q22, q23, [x0], #32
	ldp  q24, q25, [x0], #32
	ldp  q26, q27, [x0], #32
	ldp  q28, q29, [x0], #32
	ldp  q30, q31, [x0], #32
	ldr  x1, [x0], #8
	msr  fpsr, x1
	ldr  x1, [x0]
	msr  fpcr, x1
	ret
