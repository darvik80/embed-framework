#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/iot_features.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "cogitor_iot/rpc_registry.hpp"
#include "embed_applet/modules.hpp"
#include "embed_core/nvs_store.hpp"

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

#include "embed/registry.hpp"
#include "cJSON.h"
#include "esp_log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace cogitor::iot {

static const char* TAG = "iot";

IotService::IotService(const CogitorCredentials& credentials,
                       std::unique_ptr<IotTransport> transport)
    : credentials_(&credentials)
    , transport_(std::move(transport))
    , rpc_(std::make_unique<RpcRegistry>())
{}

void IotService::start()
{
    if (!transport_) {
        ESP_LOGE(TAG, "no transport");
        return;
    }
    transportConnectedSlot_.connect(transport_->onConnected);
    transportDisconnectedSlot_.connect(transport_->onDisconnected);
    transportMessageSlot_.connect(transport_->onMessage);

    ESP_LOGD(TAG, "start tx=%s style=%s %.*s.%.*s",
             transport_->name(),
             credentials_->topicStyle() == TopicStyle::Short ? "short" : "full",
             static_cast<int>(credentials_->productId().size()), credentials_->productId().data(),
             static_cast<int>(credentials_->deviceId().size()), credentials_->deviceId().data());

    transport_->start();
}

void IotService::stop()
{
    if (transport_) {
        transport_->stop();
    }
    transportConnectedSlot_.disconnect();
    transportDisconnectedSlot_.disconnect();
    transportMessageSlot_.disconnect();
    ESP_LOGD(TAG, "stop");
}

std::string IotService::allocRequestId()
{
    const uint32_t id = nextRequestId_++;
    if (nextRequestId_ == 0) nextRequestId_ = 1;
    return std::to_string(id);
}

int IotService::publishRaw(Channel ch, std::string_view json, int qos, bool retain)
{
    if (!transport_ || json.empty()) return -1;
    if (!transport_->isConnected()) {
        ESP_LOGW(TAG, "publish: %s not connected (%.*s)", transport_->name(),
                 static_cast<int>(channelPath(ch).size()), channelPath(ch).data());
        return -1;
    }
    return transport_->send(ch, json, qos, retain);
}

int IotService::publishTelemetry(std::string_view json, int qos)
{
    return publishRaw(Channel::Telemetry, json, qos);
}

int IotService::publishTelemetry(const TelemetryBuilder& builder, int qos)
{
    if (builder.empty()) {
        ESP_LOGW(TAG, "publishTelemetry: builder empty");
        return -1;
    }
    const std::string json = builder.build();
    if (json.empty()) return -1;
    return publishTelemetry(std::string_view(json), qos);
}

int IotService::publishTelemetry(const TelemetryBatch& batch, int qos)
{
    if (batch.empty()) {
        ESP_LOGW(TAG, "publishTelemetry: batch empty");
        return -1;
    }
    const std::string json = batch.build();
    if (json.empty()) return -1;
    return publishTelemetry(std::string_view(json), qos);
}

int IotService::publishEvents(std::string_view json, int qos)
{
    return publishRaw(Channel::Events, json, qos);
}

int IotService::publishAttributes(std::string_view json, int qos)
{
    return publishRaw(Channel::AttrReport, json, qos);
}

int IotService::publishAttributes(const AttributeBuilder& builder, int qos)
{
    if (builder.empty()) {
        ESP_LOGW(TAG, "publishAttributes: builder empty");
        return -1;
    }
    const std::string json = builder.build();
    if (json.empty()) return -1;
    return publishAttributes(std::string_view(json), qos);
}

int IotService::requestAttributes(const AttributeRequestBuilder& request, int qos)
{
    std::string unused;
    return requestAttributes(request, unused, qos);
}

int IotService::requestAttributes(const AttributeRequestBuilder& request,
                                  std::string& outRequestId,
                                  int qos)
{
    if (request.empty()) {
        ESP_LOGW(TAG, "requestAttributes: no keys");
        return -1;
    }

    outRequestId = allocRequestId();
    AttributeRequestBuilder withId = request;
    withId.id(outRequestId);
    const std::string json = withId.build();
    if (json.empty()) return -1;
    return publishRaw(Channel::AttrRequest, json, qos);
}

