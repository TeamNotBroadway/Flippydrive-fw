#include <stdio.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "pico/multicore.h"
#include "pico/util/queue.h"
#include "pico/mutex.h"
#include "hardware/i2c.h"
#include "hardware/structs/padsbank0.h"
#include "ioexp.h"
#include "main_ode.h"
#include "log.h"
#include "pico/sem.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include <string.h>
#include "ff.h"
#include "diskio.h"
#include <strings.h>
#include "pico/runtime.h"
#include "flippy.h"
#include <stdint.h>
#include <stdbool.h>
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/watchdog.h"
#include "hardware/gpio.h"
#include "hardware/structs/sio.h"
#include "hardware/watchdog.h"
#include "pico/critical_section.h"
// The drive-interface side of core 0. Names are ours.

#define DI_PIN_DSTRB 28
#define DI_PIN_DIR 27

extern uint32_t di_error_status;
extern uint di_sm;
extern uint di_offset;
extern semaphore_t di_sem;

static inline void di_sm_stop(void)
{
    pio_sm_set_enabled(pio0, di_sm, false);
    gpio_put(DI_PIN_DSTRB, 1);
    gpio_set_dir(DI_PIN_DSTRB, GPIO_OUT);
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_SIO);
    pio_sm_drain_tx_fifo(pio0, di_sm);
    pio_sm_clear_fifos(pio0, di_sm);
    pio_sm_restart(pio0, di_sm);
}

static inline void di_sm_start(void)
{
    pio_sm_exec_wait_blocking(pio0, di_sm, pio_encode_set(pio_x, 8) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, di_sm, pio_encode_set(pio_y, 2) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, di_sm, pio_encode_jmp(di_offset) | pio_encode_sideset(1, 1));
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_PIO0);
    pio_sm_set_enabled(pio0, di_sm, true);
}

extern uint8_t di_buffer[0x4000];
extern int di_dma_chan;

extern mutex_t bus_mutex;
extern volatile bool bus_released;
// FatFs disk glue: a FAT volume in flash, 0xd00 sectors of 4 KiB from 3 MiB in.
// mount_fat is our name.

#define FAT_SECTOR_SIZE 0x1000
#define FAT_SECTOR_COUNT 0xd00
#define FAT_FLASH_OFFSET 0x300000

static FATFS fs;
// inih handler for /config.ini. Names are ours.

extern int ini_result;
extern struct ipc_cfg_t ipc_cfg;
// RAM-resident DI worker (core 1), DI command handlers and flash write, first part. Names are ours.

extern uint di_sm;
extern uint di_offset;
extern uint32_t di_error_status;
extern semaphore_t di_sem;
extern mutex_t flash_mutex;
extern const struct pio_program ai_program;
extern uint ai_sm;
extern uint ai_offset;
extern DIR root_dir;
extern FIL di_file;
extern int di_dma_chan;
extern uint8_t di_state;
extern uint8_t root_dir_res;
extern uint8_t root_dir_open;
extern int mount_h2;
extern int mount_h1;
extern bool disc_valid(int v);
extern int di_dispatch(uint32_t a, uint32_t b, uint32_t c);
extern void di_setup(void);
void di_dma_irq(void);
void dma_irq0(void);
void di_gpio_irq(uint gpio, uint32_t events);
// RAM-resident DI GPIO IRQ handler and bypass-mode entry. Names are ours.
#define DI_PIN_BRK 21
#define DI_PIN_RESET 26
extern uint di_dir_sm_lo;
extern uint di_dir_sm_hi;
extern uint8_t di_state;
extern void bus_acquire(void);
extern void audio_reset(void);
extern void audio_dma_deinit(void);
extern void bypass_wait(void);

// Raw instructions: the original's bypass program, not decoded.
static const uint16_t bypass_instr[8] = {0xe02b, 0x209a, 0x201b, 0x2019, 0x2099, 0x4008, 0x0043, 0x209b};
extern const struct pio_program bypass_program;

