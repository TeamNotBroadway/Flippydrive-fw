#include <string.h>
#include <strings.h>
#include "di_internal.h"
#include "log.h"

int res_ini;
struct ipc_cfg_t msg_cfg;

int config_ini_handler(void *user, const char *section, const char *name, const char *value)
{
    if (strcasecmp(section, "network") == 0) {
        if (strcasecmp(name, "server") == 0)
            strncpy(msg_cfg.server, value, 39);
        if (strcasecmp(name, "ssid") == 0)
            strncpy(msg_cfg.ssid, value, 32);
        if (strcasecmp(name, "password") == 0)
            strncpy(msg_cfg.password, value, 63);
        if (strcasecmp(name, "is_default") == 0 && *value) {
            msg_cfg.flags &= ~IPC_CFG_IS_DEFAULT;
            msg_cfg.flags |= (*value == '1') << 7;
        }
    } else if (strcasecmp(section, "flippydrive") == 0) {
        if (strcasecmp(name, "boot_mode") == 0) {
            int mode = 1;
            if (strcasecmp(value, "bypass") != 0)
                mode = (strcasecmp(value, "enhanced_bypass") == 0) << 1;
            res_ini = mode;
            LOG("DI", "Config boot_mode set to %u\n", res_ini);
        }
    } else {
        return 0;
    }
    return 1;
}