int IotService::respondRpc(std::string_view requestId,
                           int code,
                           std::string_view message,
                           std::string_view dataJson,
                           int qos)
{
    if (requestId.empty()) return -1;

    const std::string requestIdStr(requestId);
    const std::string messageStr(message);
    const std::string dataStr(dataJson);

    cJSON* root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON_AddStringToObject(root, "id", requestIdStr.c_str());
    cJSON_AddNumberToObject(root, "code", code);
    cJSON_AddStringToObject(root, "message", messageStr.c_str());

    if (!dataStr.empty()) {
        cJSON* data = cJSON_ParseWithLength(dataStr.data(), dataStr.size());
        if (data) {
            cJSON_AddItemToObject(root, "data", data);
        } else {
            cJSON_AddNullToObject(root, "data");
        }
    } else {
        cJSON_AddNullToObject(root, "data");
    }

    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return -1;
    const int msgId = publishRaw(Channel::RpcResponse, printed, qos);
    free(printed);
    return msgId;
}

int IotService::requestNtp(std::string& outRequestId, int64_t deviceSendTimeMs, int qos)
{
    outRequestId = allocRequestId();
    cJSON* root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON_AddStringToObject(root, "id", outRequestId.c_str());
    cJSON_AddNumberToObject(root, "deviceSendTime", static_cast<double>(deviceSendTimeMs));
    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return -1;
    const int msgId = publishRaw(Channel::NtpRequest, printed, qos);
    free(printed);
    return msgId;
}

int IotService::publishOtaVersion(std::string_view version,
                                         std::string_view module,
                                         int qos)
{
    const std::string versionStr(version);
    const std::string moduleStr(module);
    cJSON* root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON_AddStringToObject(root, "version", versionStr.c_str());
    cJSON_AddStringToObject(root, "module", moduleStr.c_str());
    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return -1;
    const int msgId = publishRaw(Channel::OtaVersion, printed, qos);
    free(printed);
    return msgId;
}

int IotService::publishOtaQuery(std::string_view module,
                                       std::string_view version,
                                       int qos)
{
    const std::string moduleStr(module);
    const std::string versionStr(version);
    cJSON* root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON_AddStringToObject(root, "module", moduleStr.c_str());
    if (!versionStr.empty()) {
        cJSON_AddStringToObject(root, "version", versionStr.c_str());
    }
    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return -1;
    const int msgId = publishRaw(Channel::OtaQuery, printed, qos);
    free(printed);
    return msgId;
}

int IotService::publishOtaProgress(std::string_view module,
                                          int step,
                                          std::string_view desc,
                                          int qos)
{
    const std::string moduleStr(module);
    const std::string descStr(desc);
    cJSON* root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON_AddStringToObject(root, "module", moduleStr.c_str());
    cJSON_AddNumberToObject(root, "step", step);
    cJSON_AddStringToObject(root, "desc", descStr.c_str());
    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return -1;
    const int msgId = publishRaw(Channel::OtaProgress, printed, qos);
    free(printed);
    return msgId;
}

int IotService::publishLogs(std::string_view json, int qos)
{
    return publishRaw(Channel::Logs, json, qos);
}

void IotService::onTransportConnected(const TransportConnected& msg, void* ctx)
{
    auto* self = static_cast<IotService*>(ctx);
    ESP_LOGI(TAG, "%s up %s", self->transport_->name(), msg.endpoint.c_str());
    IotConnected out{};
    out.endpoint = msg.endpoint.c_str();
    self->onConnected.emit(out);
}

void IotService::onTransportDisconnected(const TransportDisconnected& msg, void* ctx)
{
    auto* self = static_cast<IotService*>(ctx);
    ESP_LOGW(TAG, "%s session down (reason=%u)", self->transport_->name(), msg.reason);
    IotDisconnected out{};
    out.reason = msg.reason;
    self->onDisconnected.emit(out);
}

void IotService::onTransportMessage(const TransportMessage& msg, void* ctx)
{
    auto* self = static_cast<IotService*>(ctx);
    embed::payload_ref payload = msg.payload;
    const_cast<TransportMessage&>(msg).payload = {};
    self->handleMessage(msg.channel, payload);
}

