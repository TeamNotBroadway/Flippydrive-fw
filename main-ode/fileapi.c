#include "di_internal.h"
#include "log.h"
#include "requests.h"

struct esp_rx_buf data_from_esp __attribute__((aligned(8)));
__attribute__((section(".mutex_array"))) mutex_t link_mutex;

// A request takes the link lock before the flash lock. Release the link
// as soon as the previous transfer has been drained. Hold the flash lock
// through the reply so that the DMA channel stays with this request.
__attribute__((noinline, noclone))
static void fileapi_submit(void *req, uint32_t req_len, uint8_t *buf, uint32_t len)
{
    mutex_t *fm = &qspi_flash_mutex;
    mutex_enter_blocking(&link_mutex);
    mutex_enter_blocking(fm);
    if (data_from_esp.wr != data_from_esp.rd) {
        data_from_esp.wr = data_from_esp.rd;
        qspi_abort_rx();
    }
    mutex_exit(&link_mutex);
    if (qspi_tx_data(req, req_len, len) != 0) {
        mutex_exit(fm);
        return;
    }
    uint32_t done = 0;
    while (done < len) {
        uint32_t got = 0;
        qspi_rx_data(buf + done, len - done, &got, 0);
        done += got;
    }
    mutex_exit(fm);
}

void fileapi_cache_invalidate(void)
{
    mutex_enter_blocking(&link_mutex);
    data_from_esp.active = 0;
    mutex_exit(&link_mutex);
}

bool fileapi_is_fd_present(int v)
{
    return v != 0;
}

bool fileapi_is_external_fd(int v)
{
    return v != FD_HANDLE_FLASH;
}

// The release initializes only the fields each command consumes. In
// particular, no memset of the entire 32-byte request precedes these calls.
int fileapi_read_buf(uint32_t pos, uint32_t len, void *buf, int fd)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_READ;
    r.offset = pos;
    r.len = len;
    r.handle = fd;
    fileapi_submit(&r, sizeof r, buf, len);
    return 0;
}

int fileapi_status(uint8_t *buf, uint32_t arg)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_STATUS;
    r.handle = arg;
    fileapi_submit(&r, sizeof r, buf, sizeof(struct fd_file_reply));
    return 0;
}

int fileapi_net_status(uint8_t *buf)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_NET_STATUS;
    fileapi_submit(&r, sizeof r, buf, 160);
    return 0;
}

int fileapi_fs_info(uint8_t *buf)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_FS_INFO;
    fileapi_submit(&r, sizeof r, buf, sizeof r);
    return 0;
}

int fileapi_close(uint32_t arg)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_CLOSE;
    r.handle = arg;
    fileapi_submit(&r, sizeof r, 0, 0);
    return 0;
}

int fileapi_readdir(uint8_t *buf, uint32_t arg)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_READDIR;
    r.handle = arg;
    fileapi_submit(&r, sizeof r, buf, sizeof(struct fd_filestat));
    LOG("FILE", "READDIR complete\n");
    return 0;
}

int fileapi_open(struct fd_path_req *p)
{
    p->hdr.cmd = IPC_OPEN;
    p->hdr.magic = ESP_REQ_MAGIC;
    fileapi_submit(p, sizeof *p, 0, 0);
    fileapi_cache_invalidate();
    return 0;
}

int fileapi_rename(struct fd_rename_req *p)
{
    p->hdr.cmd = IPC_RENAME;
    p->hdr.magic = ESP_REQ_MAGIC;
    fileapi_submit(p, sizeof *p, 0, 0);
    return 0;
}

int fileapi_write(uint8_t *p, uint32_t arg)
{
    struct fd_req_hdr *hdr = (struct fd_req_hdr *)p;
    hdr->cmd = IPC_WRITE;
    hdr->magic = ESP_REQ_MAGIC;
    hdr->handle = arg;
    uint32_t len = hdr->len + sizeof *hdr;
    if (len > sizeof di_buffer)
        len = sizeof di_buffer;
    fileapi_submit(p, len, 0, 0);
    fileapi_cache_invalidate();
    return 0;
}

int fileapi_write_config(struct ipc_cfg_t *p)
{
    struct fd_req_hdr *hdr = (struct fd_req_hdr *)p;
    hdr->cmd = IPC_CONFIG_SET;
    hdr->magic = ESP_REQ_MAGIC;
    fileapi_submit(p, sizeof *p, 0, 0);
    return 0;
}

int fileapi_net_disable(void)
{
    struct fd_req_hdr r;
    r.magic = ESP_REQ_MAGIC;
    r.cmd = IPC_NET_DISABLE;
    fileapi_submit(&r, sizeof r, 0, 0);
    return 0;
}

int fileapi_net_presence(uint8_t *p)
{
    struct fd_req_hdr *hdr = (struct fd_req_hdr *)p;
    hdr->cmd = IPC_PRESENCE;
    hdr->magic = ESP_REQ_MAGIC;
    fileapi_submit(p, 288, 0, 0);
    return 0;
}

int fileapi_net_remote(uint8_t *p)
{
    struct fd_req_hdr *hdr = (struct fd_req_hdr *)p;
    hdr->cmd = IPC_REMOTE;
    hdr->magic = ESP_REQ_MAGIC;
    fileapi_submit(p, 64, 0, 0);
    return 0;
}

int fileapi_unlink(struct fd_path_req *p)
{
    p->hdr.cmd = IPC_UNLINK;
    p->hdr.magic = ESP_REQ_MAGIC;
    fileapi_submit(p, sizeof *p, 0, 0);
    return 0;
}

int fileapi_mkdir(struct fd_path_req *p)
{
    p->hdr.cmd = IPC_MKDIR;
    p->hdr.magic = ESP_REQ_MAGIC;
    fileapi_submit(p, sizeof *p, 0, 0);
    return 0;
}
