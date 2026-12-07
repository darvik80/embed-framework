#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "cogitor_iot/rpc_registry.hpp"
#include "embed_applet/modules.hpp"

#if EMBED_APPLET_HAS_COAP
#include "cogitor_iot/coap_transport.hpp"
#endif
#if EMBED_APPLET_HAS_MQTT
#include "cogitor_iot/mqtt_transport.hpp"
#endif

#include "embed/registry.hpp"
#include "cJSON.h"
#include "esp_log.h"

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

esp_err_t IotService::switchTransport(std::string_view name)
{
    if (!credentials_ || switching_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (name != "mqtt" && name != "coap") {
        return ESP_ERR_INVALID_ARG;
    }
#if !EMBED_APPLET_HAS_MQTT
    if (name == "mqtt") {
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
#if !EMBED_APPLET_HAS_COAP
    if (name == "coap") {
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (transport_ && name == transport_->name()) {
        return ESP_OK;
    }
#if EMBED_APPLET_HAS_COAP
    if (name == "coap" && !credentials_->hasDtlsPsk()) {
        ESP_LOGE(TAG, "switchTransport coap: no DTLS-PSK");
        return ESP_ERR_INVALID_STATE;
    }
#endif

    switching_ = true;
    ESP_LOGW(TAG, "switchTransport %s -> %s",
             transport_ ? transport_->name() : "none",
             std::string(name).c_str());

    transportConnectedSlot_.disconnect();
    transportDisconnectedSlot_.disconnect();
    transportMessageSlot_.disconnect();
    if (transport_) {
        transport_->stop();
        transport_.reset();
    }
    onDisconnected.emit(IotDisconnected{});

#if EMBED_APPLET_HAS_MQTT
    if (name == "mqtt") {
        transport_ = std::make_unique<MqttTransport>(*credentials_);
    } else
#endif
#if EMBED_APPLET_HAS_COAP
    if (name == "coap") {
        transport_ = std::make_unique<CoapTransport>(*credentials_);
    } else
#endif
    {
        switching_ = false;
        return ESP_ERR_NOT_SUPPORTED;
    }

    transportConnectedSlot_.connect(transport_->onConnected);
    transportDisconnectedSlot_.connect(transport_->onDisconnected);
    transportMessageSlot_.connect(transport_->onMessage);
    transport_->start();

    switching_ = false;
    return ESP_OK;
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

} // namespace cogitor::iot