void IotService::handleMessage(Channel ch, embed::payload_ref payload)
{
    const std::string_view view = payload.view();

    if (ch == Channel::RpcRequest) {
        RpcRequest req{};
        if (!parseRpcRequest(view, req)) {
            ESP_LOGW(TAG, "RPC request: invalid JSON");
            payload.free();
            return;
        }
        payload.free(); // params live in req.params now
        ESP_LOGD(TAG, "RPC req id=%s method=%s",
                 req.requestId.c_str(), req.method.c_str());
        // Dispatch in-place (no second fat Signal). onRpcRequest is metadata-only
        // for optional listeners — emit a copy without transferring params ownership.
        if (rpc_ && !rpc_->dispatch(*this, req)) {
            respondRpc(req.requestId.c_str(), 404, "unknown method");
        }
        req.params.free();
        return;
    }

    if (ch == Channel::AttrResponse) {
        AttributeResponse res{};
        const std::string id = parseJsonId(view);
        res.requestId = id.c_str();
        res.payload = payload;
        payload = {};
        if (!onAttributeResponse.emit(res)) {
            res.payload.free();
        }
        return;
    }

    if (ch == Channel::AttrUpdate) {
        AttributeUpdate upd{};
        upd.payload = payload;
        payload = {};
        if (!onAttributeUpdate.emit(upd)) {
            upd.payload.free();
        }
        return;
    }

    if (ch == Channel::NtpResponse) {
        NtpResponse res{};
        const std::string id = parseJsonId(view);
        res.requestId = id.c_str();
        cJSON* root = cJSON_ParseWithLength(view.data(), view.size());
        if (root) {
            cJSON* a = cJSON_GetObjectItemCaseSensitive(root, "deviceSendTime");
            cJSON* b = cJSON_GetObjectItemCaseSensitive(root, "serverRecvTime");
            cJSON* c = cJSON_GetObjectItemCaseSensitive(root, "serverSendTime");
            cJSON* st = cJSON_GetObjectItemCaseSensitive(root, "serverTime");
            if (cJSON_IsNumber(a)) res.deviceSendTime = static_cast<int64_t>(a->valuedouble);
            if (cJSON_IsNumber(b)) res.serverRecvTime = static_cast<int64_t>(b->valuedouble);
            if (cJSON_IsNumber(c)) res.serverSendTime = static_cast<int64_t>(c->valuedouble);
            // CoAP shorthand: {"serverTime":…} — treat as serverSendTime.
            if (res.serverSendTime == 0 && cJSON_IsNumber(st)) {
                res.serverSendTime = static_cast<int64_t>(st->valuedouble);
                if (res.serverRecvTime == 0) res.serverRecvTime = res.serverSendTime;
            }
            cJSON_Delete(root);
        }
        payload.free();
        onNtpResponse.emit(res);
        return;
    }

    if (ch == Channel::OtaUpdate) {
        ESP_LOGI(TAG, "ota %.*s (%u B)",
                 static_cast<int>(channelPath(ch).size()), channelPath(ch).data(),
                 static_cast<unsigned>(payload.len));
        OtaUpdate upd{};
        upd.payload = payload;
        payload = {};
        if (!onOtaUpdate.emit(upd)) {
            upd.payload.free();
        }
        return;
    }

    if (ch == Channel::OtaCancel) {
        ESP_LOGI(TAG, "ota cancel %.*s",
                 static_cast<int>(channelPath(ch).size()), channelPath(ch).data());
        OtaCancel cancel{};
        cancel.payload = payload;
        payload = {};
        if (!onOtaCancel.emit(cancel)) {
            cancel.payload.free();
        }
        return;
    }

    payload.free();
}

