ENTRY(reset)
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 56K
  RAM   (rwx) : ORIGIN = 0x200008C0, LENGTH = 0x5000 - 0x8C0
}
_estack = ORIGIN(RAM) + LENGTH(RAM);
SECTIONS
{
  .most 0x20000000 (NOLOAD) : { *(.most) }
  .most2 0x20000880 (NOLOAD) : { *(.most2) }
  .text : { KEEP(*(.vec)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .ARM.exidx : { *(.ARM.exidx*) . = ALIGN(4); } > FLASH
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  _sidata = LOADADDR(.data);
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  ASSERT(_estack - _ebss >= 2000, "мало места под стек")
}
