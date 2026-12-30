/* Interleave the backup-specific DI routines with the shared payload code.
   Keep ogc.ld's early assembly and C runtime groups ahead of the application. */
.text :
{
    *(.text)
    *(.text.__do_global_dtors_aux .text.frame_dummy .text.__crtmain)
    *gfx.o(.text.*)
    *(.text.dvd_custom_close)
    *(.text.dvd_write_chunk)
    *(.text.dvd_read)
    *(.text.dvd_read_yield)
    *(.text.dvd_custom_status)
    *(.text.dvd_custom_rename)
    *(.text.dvd_custom_open)
    *(.text.dvd_custom_bypass)
    *(.text.dvd_leave_bypass)

    *gc_dvd.o(.text.*)
    *backup_video.o(.text.*)
    *(.text.backup_log)
    *(.text.dump_thread)
    *(.text.check_disc)
    *(.text.draw_progress)
    *(.text.gfx_init)
    *(.text.backup_menu)
}
.rodata :
{
    *(.rodata)
    *(.rodata.font_tpl)
    *(.rodata.logo_tpl)
    *titles.o(.rodata.str1.4)
    *(.rodata.video_init.str1.4)
    *(.rodata.titles)
    *(.rodata.floats)
    *(.rodata.cst4)
    *(.rodata.backup_menu)
}
.sdata :
{
    *(.sdata)
    *(.sdata.title_count)
    *(.sdata.text_margin)
    *(.sdata.char_width)
    *(.sdata.dvd)
    *(.sdata.__myArena1Hi)
    *(.sdata.worker)
}
.sbss :
{
    *(.sbss)
    *(.sbss.fb)
    *(.sbss.rmode)
    *(.sbss.error_message)
    *(.sbss.state)
    *(.sbss.checksum)
    *(.sbss.started)
    *(.sbss.eta)
    *(.sbss.dump_start)
    *(.sbss.bytes_written)
    *(.sbss.bytes_read)
    *(.sbss.output_fd)
}
