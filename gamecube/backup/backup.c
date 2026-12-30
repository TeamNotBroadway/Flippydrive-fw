// FlippyDrive 1.4.6 GameCube disc backup utility. See symbols.tsv for DOL addresses.
#include <gccore.h>
#include <ogc/timesupp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

#include "cubeboot/flippy_sync.h"
#include "gfx.h"
#include "video.h"
#include "titles.h"

int dvd_write_chunk(char *src, u32 offset, u32 len, u32 fd);
int dvd_read_id(void);
unsigned dvd_get_error(void);
void dvd_reset(void);
int dvd_read_yield(void *dst, unsigned len, uint64_t offset, unsigned fd);
int dvd_custom_rename(const char *old_path, const char *new_path);
void dvd_leave_bypass(void);

extern u8 logo_tpl[], font_tpl[];
extern const int char_width, text_margin;

enum {
    DISC_BYTES = 0x57058000,
    READ_BYTES = 0x28000,
    WRITE_BYTES = 0x2800,
    BATCH_BYTES = 133 * READ_BYTES
};

_Static_assert(DISC_BYTES == 67 * BATCH_BYTES, "disc geometry");
_Static_assert(BATCH_BYTES == 2128 * WRITE_BYTES, "write geometry");

typedef struct {
    u8 id[6], disc, revision;
    u8 reserved[20];
    u32 magic;
    char title[0x400];
    u8 metadata[0x3c];
    u32 disc_count;
} disc_header_t;
_Static_assert(sizeof(disc_header_t) == 0x460, "disc header including BI2 fields");

enum screen { INSERT, CHECK, READY, OPEN, DUMP, VERIFY, COMPLETE, FAILED };

u8 output_fd;
u32 bytes_read, bytes_written;
u64 dump_start, eta;
u8 started;
u32 checksum;
volatile enum screen state;
const char *error_message;
lwp_t worker = (lwp_t)-1;

static char path[256], disc_name[256], result[40];
static u64 first_log;
static texture_t logo, font;
static char *buffer;
static u8 stack[0x8000] __attribute__((aligned(8)));
static char message[256], line[280];
static GCN_ALIGNED(disc_header_t) header;

int backup_log(const char *fmt, ...) {
    if (!first_log)
        first_log = gettime();
    u32 level = IRQ_Disable();
    va_list args;
    va_start(args, fmt);
    vsprintf(message, fmt, args);
    va_end(args);
    int len = sprintf(line, "(%f): %s", (float)diff_usec(first_log, gettime()) / 1000.0, message);
    write(2, line, len);
    IRQ_Restore(level);
    return len;
}

// Fallback mode alternates between the physical drive and FlippyDrive file I/O.
// A batch occupies all memory above 0x80338000, ending at 0x81800000.
// These GCC hints reproduce the two return sequences and the write loop's
// block order in devkitPPC r47.1. They are code generation settings only.
void *dump_thread(void *arg) {
    (void)arg;
    u32 remaining = DISC_BYTES;
    GCN_ALIGNED(file_status_t) status;

    for (;;) {
        backup_log("Read cycle...\n");
        dvd_custom_bypass();
        udelay(100000);
        dvd_reset();
        int id_error = dvd_read_id();
        if (__builtin_expect_with_probability((id_error | (int)dvd_get_error()) == 0, 1, 0.88)) {
            backup_log("Read starting...\n");
        } else {
            backup_log("Failed to read disc ID: %08X\n", id_error);
            error_message = "Failed to read disc ID on bypass";
            return NULL; // Unlike the read error below, no state change here.
        }

        for (int i = 0; i < 133; i++) {
            u32 pos = i * READ_BYTES;
            int error = dvd_read_yield(buffer + pos, READ_BYTES, bytes_read, 0);
            if (__builtin_expect_with_probability(error != 0, 1, 0.0637)) {
                backup_log("Failed to read disc: %d\n", i);
                error_message = "Failed to read disc";
                state = FAILED;
                return NULL;
            }
            bytes_read += READ_BYTES;
            checksum = crc32(checksum, (const Bytef *)buffer + pos, READ_BYTES);
            LWP_YieldThread();
        }
        backup_log("Read done\n");
        dvd_leave_bypass();
        udelay(10000);
        LWP_YieldThread();

        backup_log("Write starting...\n");
        u32 base = bytes_read - BATCH_BYTES;
        for (u32 pos = 0; __builtin_expect_with_probability(pos < BATCH_BYTES, 1, 0.9999);
             pos += WRITE_BYTES) {
            dvd_write_chunk(buffer + pos, base + pos, WRITE_BYTES, output_fd);
            dvd_custom_status(&status);
            if (status.result) {
                backup_log("Failed to write file: %d\n", status.result);
                error_message = "Failed to open output file";
                state = FAILED;
                break; // Original leaves just this write loop on failure.
            }
            bytes_written += WRITE_BYTES;
            remaining -= WRITE_BYTES;
            if (__builtin_expect_with_probability(remaining == 0, 1, 0.0001)) {
                dvd_custom_close(output_fd);
                state = VERIFY;
                return NULL;
            }
        }
        backup_log("Write done\n");
        LWP_YieldThread();
    }
}

