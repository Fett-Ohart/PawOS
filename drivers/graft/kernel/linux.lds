/* How the Linux side is joined into one piece before the conversion */
SECTIONS
{
	.text : { *(.text .text.* .init.text .exit.text .sched.text .spinlock.text .noinstr.text .cpuidle.text .ref.text .meminit.text) }
	.rodata : { __start_rodata = .; *(.rodata .rodata.* .init.rodata .data.rel.ro .data.rel.ro.* __dyndbg_classes)
		. = ALIGN(8);
		__param_start = .;
		*(__param)
		__param_end = .;
		. = ALIGN(8);
		__initcalls_start = .;
		*(.initcallearly.init) *(.initcall0.init) *(.initcall0s.init) *(.initcall1.init) *(.initcall1s.init)
		*(.initcall2.init) *(.initcall2s.init) *(.initcall3.init) *(.initcall3s.init) *(.initcall4.init) *(.initcall4s.init)
		*(.initcall5.init) *(.initcall5s.init) *(.initcallrootfs.init) *(.initcall6.init) *(.initcall6s.init) *(.initcall7.init) *(.initcall7s.init)
		__initcalls_end = .;
		__exitcalls_start = .;
		*(.exitcall.exit)
		__exitcalls_end = .;
		__end_rodata = .;
	}
	.data : {
		*(.data .data.once .data..once .data..read_mostly .data..cacheline_aligned .data..ro_after_init .data.rel .data.rel.local .data.rel.* .init.data .init.data.* .exit.data .data..shared_aligned)
		. = ALIGN(4096);
		__per_cpu_start = .;
		*(.data..percpu..first) *(.data..percpu .data..percpu.*  .data..percpu..*)
		. = ALIGN(64);
		__per_cpu_end = .;
	}
	.bss : { *(.bss .bss.* COMMON) }
	/DISCARD/ : { *(.modinfo .discard .discard.* .export_symbol .note* .comment __ex_table .altinstructions .altinstr_replacement .altinstr_aux .init.setup .eh_frame .rela.eh_frame ___ksymtab* __ksymtab* .smp_locks __bug_table .static_call*) }
}