static inline pio_sm_config bypass_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset, offset + 7);
    return c;
}
// RAM-resident DI commands: SEEK (0xAB), READ (0xA8) and WKF (0xDF). Names are ours.
extern uint8_t root_dir_res;
extern uint8_t net_stream_active;
extern bool disc_is_file(int v);
extern bool id_bitmap_test(uint8_t idx);
extern void di_stream_file(uint32_t len);
extern int di_stream_net(uint32_t addr, uint32_t len, uint sm, uint32_t fd);
// RAM-resident IPC command dispatcher (ESP link / SD file commands, jump table on a & 31). Names are ours.

#define DI_READ_ERROR DI_ERR_READ
#define DI_BAD_FD DI_ERR_BAD_HANDLE
extern uint8_t di_buffer[0x4000];
extern uint8_t root_dir_open;
extern void id_bitmap_set(uint32_t idx, int val);
extern int ini_parse_string(const char *str, int (*handler)(void *, const char *, const char *, const char *),
                            void *user);
extern int config_ini_handler(void *user, const char *section, const char *name, const char *value);

extern int req_status(uint8_t *buf, uint8_t arg);
extern int req_net_disable(void);
extern int req_net_status(uint8_t *buf);
extern int req_fs_info(uint8_t *buf);
extern int req_close(uint8_t arg);
extern int req_readdir(uint8_t *buf, uint8_t arg);
extern int req_open(struct fd_path_req *p);
extern int req_rename(struct fd_rename_req *p);
extern int req_write(uint8_t *p, uint8_t arg);
extern int req_config_set(struct ipc_cfg_t *p);
extern int req_presence(uint8_t *p);
extern int req_remote(uint8_t *p);
extern int req_unlink(struct fd_path_req *p);
extern int req_mkdir(struct fd_path_req *p);
extern void req_clear_busy(void);
extern uint8_t ipc_cfg_dirty;
extern uint8_t ipc_open_ro;
extern uint64_t di_file_size;

#define PUT(v)                                  \
    do {                                        \
        pio_sm_put_blocking(pio0, di_sm, (v));  \
        (void)gpio_get_all();                   \
    } while (0)

static inline void send_words(const uint32_t *p, const uint32_t *end)
{
    do {
        PUT(*p);
        p++;
    } while (p != end);
}
// Placeholders for functions main calls that are not decompiled yet, so the image links.
// They are not the original's behaviour (docs/HACKS.md).

// Raw instructions from the original's struct at 0x10093d10; not decoded to .pio source.
static const uint16_t ai_instr[10] = {0x2a96, 0x2a16, 0x2096, 0x8080, 0xe05f, 0x2a96, 0x2018, 0x6001, 0x2a98, 0x0086};
extern const struct pio_program ai_program;
extern uint ai_offset;
extern DIR root_dir;
extern FIL di_file;
extern int mount_h2, mount_h1;
extern uint32_t esp_dma_ch;
extern volatile uint32_t esp_remaining;
extern bool esp_booted;
extern uint8_t net_stream_active;
uint8_t ipc_cfg_dirty;
uint8_t ipc_open_ro;
extern int ini_result;
uint64_t di_file_size;
extern struct ipc_cfg_t ipc_cfg;
extern uint8_t id_bitmap[32];
// RAM-resident audio DMA IRQ handler, AUDIO_SRC_CONFIG command, bitmap helpers and DI PIO setup. Names are ours.

#define AUD_BUFS 9
#define AUD_CHUNK 0x1240
#define AUD_BUF_WORDS 0xff8
#define aud_pcm (*(uint32_t (*)[AUD_BUFS][AUD_BUF_WORDS])esp_rx.data)

extern volatile uint8_t aud_buf_state[AUD_BUFS];
extern volatile int aud_next_buf;
extern uint32_t aud_pos, aud_end, aud_cur_start, aud_cur_len, aud_loop_start, aud_last_len, aud_next_start, aud_next_len;
extern mutex_t aud_mutex;
extern uint di_sm, di_offset;
void audio_dma_start(int buf);
void audio_dma_init(void);
void di_ack_error(void);
extern volatile int aud_playing, aud_loop;
extern volatile int aud_enabled;
extern int aud_dma_a, aud_dma_b;
void audio_stop(void);