bool check_disc(void) {
    backup_log("Checking disc...\n");
    dvd_custom_bypass();
    udelay(100000);
    dvd_reset();
    unsigned id_error = dvd_read_id();
    // A slight bias on the ID and disc-count checks reproduces the release's
    // block order and register saves with devkitPPC r47.1.
    if (__builtin_expect_with_probability((id_error | dvd_get_error()) != 0, 0, 0.505)) {
        backup_log("Failed to read disc ID: %08X\n", id_error);
        error_message = "Failed to read disc ID on bypass";
        return false;
    }

    dvd_read(&header, sizeof header, 0, 0);
    if (header.magic != 0xc2339f3d) {
        backup_log("Invalid disc header magic: %08X\n", header.magic);
        error_message = "Invalid disc header magic";
        return false;
    }

    if (__builtin_expect_with_probability(header.disc_count > 1, 1, 0.505))
        snprintf(disc_name, sizeof disc_name, "%s (v1.%02d) (Disc %d)",
                 header.title, header.revision, header.disc);
    else
        snprintf(disc_name, sizeof disc_name, "%s (v1.%02d)", header.title, header.revision);

    size_t len = strlen(disc_name);
    for (size_t i = 0; i < len; ++i) {
        // The release checks for a slash separately even though it is in the list.
        if (strchr("<>:\"/\\|?*", disc_name[i]))
            disc_name[i] = '-';
        if (disc_name[i] == '/')
            disc_name[i] = '-';
    }
    dvd_leave_bypass();
    udelay(10000);
    return true;
}

static inline double progress_mb(void) {
    return (bytes_written + bytes_read) * 0.5f / 1024.0 / 1024.0;
}

