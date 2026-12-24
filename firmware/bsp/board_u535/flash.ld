/* STM32U535CB, 128 KB flash. The last 16 KB hold the calibrations. */
ENTRY(Reset_Handler)
_estack = ORIGIN(RAM) + LENGTH(RAM);
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 112K
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 192K
}
SECTIONS
{
  .isr_vector : { . = ALIGN(8); KEEP(*(.isr_vector)) } > FLASH
  .text : { *(.text*) *(.glue_7*) *(.eh_frame) KEEP(*(.init)) KEEP(*(.fini)) . = ALIGN(8); _etext = .; } > FLASH
  .rodata : { *(.rodata*) . = ALIGN(8); } > FLASH
  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
  .ARM.exidx : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } > FLASH
  .init_array : {
    PROVIDE_HIDDEN(__preinit_array_start = .); KEEP(*(.preinit_array*)) PROVIDE_HIDDEN(__preinit_array_end = .);
    PROVIDE_HIDDEN(__init_array_start = .); KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array*)) PROVIDE_HIDDEN(__init_array_end = .);
    PROVIDE_HIDDEN(__fini_array_start = .); KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array*)) PROVIDE_HIDDEN(__fini_array_end = .);
    . = ALIGN(8);
  } > FLASH
  _sidata = LOADADDR(.data);
  .data : { . = ALIGN(8); _sdata = .; *(.data*) *(.RamFunc*) . = ALIGN(8); _edata = .; } > RAM AT> FLASH
  .bss (NOLOAD) : { . = ALIGN(8); _sbss = .; __bss_start__ = _sbss; *(.bss*) *(COMMON) . = ALIGN(8); _ebss = .; __bss_end__ = _ebss; } > RAM
  .stack (NOLOAD) : { . = ALIGN(8); PROVIDE(end = .); PROVIDE(_end = .); . = . + 0x1000; . = ALIGN(8); } > RAM
  /DISCARD/ : { *(.note.GNU-stack) }
}
