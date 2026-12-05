#include "embed_applet/runtime.hpp"

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"

#include <sys/stat.h>

namespace embed::applet {

static constexpr char TAG[] = "AppletStorage";

namespace {
wl_handle_t g_wl = WL_INVALID_HANDLE;
}

esp_err_t mountSpiffsStorage()
{
    if (g_wl != WL_INVALID_HANDLE) {
        return ESP_OK; // already mounted
    }

    const esp_partition_t* part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");
    if (!part) {
        // Accept legacy subtype `spiffs` while migrating partition tables.
        part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                        ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
    }
    if (!part) {
        ESP_LOGE(TAG, "no 'storage' data partition");
        return ESP_ERR_NOT_FOUND;
    }

    esp_vfs_fat_mount_config_t conf = {};
    conf.max_files = 8;
    conf.format_if_mount_failed = true;
    conf.allocation_unit_size = 4096;
    conf.disk_status_check_enable = false;

    esp_err_t err =
        esp_vfs_fat_spiflash_mount_rw_wl(kStorageBase, part->label, &conf, &g_wl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "FAT mount failed: %s", esp_err_to_name(err));
        g_wl = WL_INVALID_HANDLE;
        return err;
    }

    uint64_t total = 0;
    uint64_t freeBytes = 0;
    if (esp_vfs_fat_info(kStorageBase, &total, &freeBytes) == ESP_OK) {
        ESP_LOGI(TAG, "FAT %s total=%llu free=%llu encrypted=%d", kStorageBase,
                 static_cast<unsigned long long>(total),
                 static_cast<unsigned long long>(freeBytes), part->encrypted ? 1 : 0);
    } else {
        ESP_LOGI(TAG, "FAT %s mounted (encrypted=%d)", kStorageBase, part->encrypted ? 1 : 0);
    }

    mkdir(kAppsDir, 0775);
    return ESP_OK;
}

} // namespace embed::applet