void draw_progress(void) {
    double mb = progress_mb();
    double width = mb / 1392.0 * 340;
    char text[16];
    int n = sprintf(text, "ETA %u:%02u", (u8)(eta / 60), (unsigned)(eta % 60));
    draw_textf(rmode->fbWidth - (n * char_width + 132), 200, font, 0xff, 0.8f, text);
    draw_textf(150, 262, font, 0xff, 0.8f, "(%.uMB/1392MB)", (u16)mb);
    draw_rect(149, 224, 340, 30, 0xaaaaaaff);
    draw_rect(149, 224, width, 30, 0xff);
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

void backup_menu(void) {
    gfx_init();
    buffer = (char *)0x80338000;
    memset(buffer, 0, BATCH_BYTES);
    backup_log("FlippyDrive Backup Utility\n");
    backup_log("Arena high: %p\n", SYS_GetArenaHi());
    backup_log("Arena low: %p\n", SYS_GetArenaLo());
    backup_log("Dump buffer: %p\n", buffer);

    const char *label = "backup";
    const int width = strlen(label) * char_width;
    for (u32 frame = 0;; frame++) {
        PAD_ScanPads();
        u32 down = PAD_ButtonsDown(0);
        enum screen current = state;
        switch (current) {
        case CHECK:
            state = current = check_disc() ? READY : FAILED;
            break;
        case OPEN: {
            GCN_ALIGNED(file_status_t) status;
            strcpy(path, "/");
            strcat(path, disc_name);
            strcat(path, ".iso");
            dvd_custom_open(path, 0, IPC_FILE_FLAG_WRITE | IPC_FILE_FLAG_DISABLECACHE |
                                     IPC_FILE_FLAG_DISABLEFASTSEEK);
            dvd_custom_status(&status);
            if (status.result) {
                backup_log("Failed to open file: %d\n", status.result);
                error_message = "Failed to open output file";
                state = current = FAILED;
                break;
            }
            output_fd = status.fd;
            bytes_read = 0;
            bytes_written = 0;
            checksum = 0;
            dump_start = gettime();
            started = 1;
            LWP_CreateThread(&worker, dump_thread, NULL, stack, sizeof stack, 12);
            state = current = DUMP;
            break;
        }
        case DUMP:
            if (frame % 60 == 0) {
                double mb = progress_mb();
                double seconds = ticks_to_secs(gettime() - dump_start);
                eta = seconds * 1392.0 / mb - seconds;
                backup_log("Dumping... %fMB/%fMB ETA %u:%02u\n", mb, 1392.0,
                           (u8)(eta / 60), (unsigned)(eta % 60));
                // The worker may have finished or failed while we logged progress.
                current = state;
            }
            break;
        case VERIFY:
            backup_log("CRC: %08X\n", checksum);
            strcpy(result, "FAIL/UNKNOWN");
            for (int i = 0; (u32)i < title_count; i++) {
                if (titles[i].crc == checksum) {
                    char new_path[256];
                    strcpy(result, "PASS");
                    strcpy(new_path, "/");
                    strcat(new_path, titles[i].title);
                    strcat(new_path, ".iso");
                    dvd_custom_rename(path, new_path);
                    break;
                }
            }
            state = current = COMPLETE;
            break;
        default:
            break;
        }

        if (current == FAILED)
            set_clear_color(235, 130, 130);
        else
            set_clear_color(255, 255, 255);
        frame_begin();
        draw_texture(40, 30, logo);
        switch (state) {
        case INSERT:
            if (down & PAD_BUTTON_A) {
                draw_textf(150, 196, font, 0xff, 1, "Checking Disc...");
                state = CHECK;
            } else {
                draw_textf(150, 196, font, 0xff, 1, "Please insert a Disc...");
                draw_textf(150, 236, font, 0xff, 1, "Press A to continue");
                draw_textf(150, 256, font, 0xff, 1, "Press Start to exit");
            }
            if (down & PAD_BUTTON_START)
                exit(0);
            break;
        case READY:
            draw_textf(150, 196, font, 0xff, 1, "Disc Ready...");
            draw_textf(150, 236, font, 0xff, 1, "Press X to dump in fallback mode");
            draw_textf(150, 256, font, 0xff, 1, "Press Z to dump in fast mode (DISABLED)");
            draw_textf(30, rmode->xfbHeight - (text_margin + 24), font, 0xff, 0.8f, disc_name);
            if (down & PAD_BUTTON_X)
                state = OPEN;
            break;
        case DUMP:
            draw_textf(150, 196, font, 0xff, 1, "Dumping Disc...");
            draw_progress();
            draw_textf(30, rmode->xfbHeight - (text_margin + 24), font, 0xff, 0.8f, disc_name);
            break;
        case COMPLETE:
            draw_textf(150, 196, font, 0xff, 1, "Dump complete!");
            draw_textf(150, 216, font, 0xff, 1, "%s", result);
            draw_textf(150, 236, font, 0xff, 1, "Press X to continue");
            if (down & PAD_BUTTON_X)
                state = INSERT;
            break;
        case FAILED:
            draw_textf(150, 196, font, 0xff, 1, "Disc failed to read...");
            draw_textf(150, 216, font, 0xff, 1, "%s", error_message);
            draw_textf(150, 236, font, 0xff, 1, "Press Start to exit");
            if (down & PAD_BUTTON_START)
                exit(1);
            break;
        default:
            break;
        }
        draw_textf(rmode->fbWidth - (width + 30), rmode->xfbHeight - (text_margin + 24),
                   font, 0xff, 0.8f, label);
        frame_end();
    }
}

int main(void) {
    PAD_Init();
    PAD_ScanPads();
    backup_menu();
}
