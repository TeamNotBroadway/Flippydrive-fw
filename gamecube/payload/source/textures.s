# TPLs built from the font and logo PNGs by gamecube/textures.mk.
# The assembler locates them on the -I path. These start the application's .rodata.

	.section .rodata.font_tpl,"a"
	.balign 32
	.globl font_tpl
font_tpl:			# 960x16 RGBA8: one row of glyphs, ' ' to DEL
	.incbin "font.tpl"

	.section .rodata.logo_tpl,"a"
	.balign 32
	.globl logo_tpl
logo_tpl:			# 380x32 or 400x32 RGB5A3
	.incbin "logo.tpl"
