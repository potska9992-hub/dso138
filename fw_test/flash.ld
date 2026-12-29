ENTRY(reset)
MEMORY { FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 56K  RAM (rwx) : ORIGIN = 0x20000A00, LENGTH = 0x5000 - 0xA00 }
_estack = 0x20005000;
SECTIONS
{
  .most 0x20000000 (NOLOAD) : { *(.most) }
  .text : { KEEP(*(.vec)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .ARM.exidx : { *(.ARM.exidx*) . = ALIGN(4); } > FLASH
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  _sidata = LOADADDR(.data);
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  ASSERT(_estack - _ebss >= 1024, "мало места под стек")
}
