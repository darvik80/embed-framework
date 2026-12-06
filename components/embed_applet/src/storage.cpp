#include "embed_applet/runtime.hpp"

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_spiffs.h"

#include <sys/stat.h>

namespace embed::applet {

static constexpr char TAG[] = "AppletStorage";

esp_err_t mountSpiffsStorage()
{
    esp_vfs_spiffs_conf_t conf = {};
    conf.base_path = kStorageBase;
    conf.partition_label = "storage";
    conf.max_files = 8;
    conf.format_if_mount_failed = true;

    // SPIFFS cannot run on a flash-encrypted partition (IDF). Keep `storage`
    // unencrypted in partitions_ota.csv when Secure Boot / flash encryption is on.
    esp_err_t err = esp_vfs_spiffs_register(&conf);
    if (err == ESP_ERR_INVALID_STATE) {
        // Already mounted.
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(err));
        return err;
    }

    size_t total = 0;
    size_t used = 0;
    if (esp_spiffs_info("storage", &total, &used) == ESP_OK) {
        ESP_LOGI(TAG, "SPIFFS %s total=%u used=%u", kStorageBase,
                 static_cast<unsigned>(total), static_cast<unsigned>(used));
    } else {
        ESP_LOGI(TAG, "SPIFFS %s mounted", kStorageBase);
    }

    mkdir(kAppsDir, 0775);
    return ESP_OK;
}

} // namespace embed::applet
