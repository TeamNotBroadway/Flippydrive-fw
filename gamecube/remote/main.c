// FlippyDrive 1.4.6 remote.dol. State and function names are inferred.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <gccore.h>
#include <ogc/timesupp.h>

#include "gfx.h"
#include "video.h"
#include "remote.h"

extern u8 font_tpl[], logo_tpl[];
extern int text_margin, char_width;

enum { NET_STAGE = 7, NET_FAILURE = 8 };

enum menu_state {
    CONNECTING, CONNECTED, SWITCHING, REMOTE, ERROR_SCREEN, REBOOT
};

enum menu_state state;
const char *message = "(null)";
const char *detail = "(null)";

static flippydrive_net_status_t net;
static u64 start_time;
static texture_t logo, font;
static char log_text[256];
static char log_line[280];

int log_printf(const char *fmt, ...) {
    if (!start_time)
        start_time = gettime();

    u32 level = IRQ_Disable();
    va_list args;
    va_start(args, fmt);
    vsprintf(log_text, fmt, args);
    va_end(args);
    int len = sprintf(log_line, "(%f): %s",
                      (float)diff_usec(start_time, gettime()) / 1000.0, log_text);
    write(2, log_line, len);
    IRQ_Restore(level);
    return len;
}

void gfx_init(void) {
    TPLFile logo_file, font_file;
    video_init();
    VIDEO_WaitVSync();
    if (rmode->viTVMode & VI_NON_INTERLACE)
        VIDEO_WaitVSync();
    TPL_OpenTPLFromMemory(&logo_file, logo_tpl, 0x6440);
    logo = texture_load(&logo_file, 0);
    TPL_OpenTPLFromMemory(&font_file, font_tpl, 0xf040);
    font = texture_load(&font_file, 0);
}

void remote_menu(void) {
    gfx_init();
    char version[20] = { 0 };
    strcpy(version, "v0.0.0");
    int width = strlen(version) * char_width;
    while (1) {
        PAD_ScanPads();
        u32 down = PAD_ButtonsDown(0);

        // A request is issued a frame after the A-button prompt changes.
        if (state == SWITCHING) {
            if (!dvd_enter_remote()) {
                state = REMOTE;
            } else {
                message = "Network failed, check server settings...";
                detail = "Failed to swap to remote access mode";
                state = ERROR_SCREEN;
            }
        }
        if (state == ERROR_SCREEN)
            set_clear_color(235, 130, 130);
        else
            set_clear_color(255, 255, 255);
        frame_begin();
        draw_texture(40, 30, logo);
        switch (state) {
        case CONNECTING:
            dvd_custom_net_status(&net);
            if (net.net_status & NET_FAILURE) {
                message = "Network failed, check server/settings...";
                switch (net.net_status & NET_STAGE) {
                case 1: detail = "Connecting to network failed!"; break;
                case 2: detail = "Setting IP address failed!"; break;
                case 3: detail = "Connecting to server failed!"; break;
                }
                log_printf("Network failed: 0x%02x\n", net.net_status);
                state = ERROR_SCREEN;
            } else {
                switch (net.net_status & NET_STAGE) {
                case 0: draw_textf(150, 196, font, 0xff, 1, "Connecting to network..."); break;
                case 1: draw_textf(150, 196, font, 0xff, 1, "Setting IP address..."); break;
                case 2: draw_textf(150, 196, font, 0xff, 1, "Connecting to server..."); break;
                }
                // This comparison uses the entire byte, including its high bits.
                if (net.net_status == 3)
                    state = CONNECTED;
            }
            break;
        case CONNECTED:
            if (down & PAD_BUTTON_A) {
                draw_textf(150, 196, font, 0xff, 1, "Switching to Remote...");
                state = SWITCHING;
            } else {
                draw_textf(150, 196, font, 0xff, 1, "Network is connected!");
                draw_textf(150, 236, font, 0xff, 1, "Press A to continue");
                draw_textf(150, 256, font, 0xff, 1, "Press Start to exit");
            }
            if (down & PAD_BUTTON_START)
                exit(0);
            break;
        case REMOTE: {
            char reads[64], writes[64];
            dvd_custom_net_status(&net);
            sprintf(reads, "Sectors Read: %u", remote_sector_count(&net, 0));
            sprintf(writes, "Sectors Written: %u", remote_sector_count(&net, 1));
            draw_textf(150, 196, font, 0xff, 1, "Network Status:");
            draw_textf(150, 236, font, 0xff, 1, reads);
            draw_textf(150, 256, font, 0xff, 1, writes);
            draw_textf(150, 296, font, 0xff, 1, "Press Z to exit");
            if (net.net_status & NET_FAILURE) {
                message = "Remote Access complete...";
                detail = "Network disconnected!";
                state = ERROR_SCREEN;
            }
            // A simultaneous Z press overrides a disconnect.
            if (down & PAD_TRIGGER_Z)
                state = REBOOT;
            break;
        }
        case REBOOT:
            draw_textf(150, 196, font, 0xff, 1, "Rebooting...");
            exit(0);
        case ERROR_SCREEN:
            draw_textf(150, 196, font, 0xff, 1, "%s", message);
            draw_textf(150, 216, font, 0xff, 1, "%s", detail);
            draw_textf(150, 236, font, 0xff, 1, "Press Start to exit");
            if (down & PAD_BUTTON_START)
                exit(1);
            break;
        default:
            break;
        }
        draw_textf(rmode->fbWidth - (width + 30), rmode->xfbHeight - (text_margin + 24),
                   font, 0xff, 0.8f, version);
        frame_end();
    }
}

int main(void) {
    PAD_Init();
    PAD_ScanPads();
    remote_menu();
}