// Per-index bit table; the flag byte disables lookups (bit 0 of the table is treated as set).
extern uint8_t id_bitmap[];

// Three-instruction program on two state machines that drive the data pins' direction
// (sideset pindirs on GPIO 0-3 and 4-7).
static const uint16_t di_dir_instructions[] = {0x3e9a, 0x209b, 0x3e1b};
static const struct pio_program di_dir_program = {di_dir_instructions, 3, -1};

// The DI bus state machine; words and bytes of the commands go through it.
static const uint16_t di_instructions[] = {
    0x309a, 0x301b, 0x2019, 0x2099, 0x4008, 0x0042, 0x3019, 0x3099, 0x5008, 0x1086, 0x309b,
    0x3019, 0x6308, 0xf321, 0x6308, 0xb142, 0x10d2, 0x100c, 0xb042, 0x6308, 0x1353, 0x100b,
};
static const struct pio_program di_program = {di_instructions, 22, -1};

extern uint di_dir_sm_lo, di_dir_sm_hi;

static inline pio_sm_config di_dir_program_get_default_config(uint offset);
static inline pio_sm_config di_program_get_default_config(uint offset);
void bus_acquire(void);
void set_cmd_handler(int cmd, int (*handler)(void));
DSTATUS disk_status(BYTE pdrv);
DSTATUS disk_initialize(BYTE pdrv);
DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);
int mount_fat(void);
int config_ini_handler(void *user, const char *section, const char *name, const char *value);
void di_setup(void);
DRESULT __not_in_flash_func(disk_write)(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count);
int __not_in_flash_func(cmd_request_error)(void);
int __not_in_flash_func(cmd_motor_stop)(void);
int __not_in_flash_func(cmd_inquire)(void);
void __not_in_flash_func(di_dma_irq)(void);
void __not_in_flash_func(di_worker)(void);
void __not_in_flash_func(di_ack_error)(void);
int __not_in_flash_func(cmd_seek)(uint32_t a, uint32_t offset);
int __not_in_flash_func(cmd_read)(uint32_t a, uint32_t offset, uint32_t len);
int __not_in_flash_func(cmd_wkf)(void);
int __not_in_flash_func(cmd_ipc)(uint32_t a, uint32_t b, uint32_t c);

static inline pio_sm_config di_dir_program_get_default_config(uint offset);
static inline pio_sm_config di_program_get_default_config(uint offset);
DSTATUS disk_status(BYTE pdrv);
DSTATUS disk_initialize(BYTE pdrv);
DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);
int mount_fat(void);
int config_ini_handler(void *user, const char *section, const char *name, const char *value);
void di_setup(void);
DRESULT __not_in_flash_func(disk_write)(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count);
int __not_in_flash_func(cmd_request_error)(void);
int __not_in_flash_func(cmd_motor_stop)(void);
int __not_in_flash_func(cmd_inquire)(void);
void __not_in_flash_func(di_dma_irq)(void);
void __not_in_flash_func(di_worker)(void);
void __not_in_flash_func(di_ack_error)(void);
int __not_in_flash_func(cmd_seek)(uint32_t a, uint32_t offset);
int __not_in_flash_func(cmd_read)(uint32_t a, uint32_t offset, uint32_t len);
int __not_in_flash_func(cmd_wkf)(void);
int __not_in_flash_func(cmd_ipc)(uint32_t a, uint32_t b, uint32_t c);

static inline pio_sm_config di_dir_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + 1, offset + 2);
    sm_config_set_sideset(&c, 4, false, true);
    return c;
}

static inline pio_sm_config di_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset, offset + 21);
    sm_config_set_sideset(&c, 1, false, false);
    return c;
}

