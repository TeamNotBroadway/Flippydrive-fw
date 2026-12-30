#include <string.h>
#include "hardware/watchdog.h"
#include "di_internal.h"
#include "ioexp.h"
#include "ini.h"
#include "log.h"
#include "requests.h"

uint8_t ipc_cfg_dirty;
uint8_t cache_disabled;
uint64_t di_file_size;

#define PUT(v)                                  \
    do {                                        \
        pio_sm_put_blocking(pio0, sm_di, (v));  \
        (void)gpio_get_all();                   \
    } while (0)

// The byte at offset 13 carries FD_OPEN_NO_DVDSPEED in bit 2.
static inline int use_dvd_speed(uint8_t flags)
{
    union {
        uint8_t value;
        struct {
            uint8_t : 2;
            uint8_t no_dvdspeed : 1;
        };
    } bits = { .value = flags };
    return bits.no_dvdspeed ^ 1;
}

// Keep the RESET paths in an inline helper. With the macro expanded directly
// in both cases, GCC 14 allocates different registers for the FIFO mask.
static __force_inline void send_reset_word(uint32_t value)
{
    PUT(value);
}

int __not_in_flash_func(cmd_ipc)(uint32_t a, uint32_t b, uint32_t c)
{
    if (di_error_status) {
        io_expander_put(2, true);
        di_error_status = 0;
    }
    uint32_t arg = IPC_HANDLE(a);

    // The cases follow the release string table. Branch hints steer GCC's
    // ordering of the command tails and core 1 logging paths.
    switch (IPC_SUB(a)) {
    case IPC_STATUS: {
        union {
            uint32_t words[8];
            struct fd_file_reply reply;
        } status;
        uint32_t *st = status.words;
        struct fd_file_reply *s = &status.reply;
        if (link_stream_active) {
            fileapi_status((uint8_t *)st, arg);
            id_bitmap_set(s->handle, use_dvd_speed(s->flags));
            LOG("DI", "IPC STATUS 0x%08X fd %d flags 0x%02X\n", st[0], s->handle, s->flags);
        } else {
            st[0] = fs_result;
            s->size = di_file_size;
            s->handle = FD_HANDLE_FLASH;
            if (di_file.flag & FA_WRITE)
                s->flags = FD_OPEN_WRITE;
            LOG("DI", "IPC STATUS FLASH 0x%08X %d\n", st[0], arg);
        }
        for (unsigned i = 0; i != count_of(status.words); ++i)
            PUT(st[i]);
        break;
    }

    case IPC_NET_DISABLE: {
        fileapi_net_disable();
        LOG("DI", "IPC NET DISABLE\n");
        PUT(0);
        break;
    }

    case IPC_NET_STATUS: {
        uint32_t st[40];
        fileapi_net_status((uint8_t *)st);
        LOG("DI", "IPC NET STATUS 0x%02X\n", ((uint8_t *)st)[1]);
        for (unsigned i = 0; i != count_of(st); ++i)
            PUT(st[i]);
        break;
    }

    case IPC_PRESENCE: {
        uint8_t buf[32 + 256];
        di_blocking_recv(256, 0);
        memcpy(buf + 32, di_buffer, 256);
        buf[72] = 0;
        buf[112] = 0;
        buf[152] = 0;
        LOG("DI", "IPC PRESENCE\n");
        fileapi_net_presence(buf);
        break;
    }

    case IPC_REMOTE: {
        uint8_t buf[32 + 32];
        // The release calls the SDK memcpy veneer at 0x20001d28 even for this
        // short copy. Give it a non-builtin name to keep the call out of line.
        extern __typeof__(memcpy) ipc_memcpy __asm__("memcpy");
        di_blocking_recv(32, 0);
        ipc_memcpy(buf + 32, di_buffer, 32);
        LOG("DI", "IPC REMOTE\n");
        fileapi_net_remote(buf);
        break;
    }

    case IPC_FS_INFO: {
        union {
            uint32_t words[8];
            struct fd_fsinfo info;
        } reply;
        uint32_t *st = reply.words;
        fileapi_fs_info((uint8_t *)st);
        struct fd_fsinfo *f = &reply.info;
        LOG("DI", "IPC FS INFO free: %llu total: %llu 0x%08X\n", f->free, f->total, f->status);
        for (unsigned i = 0; i != count_of(reply.words); ++i)
            PUT(st[i]);
        break;
    }

    case IPC_RELOAD_CONFIG: {
        union {
            struct fd_path_req req;
            uint32_t words[8];
        } packet;
        struct fd_path_req *req = &packet.req;
        msg_cfg.flags = 0;
        ipc_cfg_dirty = 0;
        res_ini = 0;
        cache_disabled = 1;
        memset(req, 0, sizeof *req);
        memcpy(req->path.name, "/config.ini", 12);
        req->path.flags = FD_OPEN_NO_FASTSEEK | FD_OPEN_NO_DVDSPEED;
        fileapi_open(req);
        {
            struct fd_file_reply st;
            memset(&st, 0, sizeof st);
            fileapi_status((uint8_t *)&st, 0);
            uint32_t size = (uint32_t)st.size;
            uint8_t fd = st.handle;
            id_bitmap_set(fd, use_dvd_speed(st.flags));
            if (st.result != 0) {
                LOG("DI", "Unable to open config.ini, ret %d\n", st.result);
                goto send_config;
            }
            size = (size + 3) & ~3u;
            if (__builtin_expect_with_probability(size > sizeof data_from_esp.data, 1, 0.5)) {
                LOG("DI", "config.ini too large %u\n", size);
                fileapi_close(fd);
                goto send_config;
            }
            fileapi_read_buf(0, size, data_from_esp.data, fd);
            fileapi_close(fd);
            int ret = ini_parse_string((const char *)data_from_esp.data, config_ini_handler, 0);
            if (ret < 0)
                LOG("DI", "Unable to parse config.ini, ret %d\n", ret);
            if (msg_cfg.server[0]) {
                msg_cfg.flags |= IPC_CFG_SERVER_SET;
                ipc_cfg_dirty = 1;
            }
            fileapi_write_config(&msg_cfg);
            LOG("DI", "config.ini loaded\n");
        }
send_config:
        memset(packet.words + 1, 0, sizeof packet.words - sizeof packet.words[0]);
        packet.words[0] = __builtin_bswap32(res_ini);
        LOG("DI", "IPC RELOAD CONFIG, %u\n", res_ini);
        for (unsigned i = 0; i != count_of(packet.words); ++i)
            PUT(packet.words[i]);
        break;
    }

    case IPC_MOUNT: {
        if (active_fs != arg)
            fileapi_cache_invalidate();
        active_fs = arg;
        int second = IPC_MOUNT_HANDLE2(a);
        // The release stores both handles before LOG reads the SIO core ID.
        memcpy(&di_fs, &second, sizeof second);
        LOG("DI", "IPC SET DEFAULT FD: %u 2ND DISC: %u\n", arg, di_fs);
        PUT(0);
        break;
    }

    case IPC_WRITE: {
        if (c > 0x3fe0)
            c = 0x3fe0;
        uint32_t n = c + 31;
        n = (n < 32 ? 32 : n) & ~31u;
        di_blocking_recv(n, 32);
        // The DMA buffer at 0x20034308 takes word stores for magic,
        // length and offset (0x20001e20, 0x20001e2a and 0x20001e2c).
        struct fd_req_hdr *h = (struct fd_req_hdr *)di_buffer;
        h->magic = ESP_REQ_MAGIC;
        h->cmd = IPC_WRITE;
        h->offset = b;
        h->len = c;
        if (fileapi_is_external_fd(arg)) {
            link_stream_active = 1;
            LOG("DI", "WRITE addr: 0x%08X DIlen: 0x%08X len: 0x%08X fd: %d\n", b, n, c, arg);
            fileapi_write(di_buffer, arg);
        } else {
            link_stream_active = 0;
            LOG("DI", "WRITE FLASH addr: 0x%08X DIlen: 0x%08X len: 0x%08X fd: %d\n", b, n, c, arg);
            fs_result = f_lseek(&di_file, b);
            if (__builtin_expect_with_probability(fs_result == 0, 1, 0.45)) {
                UINT bw;
                fs_result = f_write(&di_file, di_buffer + 32, c, &bw);
                return 0;
            }
            LOG("DI", "WRITE FLASH SEEK ERROR\n");
        }
        break;
    }

    case IPC_READ: {
        LOG("DI", "READ IPC 0x%08X len 0x%X fd %u\n", b, c, arg);
        if (!fileapi_is_fd_present(arg)) {
            LOG("DI", "READ IPC INVALID FILE DESCRIPTOR %ul\n", arg);
            di_error(DI_ERR_BAD_HANDLE);
            return 1;
        }
        if (id_bitmap_test(a >> 16))
            sleep_us(300);
        if (fileapi_is_external_fd(arg)) {
            link_stream_active = 1;
            if (di_stream_net(b, c, sm_di, arg) == 0)
                return 0;
            LOG("DI", "READ ERROR\n");
        } else {
            link_stream_active = 0;
            fs_result = f_lseek(&di_file, b);
            if (__builtin_expect_with_probability(fs_result == 0, 1, 0.45)) {
                di_stream_file(c);
                return 0;
            }
            LOG("DI", "READ FLASH SEEK ERROR\n");
        }
        di_error(DI_ERR_READ);
        return 1;
    }

    case IPC_OPEN: {
        struct fd_path_req req;
        link_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_blocking_recv(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        LOG("DI", "OPEN FLAG:0x%02X %s\n", req.path.flags, req.path.name);
        fileapi_open(&req);
        cache_disabled = req.path.flags & FD_OPEN_NO_CACHE;
        break;
    }

    case IPC_RENAME: {
        struct fd_rename_req req;
        link_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_blocking_recv(sizeof req.from + sizeof req.to, 0);
        memcpy(&req.from, di_buffer, sizeof req.from + sizeof req.to);
        req.from.name[255] = 0;
        req.to.name[255] = 0;
        LOG("DI", "RENAME FILE %s %s\n", req.from.name, req.to.name);
        fileapi_rename(&req);
        break;
    }

    case IPC_FLASH_OPEN: {
        struct fd_path_req req;
        link_stream_active = 0;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_blocking_recv(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        char *name = req.path.name;
        LOG("DI", "OPEN FLASH (%s) %s\n", req.path.type == 0 ? "FILE" : "DIR", name);
        if (req.path.type == 0) {
            BYTE mode = (req.path.flags & FD_OPEN_WRITE) ? (FA_READ | FA_WRITE | FA_OPEN_ALWAYS) : FA_READ;
            fs_result = f_open(&di_file, name, mode);
            if (fs_result != 0) {
                LOG("DI", "OPEN FAILED %d\n", fs_result);
                return 0;
            }
            di_file_size = di_file.obj.objsize;
        } else if (__builtin_expect_with_probability(req.path.type == 1, 1, 0.5)) {
            if (dir_open) {
                f_closedir(&di_dir);
                dir_open = 0;
            }
            fs_result = f_opendir(&di_dir, name);
            if (fs_result != 0) {
                LOG("DI", "OPENDIR FAILED\n");
                return 0;
            }
            dir_open = 1;
        } else {
            LOG("DI", "OPEN invalid type\n");
        }
        break;
    }

    case IPC_UNLINK: {
        struct fd_path_req req;
        link_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_blocking_recv(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        LOG("DI", "UNLINK %s\n", req.path.name);
        fileapi_unlink(&req);
        break;
    }

    case IPC_MKDIR: {
        struct fd_path_req req;
        link_stream_active = 1;
        req.hdr.magic = ESP_REQ_MAGIC;
        di_blocking_recv(sizeof req.path, 0);
        memcpy(&req.path, di_buffer, sizeof req.path);
        req.path.name[255] = 0;
        LOG("DI", "MKDIR %s\n", req.path.name);
        fileapi_mkdir(&req);
        break;
    }

    case IPC_FLASH_UNLINK: {
        struct fd_path path;
        link_stream_active = 0;
        di_blocking_recv(sizeof path, 0);
        memcpy(&path, di_buffer, sizeof path);
        path.name[255] = 0;
        LOG("DI", "UNLINK FLASH %s\n", path.name);
        fs_result = f_unlink(path.name);
        break;
    }

    case IPC_READDIR: {
        union {
            struct fd_filestat entry;
            uint32_t words[sizeof(struct fd_filestat) / sizeof(uint32_t)];
        } reply;
        struct fd_filestat *r = &reply.entry;
        uint8_t *buf = (uint8_t *)r;
        FILINFO fno;
        if (fileapi_is_external_fd(arg)) {
            link_stream_active = 1;
            fileapi_readdir(buf, arg);
            if (r->result == 0)
                LOG("DI", "READDIR Result:%s\n", buf);
            else
                LOG("DI", "READDIR Failure:%d\n", r->result);
        } else {
            link_stream_active = 0;
            if (__builtin_expect_with_probability(!dir_open, 1, 0.7)) {
                LOG("DI", "READDIR NOT OPEN\n");
                fs_result = f_opendir(&di_dir, "/");
                if (__builtin_expect_with_probability(fs_result != 0, 1, 0.59)) {
                    LOG("DI", "Unable to open root directory, terminating\n");
                    return 0;
                }
                dir_open = 1;
            }
            FRESULT fr = f_readdir(&di_dir, &fno);
            fs_result = fr;
            if (fr != 0 || fno.fname[0] == 0) {
                r->result = fr;
                f_closedir(&di_dir);
                dir_open = 0;
                if (fno.fname[0] != 0)
                    break;
            }
            uint8_t attributes = fno.fattrib;
            r->type = (attributes >> 4) & 1;
            strncpy(r->name, fno.fname, 256);
            r->date = fno.fdate;
            r->size = fno.fsize;
            r->time = fno.ftime;
            r->attributes = attributes;
            LOG("DI", "READDIR Result:%s\n", buf);
        }
        // Both paths join the same 72-word PIO loop at 0x20002152.
        for (unsigned i = 0; i != count_of(reply.words); ++i)
            PUT(reply.words[i]);
        break;
    }

    case IPC_CLOSE: {
        if (fileapi_is_external_fd(arg)) {
            link_stream_active = 1;
            fileapi_close(arg);
            LOG("DI", "CLOSE %d\n", arg);
        } else {
            link_stream_active = 0;
            fs_result = f_close(&di_file);
            LOG("DI", "CLOSE FLASH %d\n", arg);
        }
        PUT(0);
        break;
    }

    case IPC_RESET: {
        LOG("DI", "RESET %08x\n", b);
        if (b == IPC_RESET_MAGIC) {
            send_reset_word(0);
            busy_wait_ms(100);
            watchdog_reboot(0, 0, 0);
            busy_wait_ms(100);
        } else {
            send_reset_word(1);
        }
        break;
    }

    default:
        break;
    }
    return 0;
}
