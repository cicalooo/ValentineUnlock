SECTIONS {
  . = 0;
  .blob : { *(.ctl) *(.text*) *(.rodata*) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
