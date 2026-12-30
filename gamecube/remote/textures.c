// TPL_OpenTPLFromMemory fixes up offsets in place. These arrays live in RAM
// at the original .rodata addresses. GCC emits them in reverse order.
unsigned char logo_tpl[] __attribute__((aligned(32))) = {
#embed "logo.tpl"
};
unsigned char font_tpl[] __attribute__((aligned(32))) = {
#embed "font.tpl"
};