int __not_in_flash_func(cmd_ipc)(uint32_t a, uint32_t b, uint32_t c)
{
    if (di_error_status) {
        ioexp_set_pin(2, true);
        di_error_status = 0;
    }
    uint32_t arg = IPC_HANDLE(a);
    switch (IPC_SUB(a)) {
    case IPC_CLOSE: {
        if (disc_is_file(arg)) {
            net_stream_active = 1;
            req_close(arg);
            LOG("DI", "CLOSE %d\n", arg);
        } else {
            net_stream_active = 0;
            root_dir_res = f_close(&di_file);
            LOG("DI", "CLOSE FLASH %d\n", arg);
        }
        PUT(0);
        return 0;
    }
    case IPC_NET_DISABLE: {
        req_net_disable();
        LOG("DI", "IPC NET DISABLE\n");
        PUT(0);
        return 0;
    }
    case IPC_STATUS: {
        uint32_t st[8];
        struct fd_file_reply *s = (struct fd_file_reply *)st;
        if (net_stream_active) {
            req_status((uint8_t *)st, arg);
            id_bitmap_set(s->handle, !((s->flags >> 2) & 1));
            LOG("DI", "IPC STATUS 0x%08X fd %d flags 0x%02X\n", st[0], s->handle, s->flags);
        } else {
            st[0] = root_dir_res;
            *(uint64_t *)&st[1] = di_file_size;
            s->handle = FD_HANDLE_FLASH;
            if (di_file.flag & FA_WRITE)
                s->flags = FD_OPEN_WRITE;
            LOG("DI", "IPC STATUS FLASH 0x%08X %d\n", st[0], arg);
        }
        send_words(st, st + 8);
        return 0;
    }
    case IPC_MOUNT: {
        if (__builtin_expect(!!(mount_h1 != arg), 0))
            req_clear_busy();
        mount_h1 = arg;
        mount_h2 = IPC_MOUNT_HANDLE2(a);
        LOG("DI", "IPC SET DEFAULT FD: %u 2ND DISC: %u\n", arg, mount_h2);
        PUT(0);
        return 0;
    }
    case IPC_RELOAD_CONFIG: {
        struct fd_path_req req;
        ipc_cfg.flags = 0;
        ipc_cfg_dirty = 0;
        ini_result = 0;
        ipc_open_ro = 1;
        memset(&req, 0, sizeof req);
        memcpy(req.path.name, "/config.ini", 12);
        req.path.flags = FD_OPEN_NO_FASTSEEK | FD_OPEN_NO_DVDSPEED;
        req_open(&req);
        struct fd_file_reply st;
        memset(&st, 0, sizeof st);
        req_status((uint8_t *)&st, 0);
        uint8_t fd = st.handle;
        id_bitmap_set(fd, !((st.flags >> 2) & 1));
        uint32_t size = *(uint32_t *)((uint8_t *)&st + 4);
        if (st.result != 0) {
            LOG("DI", "Unable to open config.ini, ret %d\n", st.result);
        } else {
            size = (size + 3) & ~3u;
            if (size <= sizeof esp_rx.data) {
                aud_read(0, size, esp_rx.data, fd);
                req_close(fd);
                int ret = ini_parse_string((const char *)esp_rx.data, config_ini_handler, 0);
                if (__builtin_expect(!!(ret < 0), 1))
                    LOG("DI", "Unable to parse config.ini, ret %d\n", ret);
                if (ipc_cfg.server[0]) {
                    ipc_cfg.flags |= IPC_CFG_SERVER_SET;
                    ipc_cfg_dirty = 1;
                }
                req_config_set(&ipc_cfg);
                LOG("DI", "config.ini loaded\n");
            } else {
                LOG("DI", "config.ini too large %u\n", size);
                req_close(fd);
            }
        }
        uint8_t *buf = (uint8_t *)&req;
        memset(buf + 4, 0, 28);
        *(uint32_t *)buf = __builtin_bswap32(ini_result);
        LOG("DI", "IPC RELOAD CONFIG, %u\n", ini_result);
        send_words((uint32_t *)buf, (uint32_t *)(buf + 32));
        return 0;
    }
    case IPC_UNLINK: {
        struct fd_path_req req;
        net_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_receive(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        LOG("DI", "UNLINK %s\n", req.path.name);
        req_unlink(&req);
        return 0;
    }
    case IPC_READDIR: {
        struct fd_filestat reply __attribute__((aligned(4)));
        uint8_t *buf = (uint8_t *)&reply;
        FILINFO fno;
        if (disc_is_file(arg)) {
            net_stream_active = 1;
            req_readdir(buf, arg);
            struct fd_filestat *r = &reply;
            if (r->result != 0)
                LOG("DI", "READDIR Failure:%d\n", r->result);
            LOG("DI", "READDIR Result:%s\n", buf);
            send_words((uint32_t *)buf, (uint32_t *)(buf + 288));
            return 0;
        }
        net_stream_active = 0;
        struct fd_filestat *r = &reply;
        if (__builtin_expect(!!(!root_dir_open), 1)) {
            LOG("DI", "READDIR NOT OPEN\n");
            root_dir_res = f_opendir(&root_dir, "/");
            if (root_dir_res != 0) {
                LOG("DI", "Unable to open root directory, terminating\n");
                return 0;
            }
            root_dir_open = 1;
        }
        FRESULT fr = f_readdir(&root_dir, &fno);
        root_dir_res = fr;
        if (fr != 0 || fno.fname[0] == 0) {
            r->result = fr;
            f_closedir(&root_dir);
            root_dir_open = 0;
            if (fno.fname[0] != 0)
                return 0;
        }
        strncpy(r->name, fno.fname, 256);
        r->type = (fno.fattrib >> 4) & 1;
        r->size = fno.fsize;
        r->date = fno.fdate;
        r->time = fno.ftime;
        r->attributes = fno.fattrib;
        LOG("DI", "READDIR Result:%s\n", buf);
        send_words((uint32_t *)buf, (uint32_t *)(buf + 288));
        return 0;
    }
    case IPC_FLASH_OPEN: {
        struct fd_path_req req;
        net_stream_active = 0;
        di_receive(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        char *name = req.path.name;
        uint8_t type = req.path.type;
        uint8_t flags = req.path.flags;
        LOG("DI", "OPEN FLASH (%s) %s\n", type ? "DIR" : "FILE", name);
        if (type == 0) {
            BYTE mode = (flags & FD_OPEN_WRITE) ? (FA_READ | FA_WRITE | FA_OPEN_ALWAYS) : FA_READ;
            root_dir_res = f_open(&di_file, name, mode);
            if (root_dir_res != 0) {
                LOG("DI", "OPEN FAILED %d\n", root_dir_res);
                return 0;
            }
            di_file_size = di_file.obj.objsize;
        } else if (type == 1) {
            if (root_dir_open) {
                f_closedir(&root_dir);
                root_dir_open = 0;
            }
            root_dir_res = f_opendir(&root_dir, name);
            if (root_dir_res != 0) {
                LOG("DI", "OPENDIR FAILED\n");
                return 0;
            }
            root_dir_open = 1;
        } else {
            LOG("DI", "OPEN invalid type\n");
        }
        return 0;
    }
    case IPC_FLASH_UNLINK: {
        struct fd_path path;
        net_stream_active = 0;
        di_receive(sizeof path, 0);
        memcpy(&path, di_buffer, sizeof path);
        path.name[255] = 0;
        LOG("DI", "UNLINK FLASH %s\n", path.name);
        root_dir_res = f_unlink(path.name);
        return 0;
    }
    case IPC_RENAME: {
        struct fd_rename_req req;
        net_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_receive(sizeof req.from + sizeof req.to, 0);
        memcpy(&req.from, di_buffer, sizeof req.from + sizeof req.to);
        req.from.name[255] = 0;
        req.to.name[255] = 0;
        LOG("DI", "RENAME FILE %s %s\n", req.from.name, req.to.name);
        req_rename(&req);
        return 0;
    }
    case IPC_PRESENCE: {
        uint8_t buf[32 + 256];
        di_receive(256, 0);
        memcpy(buf + 32, di_buffer, 256);
        buf[72] = 0;
        buf[112] = 0;
        buf[152] = 0;
        LOG("DI", "IPC PRESENCE\n");
        req_presence(buf);
        return 0;
    }
    case IPC_REMOTE: {
        uint8_t buf[32 + 32];
        di_receive(32, 0);
        memcpy(buf + 32, di_buffer, 32);
        LOG("DI", "IPC REMOTE\n");
        req_remote(buf);
        return 0;
    }
    case IPC_MKDIR: {
        struct fd_path_req req;
        net_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_receive(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        LOG("DI", "MKDIR %s\n", req.path.name);
        req_mkdir(&req);
        return 0;
    }
    case IPC_READ: {
        LOG("DI", "READ IPC 0x%08X len 0x%X fd %u\n", b, c, arg);
        if (!disc_valid(arg)) {
            LOG("DI", "READ IPC INVALID FILE DESCRIPTOR %ul\n", arg);
            di_error(DI_BAD_FD);
            return 1;
        }
        if (__builtin_expect(!!(id_bitmap_test(a >> 16)), 1))
            sleep_us(300);
        if (disc_is_file(arg)) {
            net_stream_active = 1;
            if (di_stream_net(b, c, di_sm, arg) == 0)
                return 0;
            LOG("DI", "READ ERROR\n");
        } else {
            net_stream_active = 0;
            root_dir_res = f_lseek(&di_file, b);
            if (root_dir_res == 0) {
                di_stream_file(c);
                return 0;
            }
            LOG("DI", "READ FLASH SEEK ERROR\n");
        }
        di_error(DI_READ_ERROR);
        return 1;
    }
    case IPC_WRITE: {
        if (c > 0x3fe0)
            c = 0x3fe0;
        uint32_t n = c ? (c + 31) & ~31u : 32;
        di_receive(n, 32);
        struct fd_req_hdr *h = (struct fd_req_hdr *)di_buffer;
        h->magic = ESP_REQ_MAGIC;
        h->cmd = IPC_WRITE;
        h->len = c;
        h->offset = b;
        if (disc_is_file(arg)) {
            net_stream_active = 1;
            LOG("DI", "WRITE addr: 0x%08X DIlen: 0x%08X len: 0x%08X fd: %d\n", b, n, c, arg);
            req_write(di_buffer, arg);
            return 0;
        }
        net_stream_active = 0;
        LOG("DI", "WRITE FLASH addr: 0x%08X DIlen: 0x%08X len: 0x%08X fd: %d\n", b, n, c, arg);
        root_dir_res = f_lseek(&di_file, b);
        if (__builtin_expect(!!(root_dir_res == 0), 1)) {
            UINT bw;
            root_dir_res = f_write(&di_file, di_buffer + 32, c, &bw);
            return 0;
        }
        LOG("DI", "WRITE FLASH SEEK ERROR\n");
        return 0;
    }
    case IPC_OPEN: {
        struct fd_path_req req;
        net_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_receive(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        LOG("DI", "OPEN FLAG:0x%02X %s\n", req.path.flags, req.path.name);
        req_open(&req);
        ipc_open_ro = req.path.flags & FD_OPEN_NO_CACHE;
        return 0;
    }
    case IPC_RESET: {
        LOG("DI", "RESET %08x\n", b);
        if (b == IPC_RESET_MAGIC) {
            PUT(0);
            busy_wait_ms(100);
            watchdog_reboot(0, 0, 0);
            busy_wait_ms(100);
            return 0;
        }
        PUT(1);
        return 0;
    }
    case IPC_FS_INFO: {
        uint32_t st[8];
        req_fs_info((uint8_t *)st);
        struct fd_fsinfo *f = (struct fd_fsinfo *)st;
        LOG("DI", "IPC FS INFO free: %llu total: %llu 0x%08X\n", f->free, f->total, f->status);
        send_words(st, st + 8);
        return 0;
    }
    case IPC_NET_STATUS: {
        uint32_t st[40];
        req_net_status((uint8_t *)st);
        LOG("DI", "IPC NET STATUS 0x%02X\n", ((uint8_t *)st)[1]);
        send_words(st, st + 40);
        return 0;
    }
    default:
        return 0;
    }
}