namespace {

constexpr char kFeaturesNvsNs[] = "applets";
constexpr char kFeaturesNvsKey[] = "iot_cfg";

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

/// Append `"key":value` (or `,"key":value`) into buf; returns false on overflow.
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

const char* IotService::levelName(int level)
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

bool IotService::parseLevel(std::string_view s, int& out)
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

void IotService::loadFeaturesConfig()
{
#if COGITOR_IOT_HAS_METRICS
    features_.metricsPeriodS = defaultMetricsPeriodS();
#endif

    embed::NvsStore nvs;
    char buf[384]{};
    if (nvs.open(kFeaturesNvsNs, NVS_READONLY) != ESP_OK) {
        return;
    }
    if (!nvs.getString(kFeaturesNvsKey, buf, sizeof(buf)) || !buf[0]) {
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
        features_.ntpEnabled = cJSON_IsTrue(ntp);
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (const cJSON* logs = cJSON_GetObjectItem(root, "logsEnabled"); cJSON_IsBool(logs)) {
        features_.logsEnabled = cJSON_IsTrue(logs);
    }
    if (const cJSON* lvl = cJSON_GetObjectItem(root, "logLevel");
        cJSON_IsString(lvl) && lvl->valuestring) {
        int v = features_.logLevel;
        if (parseLevel(lvl->valuestring, v)) {
            features_.logLevel = v;
        }
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (const cJSON* m = cJSON_GetObjectItem(root, "metricsEnabled"); cJSON_IsBool(m)) {
        features_.metricsEnabled = cJSON_IsTrue(m);
    }
    if (const cJSON* p = cJSON_GetObjectItem(root, "metricsPeriodS"); cJSON_IsNumber(p)) {
        const int v = p->valueint;
        if (v >= 1 && v <= 3600) {
            features_.metricsPeriodS = static_cast<uint32_t>(v);
        }
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (const cJSON* ota = cJSON_GetObjectItem(root, "otaEnabled"); cJSON_IsBool(ota)) {
        features_.otaEnabled = cJSON_IsTrue(ota);
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (const cJSON* attrs = cJSON_GetObjectItem(root, "attrsEnabled"); cJSON_IsBool(attrs)) {
        features_.attrsEnabled = cJSON_IsTrue(attrs);
    }
#endif
    cJSON_Delete(root);
}

esp_err_t IotService::saveFeaturesConfig() const
{
    char buf[320];
    size_t len = 0;
    buf[len++] = '{';
    buf[len] = '\0';
#if COGITOR_IOT_HAS_NTP
    if (!appendBool(buf, sizeof(buf), len, "ntpEnabled", features_.ntpEnabled)) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (!appendBool(buf, sizeof(buf), len, "logsEnabled", features_.logsEnabled) ||
        !appendStr(buf, sizeof(buf), len, "logLevel", levelName(features_.logLevel))) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (!appendBool(buf, sizeof(buf), len, "metricsEnabled", features_.metricsEnabled) ||
        !appendU32(buf, sizeof(buf), len, "metricsPeriodS", features_.metricsPeriodS)) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (!appendBool(buf, sizeof(buf), len, "otaEnabled", features_.otaEnabled)) {
        return ESP_ERR_NO_MEM;
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (!appendBool(buf, sizeof(buf), len, "attrsEnabled", features_.attrsEnabled)) {
        return ESP_ERR_NO_MEM;
    }
#endif
    if (len + 2 > sizeof(buf)) {
        return ESP_ERR_NO_MEM;
    }
    buf[len++] = '}';
    buf[len] = '\0';

    embed::NvsStore nvs;
    esp_err_t err = nvs.open(kFeaturesNvsNs, NVS_READWRITE);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs.setString(kFeaturesNvsKey, buf);
    if (err == ESP_OK) {
        err = nvs.commit();
    }
    nvs.close();
    return err;
}

void IotService::applyFeatures() const
{
    auto& reg = embed::ServiceRegistry::instance();

#if COGITOR_IOT_HAS_NTP
    if (auto* ntp = reg.getService<NtpService>()) {
        ntp->setEnabled(featuresRunning_ && features_.ntpEnabled);
    }
#endif
#if COGITOR_IOT_HAS_LOGS
    if (auto* log = reg.getService<LogService>()) {
        log->setUploadEnabled(featuresRunning_ && features_.logsEnabled);
        log->setMinLevel(features_.logLevel);
    }
#endif
#if COGITOR_IOT_HAS_METRICS
    if (auto* metrics = reg.getService<embed::MetricsService>()) {
        metrics->setIntervalMs(features_.metricsPeriodS * 1000u);
        metrics->setCollectEnabled(featuresRunning_ && features_.metricsEnabled);
    }
    if (auto* bridge = reg.getService<MetricsTelemetryBridge>()) {
        bridge->setPublishEnabled(featuresRunning_ && features_.metricsEnabled);
    }
#endif
#if COGITOR_IOT_HAS_OTA
    if (auto* ota = reg.getService<OtaService>()) {
        ota->setEnabled(featuresRunning_ && features_.otaEnabled);
    }
#endif
#if COGITOR_IOT_HAS_ATTRS
    if (auto* info = reg.getService<DeviceInfo>()) {
        info->setDesiredEnabled(featuresRunning_ && features_.attrsEnabled);
    }
#endif
}

void IotService::enableFeatures()
{
    if (featuresRunning_) {
        return;
    }
    loadFeaturesConfig();
    featuresRunning_ = true;
    applyFeatures();
    ESP_LOGD(TAG, "features on ntp=%d logs=%d level=%s metrics=%d ota=%d attrs=%d",
             features_.ntpEnabled ? 1 : 0, features_.logsEnabled ? 1 : 0,
             levelName(features_.logLevel), features_.metricsEnabled ? 1 : 0,
             features_.otaEnabled ? 1 : 0, features_.attrsEnabled ? 1 : 0);
}

void IotService::disableFeatures()
{
    featuresRunning_ = false;
    applyFeatures();
    ESP_LOGD(TAG, "features off");
}

std::string IotService::featuresConfigJson() const
{
    Features c = features_;
    if (featuresRunning_) {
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

esp_err_t IotService::setFeaturesConfig(std::string_view json)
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

    Features next = features_;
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

    features_ = next;
    const esp_err_t err = saveFeaturesConfig();
    if (err != ESP_OK) {
        return err;
    }
    applyFeatures();
    ESP_LOGD(TAG, "features cfg ok");
    return ESP_OK;
}

} // namespace cogitor::iot
