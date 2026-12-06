#include "cogitor_iot/iot_applet.hpp"

#include "embed/registry.hpp"
#include "cogitor_iot/iot_features.hpp"
#include "embed_core/nvs_store.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "sdkconfig.h"

#if COGITOR_IOT_HAS_NTP
#include "cogitor_iot/ntp_service.hpp"
#endif
#if COGITOR_IOT_HAS_LOGS
#include "cogitor_iot/log_service.hpp"
#endif
#if COGITOR_IOT_HAS_METRICS
#include "cogitor_iot/metrics_telemetry_bridge.hpp"
#include "embed_core/metrics_service.hpp"
#endif
#if COGITOR_IOT_HAS_OTA
#include "cogitor_iot/ota_service.hpp"
#endif
#if COGITOR_IOT_HAS_ATTRS
#include "cogitor_iot/device_info_service.hpp"
#endif

#include <cstdio>
#include <cstring>

namespace cogitor::iot {

static constexpr char TAG[] = "IotApplet";
static constexpr char kNvsNs[] = "applets";
static constexpr char kNvsKey[] = "iot_cfg";

namespace {

#if COGITOR_IOT_HAS_METRICS
uint32_t defaultMetricsPeriodS()
{
#if defined(CONFIG_EMBED_METRICS_INTERVAL_MS)
    const uint32_t ms = CONFIG_EMBED_METRICS_INTERVAL_MS;
    const uint32_t s = ms / 1000u;
    return s < 1 ? 1 : s;
#else
    return 10;
#endif
}
#endif

/// Append `"key":value` (or `, "key":value`) into buf; returns false on overflow.
bool appendField(char* buf, size_t cap, size_t& len, const char* key, const char* valueJson)
{
    const int n = std::snprintf(buf + len, cap > len ? cap - len : 0, "%s\"%s\":%s",
                                len > 1 ? "," : "", key, valueJson);
    if (n < 0 || static_cast<size_t>(n) >= (cap > len ? cap - len : 0)) {
        return false;
    }
    len += static_cast<size_t>(n);
    return true;
}

bool appendBool(char* buf, size_t cap, size_t& len, const char* key, bool v)
{
    return appendField(buf, cap, len, key, v ? "true" : "false");
}

bool appendStr(char* buf, size_t cap, size_t& len, const char* key, const char* s)
{
    char tmp[48];
    std::snprintf(tmp, sizeof(tmp), "\"%s\"", s);
    return appendField(buf, cap, len, key, tmp);
}

bool appendU32(char* buf, size_t cap, size_t& len, const char* key, uint32_t v)
{
    char tmp[16];
    std::snprintf(tmp, sizeof(tmp), "%lu", static_cast<unsigned long>(v));
    return appendField(buf, cap, len, key, tmp);
}

} // namespace

const char* IotApplet::levelName(int level)
{
    switch (level) {
    case 0: return "error";
    case 1: return "warn";
    case 2: return "info";
    case 3: return "debug";
    case 4: return "verbose";
    default: return "info";
    }
}

bool IotApplet::parseLevel(std::string_view s, int& out)
{
    if (s == "error" || s == "ERROR") {
        out = 0;
        return true;
    }
    if (s == "warn" || s == "WARN" || s == "warning" || s == "WARNING") {
        out = 1;
        return true;
    }
    if (s == "info" || s == "INFO") {
        out = 2;
        return true;
    }
    if (s == "debug" || s == "DEBUG") {
        out = 3;
        return true;
    }
    if (s == "verbose" || s == "VERBOSE") {
        out = 4;
        return true;
    }
    return false;
}

void IotApplet::loadConfig()
{
#if COGITOR_IOT_HAS_METRICS
    cfg_.metricsPeriodS = defaultMetricsPeriodS();
#endif

    embed::NvsStore nvs;
    char buf[384]{};
    if (nvs.open(kNvsNs, NVS_READONLY) != ESP_OK) {
        return;
    }
    if (!nvs.getString(kNvsKey, buf, sizeof(buf)) || !buf[0]) {
        nvs.close();
        return;
    }
    nvs.close();

    cJSON* root = cJSON_Parse(buf);
    if (!root) {
        return;
    }
#if COGITOR_IOT_HAS_NTP
    if (const cJSON* ntp = cJSON_GetObjectItem(root, "ntpEnabled"); cJSON_IsBool(ntp)) {
        cfg_.ntpEnabled = cJSON_IsTrue(ntp);
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (const cJSON* logs = cJSON_GetObjectItem(root, "logsEnabled"); cJSON_IsBool(logs)) {
        cfg_.logsEnabled = cJSON_IsTrue(logs);
    }
    if (const cJSON* lvl = cJSON_GetObjectItem(root, "logLevel");
        cJSON_IsString(lvl) && lvl->valuestring) {
        int v = cfg_.logLevel;
        if (parseLevel(lvl->valuestring, v)) {
            cfg_.logLevel = v;
        }
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (const cJSON* m = cJSON_GetObjectItem(root, "metricsEnabled"); cJSON_IsBool(m)) {
        cfg_.metricsEnabled = cJSON_IsTrue(m);
    }
    if (const cJSON* p = cJSON_GetObjectItem(root, "metricsPeriodS"); cJSON_IsNumber(p)) {
        const int v = p->valueint;
        if (v >= 1 && v <= 3600) {
            cfg_.metricsPeriodS = static_cast<uint32_t>(v);
        }
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (const cJSON* ota = cJSON_GetObjectItem(root, "otaEnabled"); cJSON_IsBool(ota)) {
        cfg_.otaEnabled = cJSON_IsTrue(ota);
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (const cJSON* attrs = cJSON_GetObjectItem(root, "attrsEnabled"); cJSON_IsBool(attrs)) {
        cfg_.attrsEnabled = cJSON_IsTrue(attrs);
    }
#endif
    cJSON_Delete(root);
}

esp_err_t IotApplet::saveConfig() const
{
    char buf[320];
    size_t len = 0;
    buf[len++] = '{';
    buf[len] = '\0';
#if COGITOR_IOT_HAS_NTP
    if (!appendBool(buf, sizeof(buf), len, "ntpEnabled", cfg_.ntpEnabled)) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (!appendBool(buf, sizeof(buf), len, "logsEnabled", cfg_.logsEnabled) ||
        !appendStr(buf, sizeof(buf), len, "logLevel", levelName(cfg_.logLevel))) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (!appendBool(buf, sizeof(buf), len, "metricsEnabled", cfg_.metricsEnabled) ||
        !appendU32(buf, sizeof(buf), len, "metricsPeriodS", cfg_.metricsPeriodS)) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (!appendBool(buf, sizeof(buf), len, "otaEnabled", cfg_.otaEnabled)) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (!appendBool(buf, sizeof(buf), len, "attrsEnabled", cfg_.attrsEnabled)) {
        return ESP_ERR_NO_MEM;
    }
#endif
    if (len + 2 > sizeof(buf)) {
        return ESP_ERR_NO_MEM;
    }
    buf[len++] = '}';
    buf[len] = '\0';

    embed::NvsStore nvs;
    esp_err_t err = nvs.open(kNvsNs, NVS_READWRITE);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs.setString(kNvsKey, buf);
    if (err == ESP_OK) {
        err = nvs.commit();
    }
    nvs.close();
    return err;
}

void IotApplet::applyConfig() const
{
    const bool running = state_ == embed::applet::State::Running;
    auto& reg = embed::ServiceRegistry::instance();

#if COGITOR_IOT_HAS_NTP
    if (auto* ntp = reg.getService<NtpService>()) {
        ntp->setEnabled(running && cfg_.ntpEnabled);
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (auto* log = reg.getService<LogService>()) {
        log->setUploadEnabled(running && cfg_.logsEnabled);
        log->setMinLevel(cfg_.logLevel);
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (auto* metrics = reg.getService<embed::MetricsService>()) {
        metrics->setIntervalMs(cfg_.metricsPeriodS * 1000u);
        metrics->setCollectEnabled(running && cfg_.metricsEnabled);
    }
    if (auto* bridge = reg.getService<MetricsTelemetryBridge>()) {
        bridge->setPublishEnabled(running && cfg_.metricsEnabled);
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (auto* ota = reg.getService<OtaService>()) {
        ota->setEnabled(running && cfg_.otaEnabled);
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (auto* info = reg.getService<DeviceInfo>()) {
        info->setDesiredEnabled(running && cfg_.attrsEnabled);
    }
#endif
}

esp_err_t IotApplet::start()
{
    if (state_ == embed::applet::State::Running) {
        return ESP_OK;
    }
    loadConfig();
    state_ = embed::applet::State::Running;
    applyConfig();
    ESP_LOGI(TAG,
             "started"
#if COGITOR_IOT_HAS_NTP
             " ntp=%d"
#endif
#if COGITOR_IOT_HAS_LOGS
             " logs=%d level=%s"
#endif
#if COGITOR_IOT_HAS_METRICS
             " metrics=%d period=%lus"
#endif
#if COGITOR_IOT_HAS_OTA
             " ota=%d"
#endif
#if COGITOR_IOT_HAS_ATTRS
             " attrs=%d"
#endif
#if COGITOR_IOT_HAS_NTP
             ,
             cfg_.ntpEnabled ? 1 : 0
#endif
#if COGITOR_IOT_HAS_LOGS
             ,
             cfg_.logsEnabled ? 1 : 0, levelName(cfg_.logLevel)
#endif
#if COGITOR_IOT_HAS_METRICS
             ,
             cfg_.metricsEnabled ? 1 : 0, static_cast<unsigned long>(cfg_.metricsPeriodS)
#endif
#if COGITOR_IOT_HAS_OTA
             ,
             cfg_.otaEnabled ? 1 : 0
#endif
#if COGITOR_IOT_HAS_ATTRS
             ,
             cfg_.attrsEnabled ? 1 : 0
#endif
    );
    return ESP_OK;
}

esp_err_t IotApplet::stop()
{
    state_ = embed::applet::State::Stopped;
    applyConfig();
    ESP_LOGI(TAG, "stopped (compiled iot features paused)");
    return ESP_OK;
}

std::string IotApplet::manifestJson() const
{
    // properties[] only for features compiled into the image.
    char props[896];
    size_t len = 0;
    props[len++] = '[';
    props[len] = '\0';

    auto addProp = [&](const char* jsonObj) -> bool {
        const int n = std::snprintf(props + len, sizeof(props) > len ? sizeof(props) - len : 0,
                                    "%s%s", len > 1 ? "," : "", jsonObj);
        if (n < 0 || static_cast<size_t>(n) >= (sizeof(props) > len ? sizeof(props) - len : 0)) {
            return false;
        }
        len += static_cast<size_t>(n);
        return true;
    };

#if COGITOR_IOT_HAS_NTP
    if (!addProp("{\"key\":\"ntpEnabled\",\"type\":\"boolean\",\"label\":\"Sync NTP\",\"default\":true}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (!addProp("{\"key\":\"logsEnabled\",\"type\":\"boolean\",\"label\":\"Upload logs\",\"default\":true}") ||
        !addProp("{\"key\":\"logLevel\",\"type\":\"enum\",\"label\":\"Log level\","
                 "\"values\":[\"error\",\"warn\",\"info\",\"debug\",\"verbose\"],\"default\":\"info\"}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (!addProp("{\"key\":\"metricsEnabled\",\"type\":\"boolean\",\"label\":\"Publish metrics\",\"default\":true}") ||
        !addProp("{\"key\":\"metricsPeriodS\",\"type\":\"number\",\"label\":\"Metrics period (s)\","
                 "\"min\":1,\"max\":3600,\"default\":10}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (!addProp("{\"key\":\"otaEnabled\",\"type\":\"boolean\",\"label\":\"Accept OTA\",\"default\":true}")) {
        return "{}";
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (!addProp("{\"key\":\"attrsEnabled\",\"type\":\"boolean\","
                 "\"label\":\"Desired attributes\",\"default\":true}")) {
        return "{}";
    }
#endif

    if (len + 2 > sizeof(props)) {
        return "{}";
    }
    props[len++] = ']';
    props[len] = '\0';

    char out[1280];
    std::snprintf(out, sizeof(out),
                  "{\"kind\":\"builtin\",\"title\":\"Cogitor IoT Client\",\"abi\":2,"
                  "\"description\":\"Cloud features gated by compile-time + config; uses active transport\","
                  "\"softDepends\":[\"mqtt\",\"coap\"],"
                  "\"properties\":%s}",
                  props);
    return out;
}

std::string IotApplet::configJson() const
{
    Config c = cfg_;
    if (state_ == embed::applet::State::Running) {
        auto& reg = embed::ServiceRegistry::instance();
#if COGITOR_IOT_HAS_NTP
        if (auto* ntp = reg.getService<NtpService>()) {
            c.ntpEnabled = ntp->enabled();
        }
#endif
#if COGITOR_IOT_HAS_LOGS
        if (auto* log = reg.getService<LogService>()) {
            c.logsEnabled = log->uploadEnabled();
            c.logLevel = log->minLevel();
        }
#endif
#if COGITOR_IOT_HAS_METRICS
        if (auto* metrics = reg.getService<embed::MetricsService>()) {
            c.metricsEnabled = metrics->collectEnabled();
            c.metricsPeriodS = metrics->intervalMs() / 1000u;
            if (c.metricsPeriodS < 1) {
                c.metricsPeriodS = 1;
            }
        }
#endif
#if COGITOR_IOT_HAS_OTA
        if (auto* ota = reg.getService<OtaService>()) {
            c.otaEnabled = ota->enabled();
        }
#endif
#if COGITOR_IOT_HAS_ATTRS
        if (auto* info = reg.getService<DeviceInfo>()) {
            c.attrsEnabled = info->desiredEnabled();
        }
#endif
    }

    char buf[320];
    size_t len = 0;
    buf[len++] = '{';
    buf[len] = '\0';
#if COGITOR_IOT_HAS_NTP
    appendBool(buf, sizeof(buf), len, "ntpEnabled", c.ntpEnabled);
#endif
#if COGITOR_IOT_HAS_LOGS
    appendBool(buf, sizeof(buf), len, "logsEnabled", c.logsEnabled);
    appendStr(buf, sizeof(buf), len, "logLevel", levelName(c.logLevel));
#endif
#if COGITOR_IOT_HAS_METRICS
    appendBool(buf, sizeof(buf), len, "metricsEnabled", c.metricsEnabled);
    appendU32(buf, sizeof(buf), len, "metricsPeriodS", c.metricsPeriodS);
#endif
#if COGITOR_IOT_HAS_OTA
    appendBool(buf, sizeof(buf), len, "otaEnabled", c.otaEnabled);
#endif
#if COGITOR_IOT_HAS_ATTRS
    appendBool(buf, sizeof(buf), len, "attrsEnabled", c.attrsEnabled);
#endif
    if (len + 2 <= sizeof(buf)) {
        buf[len++] = '}';
        buf[len] = '\0';
    }
    return buf;
}

esp_err_t IotApplet::setConfig(std::string_view json)
{
    if (json.empty()) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON* root = cJSON_ParseWithLength(json.data(), json.size());
    if (!root || !cJSON_IsObject(root)) {
        if (root) {
            cJSON_Delete(root);
        }
        return ESP_ERR_INVALID_ARG;
    }

    Config next = cfg_;
    bool any = false;
    const cJSON* it = nullptr;
    cJSON_ArrayForEach(it, root)
    {
        if (!it->string) {
            continue;
        }
        if (std::strcmp(it->string, "ntpEnabled") == 0) {
#if COGITOR_IOT_HAS_NTP
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.ntpEnabled = cJSON_IsTrue(it);
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else if (std::strcmp(it->string, "logsEnabled") == 0) {
#if COGITOR_IOT_HAS_LOGS
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.logsEnabled = cJSON_IsTrue(it);
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else if (std::strcmp(it->string, "logLevel") == 0) {
#if COGITOR_IOT_HAS_LOGS
            if (!cJSON_IsString(it) || !it->valuestring ||
                !parseLevel(it->valuestring, next.logLevel)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else if (std::strcmp(it->string, "metricsEnabled") == 0) {
#if COGITOR_IOT_HAS_METRICS
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.metricsEnabled = cJSON_IsTrue(it);
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else if (std::strcmp(it->string, "metricsPeriodS") == 0) {
#if COGITOR_IOT_HAS_METRICS
            if (!cJSON_IsNumber(it) || it->valueint < 1 || it->valueint > 3600) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.metricsPeriodS = static_cast<uint32_t>(it->valueint);
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else if (std::strcmp(it->string, "otaEnabled") == 0) {
#if COGITOR_IOT_HAS_OTA
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.otaEnabled = cJSON_IsTrue(it);
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else if (std::strcmp(it->string, "attrsEnabled") == 0) {
#if COGITOR_IOT_HAS_ATTRS
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.attrsEnabled = cJSON_IsTrue(it);
            any = true;
#else
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
#endif
        } else {
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
        }
    }
    cJSON_Delete(root);
    if (!any) {
        return ESP_ERR_INVALID_ARG;
    }

    cfg_ = next;
    const esp_err_t err = saveConfig();
    if (err != ESP_OK) {
        return err;
    }
    applyConfig();
    ESP_LOGI(TAG, "config applied");
    return ESP_OK;
}

void registerIotApplet(embed::applet::Runtime& rt)
{
    rt.registerFactory(std::make_unique<IotFactory>());
}

} // namespace cogitor::iot
