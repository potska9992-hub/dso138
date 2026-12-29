ENTRY(reset)
MEMORY { RAM (rwx) : ORIGIN = 0x20000A00, LENGTH = 0x5000 - 0xA00 }
_estack = 0x20005000;
SECTIONS
{
  .most 0x20000000 (NOLOAD) : { *(.most) }
  .text : { KEEP(*(.vec)) *(.text*) *(.rodata*) *(.ARM.exidx*) . = ALIGN(4); _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM
  _sidata = _sdata;
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  ASSERT(_estack - _ebss >= 1024, "мало места под стек")
}
