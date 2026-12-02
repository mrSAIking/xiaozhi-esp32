#include "wireless.h"
#include "nvs.h"
namespace wireless {
void RemoveObsoleteSettings() {
    nvs_handle_t h;
    if (nvs_open("aura_hotspot", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_erase_key(h, "v1") == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
}
}
