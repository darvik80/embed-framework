#include "cogitor_iot/device_info_service.hpp"

#include "embed_applet/runtime.hpp"
#include "embed/registry.hpp"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "sdkconfig.h"

#include <cstdio>
#include <string_view>

namespace cogitor::iot {

static const char* TAG = "ident";

/// Product-facing reported attrs (esp_app_desc fills version / project name).
static constexpr char kAppModel[] = "ESP32-S3";
static constexpr char kAppName[] = "embed-framework";
static constexpr char kAppVendor[] = "cogitor";
static constexpr char kAppProtocol[] = "iot/v1";

static const char* chipModelName(esp_chip_model_t model)
{
    switch (model) {
    case CHIP_ESP32: return "ESP32";
    case CHIP_ESP32S2: return "ESP32-S2";
    case CHIP_ESP32S3: return "ESP32-S3";
    case CHIP_ESP32C3: return "ESP32-C3";
#ifdef CHIP_ESP32C2
    case CHIP_ESP32C2: return "ESP32-C2";
#endif
#ifdef CHIP_ESP32C6
    case CHIP_ESP32C6: return "ESP32-C6";
#endif
#ifdef CHIP_ESP32H2
    case CHIP_ESP32H2: return "ESP32-H2";
#endif
#ifdef CHIP_ESP32P4
    case CHIP_ESP32P4: return "ESP32-P4";
#endif
    default: return CONFIG_IDF_TARGET;
    }
}

void DeviceInfo::start()
{
    auto& reg = embed::ServiceRegistry::instance();
    iot_ = reg.getService<IotService>();
    if (!iot_) {
        ESP_LOGE(TAG, "IotService missing");
        return;
    }
    connectedSlot_.connect(iot_->onConnected);
#if COGITOR_IOT_HAS_ATTRS
    attrUpdateSlot_.connect(iot_->onAttributeUpdate);
    attrResponseSlot_.connect(iot_->onAttributeResponse);
    ESP_LOGD(TAG, "report on; desired=%d", desiredEnabled_ ? 1 : 0);
#else
    ESP_LOGD(TAG, "report on (no desired)");
#endif
}

void DeviceInfo::stop()
{
    connectedSlot_.disconnect();
#if COGITOR_IOT_HAS_ATTRS
    attrUpdateSlot_.disconnect();
    attrResponseSlot_.disconnect();
#endif
    iot_ = nullptr;
}

void DeviceInfo::publishReported(IotService* iot)
{
    const esp_app_desc_t* app = esp_app_get_description();
    const char* version = (app && app->version[0]) ? app->version : "0.0.0";
    const char* appName = (app && app->project_name[0]) ? app->project_name : kAppName;
    const char* idfVer = (app && app->idf_ver[0]) ? app->idf_ver : "";

    esp_chip_info_t chip{};
    esp_chip_info(&chip);

    uint8_t mac[6]{};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char macStr[18];
    std::snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    AttributeBuilder attrs;
    attrs.add("version", version)
        .add("model", kAppModel)
        .add("appName", appName)
        .add("vendor", kAppVendor)
        .add("protocol", kAppProtocol)
        .add("productId", iot->credentials().productId())
        .add("deviceId", iot->credentials().deviceId())
        .add("chip", chipModelName(chip.model))
        .add("chipCores", static_cast<int>(chip.cores))
        .add("idfVersion", idfVer)
        .add("mac", macStr);

    auto& art = embed::applet::Runtime::instance();
    attrs.addRawJson("features", art.featuresReportedJson())
        .addRawJson("apps", art.appsReportedJson())
        .addRawJson("transport", art.transportReportedJson())
        // Clear stale script/editor attrs from older firmwares.
        .addRawJson("script", "null");

    const int msgId = iot->publishAttributes(attrs, 1);
    ESP_LOGD(TAG, "report id=%d ver=%s", msgId, version);
    iot->publishOtaVersion(version, "main", 1);
}

void DeviceInfo::onConnected(const IotConnected&, void* ctx)
{
    auto* self = static_cast<DeviceInfo*>(ctx);
    if (!self->iot_) {
        return;
    }

    publishReported(self->iot_);

#if COGITOR_IOT_HAS_ATTRS
    if (!self->desiredEnabled_) {
        ESP_LOGD(TAG, "desired skipped");
        return;
    }
    AttributeRequestBuilder req;
    req.desiredAll();
    std::string reqId;
    const int msgId = self->iot_->requestAttributes(req, reqId, 1);
    ESP_LOGD(TAG, "desired req id=%d rid=%s", msgId, reqId.c_str());
#endif
}

#if COGITOR_IOT_HAS_ATTRS
void DeviceInfo::onAttrUpdate(const AttributeUpdate& upd, void* ctx)
{
    auto* self = static_cast<DeviceInfo*>(ctx);
    embed::payload_ref payload = upd.payload;
    const_cast<AttributeUpdate&>(upd).payload = {};
    if (!self->desiredEnabled_) {
        payload.free();
        return;
    }
    auto parsed = parseAttributeUpdate(payload.view());
    payload.free();
    ESP_LOGD(TAG, "desired len=%u", static_cast<unsigned>(parsed.desiredJson.size()));
}

void DeviceInfo::onAttrResponse(const AttributeResponse& res, void* ctx)
{
    auto* self = static_cast<DeviceInfo*>(ctx);
    embed::payload_ref payload = res.payload;
    const_cast<AttributeResponse&>(res).payload = {};
    if (!self->desiredEnabled_) {
        payload.free();
        return;
    }
    auto parsed = parseAttributeResponse(payload.view());
    payload.free();
    ESP_LOGD(TAG, "attr rsp rid=%s rep=%u des=%u",
             res.requestId.c_str(),
             static_cast<unsigned>(parsed.reportedJson.size()),
             static_cast<unsigned>(parsed.desiredJson.size()));
}
#endif

} // namespace cogitor::iot
