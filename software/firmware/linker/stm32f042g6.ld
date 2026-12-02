ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);
_Min_Heap_Size = 0;
_Min_Stack_Size = 1024;

_flash_origin = DEFINED(__ota_application) ? 0x08001800 : 0x08000000;
_flash_length = DEFINED(__ota_loader) ? 0x17d8 : (DEFINED(__ota_application) ? 12K : 24K);
_ram_origin = (DEFINED(__ota_loader) || DEFINED(__ota_application)) ? 0x200000d0 : 0x20000000;
__ota_owner_key = 0x080017e0;

MEMORY
{
  FLASH (rx)  : ORIGIN = _flash_origin, LENGTH = _flash_length
  LOADER_ID (r) : ORIGIN = 0x080017d8, LENGTH = 8
  RAM   (xrw) : ORIGIN = _ram_origin, LENGTH = 0x20001800 - _ram_origin
}

PHDRS
{
  flash PT_LOAD FLAGS(5);
  ramfunc PT_LOAD FLAGS(5);
  ram PT_LOAD FLAGS(6);
  loader_id PT_LOAD FLAGS(4);
}

SECTIONS
{
  /* Keep the relocated SRAM vectors and release out of startup's RAM ranges. */
  __ram_vectors = 0x20000000;
  __boot_release = 0x200000c0;

  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } > FLASH :flash

  .text :
  {
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.glue_7)
    *(.glue_7t)
    KEEP(*(.init))
    KEEP(*(.fini))
    . = ALIGN(4);
    _etext = .;
  } > FLASH :flash

  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } > FLASH :flash

  .ARM.extab :
  {
    *(.ARM.extab* .gnu.linkonce.armextab.*)
  } > FLASH :flash

  .ARM.exidx :
  {
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
  } > FLASH :flash

  .preinit_array :
  {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array*))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } > FLASH :flash

  .init_array :
  {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    PROVIDE_HIDDEN(__init_array_end = .);
  } > FLASH :flash

  .fini_array :
  {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT(.fini_array.*)))
    KEEP(*(.fini_array*))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } > FLASH :flash

  .ramfunc :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.ramfunc*)
    . = ALIGN(4);
  } > RAM AT > FLASH :ramfunc

  .data :
  {
    . = ALIGN(4);
    _data_start = .;
    *(.data)
    *(.data*)
    /* Keep a flash load address for objcopy's gap fill on an empty .data. */
    . = MAX(., _data_start + 4);
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > FLASH :ram

  _sidata = SIZEOF(.ramfunc) ? LOADADDR(.ramfunc) : LOADADDR(.data);

  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    _sbss = .;
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
    __bss_end__ = _ebss;
  } > RAM :NONE

  ._user_heap_stack (NOLOAD) :
  {
    . = ALIGN(8);
    PROVIDE(end = .);
    PROVIDE(_end = .);
    . += _Min_Heap_Size;
    . += _Min_Stack_Size;
    . = ALIGN(8);
    _ram_used_end = .;
  } > RAM :NONE

  _flash_used_end = LOADADDR(.data) + SIZEOF(.data);
  ASSERT(_flash_used_end <= ORIGIN(FLASH) + LENGTH(FLASH), "flash budget exceeded")
  ASSERT(_ram_used_end <= 0x20001000, "RAM budget exceeded")
  ASSERT(SIZEOF(.isr_vector) == 0xc0, "STM32F042 vector table size changed")

  .ota_identity :
  {
    KEEP(*(.ota_identity))
  } > LOADER_ID :loader_id
  ASSERT(!DEFINED(__ota_loader) || SIZEOF(.ota_identity) == LENGTH(LOADER_ID), "missing OTA loader identity")

  /DISCARD/ :
  {
    *(.note.GNU-stack)
  }
}
