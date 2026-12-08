/* HTTPS client blob: the freed Kartina TV block of module m9 */
fw_malloc = 0x80387240; fw_free = 0x803871f8; diag_printf = 0x803861ac;
fw_socket = 0x80399634; fw_connect = 0x80399258; fw_write = 0x80397880; fw_read = 0x803978ac; fw_close = 0x80397aec;
fw_gethostbyname = 0x803c6e98;
fw_http_get = 0x88234134; fw_popup_close = 0x87ff85ec;
fw_setsockopt = 0x80398a7c; fw_task_create = 0x8035d948; fw_sleep = 0x8035d460;
fw_web_handler = 0x83be855c; fw_web_send = 0x83be7f9c;
fw_upd_opener = 0x88217014; fw_upd_reader = 0x88216e8c;
fw_ir_read = 0x803459e4; fw_fopen = 0x8038d8f0; fw_fclose = 0x8038d9f4; fw_fread = 0x80389c08; fw_sys_save = 0x88276c2c;
fw_nvm_read = 0x80343e60; fw_sys_set = 0x88272a08;
ENTRY(tls_entry)
SECTIONS {
  . = 0x881CA498;
  .text : { KEEP(*(.text.a_entry)) *(.text .text.*) }
  .rodata : { *(.rodata .rodata.*) *(.data .data.*) *(.sdata .sdata.*) }
  _end_load = .;
  .bss : { *(.bss .bss.* .sbss .sbss.* COMMON) }
  _end = .;
  ASSERT(_end <= 0x881E05B4, "does not fit the Kartina block")
  /DISCARD/ : { *(.reginfo) *(.MIPS.abiflags) *(.comment) *(.pdr) *(.gnu.attributes) *(.mdebug*) *(.eh_frame) }
}
