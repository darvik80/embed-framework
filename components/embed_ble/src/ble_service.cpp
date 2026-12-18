#include "embed_ble/ble_service.hpp"

#include "esp_log.h"
#include "sdkconfig.h"

#if defined(CONFIG_EMBED_BLE_BACKEND_INTERNAL) && CONFIG_EMBED_BLE_BACKEND_INTERNAL

#if !defined(CONFIG_BT_NIMBLE_ENABLED) || !CONFIG_BT_NIMBLE_ENABLED
#error "EMBED_BLE_BACKEND_INTERNAL requires CONFIG_BT_NIMBLE_ENABLED=y"
#endif

#include "embed/types.hpp"
#include "embed_applet/console.hpp"
#include "embed_core/device_settings.hpp"

#include "esp_mac.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include <cstdio>
#include <cstring>

extern "C" void ble_store_config_init(void);

namespace embed {

namespace {

constexpr const char* TAG = "ble";

constexpr ble_uuid16_t kUuidProvSvc = BLE_UUID16_INIT(0xFFE0);
constexpr ble_uuid16_t kUuidSsid    = BLE_UUID16_INIT(0xFFE1);
constexpr ble_uuid16_t kUuidPass    = BLE_UUID16_INIT(0xFFE2);
constexpr ble_uuid16_t kUuidApply   = BLE_UUID16_INIT(0xFFE3);
constexpr ble_uuid16_t kUuidConsSvc = BLE_UUID16_INIT(0xFFF0);
constexpr ble_uuid16_t kUuidRx      = BLE_UUID16_INIT(0xFFF1);
constexpr ble_uuid16_t kUuidTx      = BLE_UUID16_INIT(0xFFF2);

struct GattTables {
    ble_gatt_chr_def prov[4]{};
    ble_gatt_chr_def cons[3]{};
    ble_gatt_svc_def svcs[3]{};
    bool registered = false;
};

GattTables& gattTables()
{
    static GattTables t;
    return t;
}

} // namespace

struct BleService::Impl {
    BleService* owner = nullptr;
    bool hostUp = false;
    bool wantAdv = false;
    uint8_t ownAddrType = 0;
    uint16_t connHandle = BLE_HS_CONN_HANDLE_NONE;
    uint16_t hSsid = 0;
    uint16_t hPass = 0;
    uint16_t hApply = 0;
    uint16_t hRx = 0;
    uint16_t hTx = 0;
    embed::array<char, 33> ssid{};
    embed::array<char, 65> pass{};
    embed::array<char, 320> line{};
    size_t lineLen = 0;
    char name[16] = "embed-ble";
    SemaphoreHandle_t synced = nullptr;

    static Impl* active;

    static void hostTask(void* param);
    static void onReset(int reason);
    static void onSync();
    static int gapEvent(struct ble_gap_event* event, void* arg);
    static int gattAccess(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt* ctxt,
                          void* arg);

    void wireGatt();
    esp_err_t startHost();
    esp_err_t startAdv();
    void stopAdv();
    void disconnectPeer();
    void shutdownHost();
    esp_err_t applyWifiCreds();
    void onRxBytes(const uint8_t* data, uint16_t len);
    void fillAdvName();
};

BleService::Impl* BleService::Impl::active = nullptr;

void BleService::Impl::hostTask(void* /*param*/)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void BleService::Impl::onReset(int reason)
{
    ESP_LOGW(TAG, "nimble reset reason=%d", reason);
}

void BleService::Impl::onSync()
{
    Impl* self = active;
    if (!self) return;

    int rc = ble_hs_id_infer_auto(0, &self->ownAddrType);
    if (rc != 0) {
        ESP_LOGE(TAG, "addr infer rc=%d", rc);
        return;
    }
    if (self->wantAdv) {
        (void)self->startAdv();
    }
    if (self->synced) {
        xSemaphoreGive(self->synced);
    }
}

int BleService::Impl::gapEvent(struct ble_gap_event* event, void* arg)
{
    auto* self = static_cast<Impl*>(arg);
    if (!self || !self->owner) return 0;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            self->connHandle = event->connect.conn_handle;
            struct ble_gap_conn_desc desc{};
            if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
                BleConnected msg{};
                std::memcpy(msg.addr, desc.peer_id_addr.val, 6);
                msg.addr_type = desc.peer_id_addr.type;
                ESP_LOGI(TAG, "connected");
                self->owner->onConnected.emit(msg);
            }
        } else if (self->wantAdv) {
            (void)self->startAdv();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT: {
        BleDisconnected msg{};
        msg.reason = static_cast<uint8_t>(event->disconnect.reason & 0xFF);
        ESP_LOGI(TAG, "disconnected reason=%u", static_cast<unsigned>(msg.reason));
        self->owner->onDisconnected.emit(msg);
        self->connHandle = BLE_HS_CONN_HANDLE_NONE;
        self->lineLen = 0;
        if (self->wantAdv) {
            (void)self->startAdv();
        }
        return 0;
    }

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (self->wantAdv) {
            (void)self->startAdv();
        }
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGD(TAG, "subscribe attr=%u notify=%u", event->subscribe.attr_handle,
                 event->subscribe.cur_notify);
        return 0;

    default:
        return 0;
    }
}

int BleService::Impl::gattAccess(uint16_t /*conn*/, uint16_t attr,
                                 struct ble_gatt_access_ctxt* ctxt, void* arg)
{
    auto* self = static_cast<Impl*>(arg);
    if (!self || !self->owner) return BLE_ATT_ERR_UNLIKELY;

    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if (attr == self->hSsid) {
            const int rc = os_mbuf_append(ctxt->om, self->ssid.data(), std::strlen(self->ssid.data()));
            return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return BLE_ATT_ERR_UNLIKELY;

    case BLE_GATT_ACCESS_OP_WRITE_CHR: {
        uint16_t omLen = OS_MBUF_PKTLEN(ctxt->om);
        uint8_t buf[244];
        if (omLen > sizeof buf) omLen = sizeof buf;
        if (ble_hs_mbuf_to_flat(ctxt->om, buf, omLen, &omLen) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        BleWriteMsg signal{};
        signal.handle = attr;
        signal.len = omLen;
        self->owner->onWrite.emit(signal);

        if (attr == self->hSsid && omLen > 0) {
            const size_t n = omLen < sizeof self->ssid - 1 ? omLen : sizeof self->ssid - 1;
            std::memcpy(self->ssid.data(), buf, n);
            self->ssid[n] = '\0';
        } else if (attr == self->hPass) {
            const size_t n = omLen < sizeof self->pass - 1 ? omLen : sizeof self->pass - 1;
            std::memcpy(self->pass.data(), buf, n);
            self->pass[n] = '\0';
        } else if (attr == self->hApply && omLen > 0 && buf[0] != 0) {
            (void)self->applyWifiCreds();
        } else if (attr == self->hRx && omLen > 0) {
            self->onRxBytes(buf, omLen);
        }
        return 0;
    }

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

void BleService::Impl::onRxBytes(const uint8_t* data, uint16_t len)
{
    for (uint16_t i = 0; i < len; ++i) {
        const char c = static_cast<char>(data[i]);
        if (c == '\r') continue;
        if (c == '\n') {
            line[lineLen] = '\0';
            char out[applet::Console::kReplyCap]{};
            (void)applet::Console::instance().execLine(line.data(), out, sizeof out);
            if (connHandle != BLE_HS_CONN_HANDLE_NONE && hTx != 0 && out[0] != '\0') {
                struct os_mbuf* om =
                    ble_hs_mbuf_from_flat(out, static_cast<uint16_t>(std::strlen(out)));
                if (om) {
                    (void)ble_gatts_notify_custom(connHandle, hTx, om);
                }
            }
            lineLen = 0;
        } else if (lineLen + 1 < sizeof line) {
            line[lineLen++] = c;
        } else {
            lineLen = 0;
        }
    }
}

esp_err_t BleService::Impl::applyWifiCreds()
{
    if (ssid[0] == '\0') {
        ESP_LOGW(TAG, "apply: empty ssid");
        return ESP_ERR_INVALID_ARG;
    }
    WifiSettings ws{};
    std::strncpy(ws.ssid.data(), ssid.data(), ws.ssid.size() - 1);
    std::strncpy(ws.password.data(), pass.data(), ws.password.size() - 1);
    const esp_err_t err = saveWifiSettings(ws);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save wifi: %s", esp_err_to_name(err));
        return err;
    }

    wifi_config_t cfg{};
    std::strncpy(reinterpret_cast<char*>(cfg.sta.ssid), ws.ssid.data(), sizeof cfg.sta.ssid - 1);
    std::strncpy(reinterpret_cast<char*>(cfg.sta.password), ws.password.data(),
                 sizeof cfg.sta.password - 1);
    esp_err_t werr = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (werr != ESP_OK) {
        ESP_LOGW(TAG, "wifi set_config: %s", esp_err_to_name(werr));
        return werr;
    }
    (void)esp_wifi_disconnect();
    werr = esp_wifi_connect();
    ESP_LOGI(TAG, "wifi reconnect ssid=%s err=%s", ws.ssid.data(), esp_err_to_name(werr));
    return werr;
}

void BleService::Impl::fillAdvName()
{
    uint8_t mac[6]{};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        std::snprintf(name, sizeof name, "embed-%02X%02X", mac[4], mac[5]);
    } else {
        std::strncpy(name, "embed-ble", sizeof name - 1);
    }
}

esp_err_t BleService::Impl::startAdv()
{
    fillAdvName();
    (void)ble_svc_gap_device_name_set(name);

    struct ble_hs_adv_fields fields{};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = reinterpret_cast<const uint8_t*>(name);
    fields.name_len = static_cast<uint8_t>(std::strlen(name));
    fields.name_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv fields rc=%d", rc);
        return ESP_FAIL;
    }

    struct ble_gap_adv_params adv{};
    adv.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(ownAddrType, nullptr, BLE_HS_FOREVER, &adv, gapEvent, this);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "adv start rc=%d", rc);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "advertising as %s", name);
    return ESP_OK;
}

void BleService::Impl::stopAdv()
{
    wantAdv = false;
    if (ble_gap_adv_active()) {
        (void)ble_gap_adv_stop();
    }
}

void BleService::Impl::disconnectPeer()
{
    if (connHandle != BLE_HS_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(connHandle, BLE_ERR_REM_USER_CONN_TERM);
        connHandle = BLE_HS_CONN_HANDLE_NONE;
    }
}

void BleService::Impl::wireGatt()
{
    GattTables& t = gattTables();
    t.prov[0].uuid = &kUuidSsid.u;
    t.prov[0].access_cb = gattAccess;
    t.prov[0].arg = this;
    t.prov[0].flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE;
    t.prov[0].val_handle = &hSsid;

    t.prov[1].uuid = &kUuidPass.u;
    t.prov[1].access_cb = gattAccess;
    t.prov[1].arg = this;
    t.prov[1].flags = BLE_GATT_CHR_F_WRITE;
    t.prov[1].val_handle = &hPass;

    t.prov[2].uuid = &kUuidApply.u;
    t.prov[2].access_cb = gattAccess;
    t.prov[2].arg = this;
    t.prov[2].flags = BLE_GATT_CHR_F_WRITE;
    t.prov[2].val_handle = &hApply;

    t.prov[3] = {};

    t.cons[0].uuid = &kUuidRx.u;
    t.cons[0].access_cb = gattAccess;
    t.cons[0].arg = this;
    t.cons[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP;
    t.cons[0].val_handle = &hRx;

    t.cons[1].uuid = &kUuidTx.u;
    t.cons[1].access_cb = gattAccess;
    t.cons[1].arg = this;
    t.cons[1].flags = BLE_GATT_CHR_F_NOTIFY;
    t.cons[1].val_handle = &hTx;

    t.cons[2] = {};

    t.svcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    t.svcs[0].uuid = &kUuidProvSvc.u;
    t.svcs[0].characteristics = t.prov;

    t.svcs[1].type = BLE_GATT_SVC_TYPE_PRIMARY;
    t.svcs[1].uuid = &kUuidConsSvc.u;
    t.svcs[1].characteristics = t.cons;

    t.svcs[2] = {};
}

esp_err_t BleService::Impl::startHost()
{
    if (hostUp) return ESP_OK;

    active = this;
    if (!synced) {
        synced = xSemaphoreCreateBinary();
        if (!synced) return ESP_ERR_NO_MEM;
    }

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.reset_cb = onReset;
    ble_hs_cfg.sync_cb = onSync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    ble_svc_gap_init();
    ble_svc_gatt_init();

    wireGatt();
    GattTables& t = gattTables();
    int rc = ble_gatts_count_cfg(t.svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "gatts_count_cfg rc=%d", rc);
        return ESP_FAIL;
    }
    rc = ble_gatts_add_svcs(t.svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "gatts_add_svcs rc=%d", rc);
        return ESP_FAIL;
    }
    t.registered = true;

    WifiSettings ws{};
    if (loadWifiSettings(ws) && ws.ssid[0] != '\0') {
        std::strncpy(ssid.data(), ws.ssid.data(), ssid.size() - 1);
    }

    ble_store_config_init();
    nimble_port_freertos_init(hostTask);
    hostUp = true;
    return ESP_OK;
}

void BleService::Impl::shutdownHost()
{
    stopAdv();
    disconnectPeer();
    if (!hostUp) return;

    (void)nimble_port_stop();
    nimble_port_deinit();
    hostUp = false;
    gattTables().registered = false;
    active = nullptr;
    if (synced) {
        vSemaphoreDelete(synced);
        synced = nullptr;
    }
}

BleService::BleService() = default;

BleService::~BleService()
{
    stop();
}

void BleService::start()
{
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
        impl_->owner = this;
    }
}

void BleService::stop()
{
    disable();
    if (impl_) {
        impl_->shutdownHost();
        impl_.reset();
    }
}

esp_err_t BleService::enable()
{
    if (state_ == applet::State::Running) return ESP_OK;
    start();
    if (!impl_) return ESP_ERR_NO_MEM;

    WifiSettings ws{};
    if (loadWifiSettings(ws) && ws.ssid[0] != '\0') {
        std::strncpy(impl_->ssid.data(), ws.ssid.data(), impl_->ssid.size() - 1);
    }

    impl_->wantAdv = true;
    const bool first = !impl_->hostUp;
    esp_err_t err = impl_->startHost();
    if (err != ESP_OK) {
        impl_->wantAdv = false;
        return err;
    }

    if (first && impl_->synced) {
        if (xSemaphoreTake(impl_->synced, pdMS_TO_TICKS(5000)) != pdTRUE) {
            ESP_LOGW(TAG, "sync timeout — trying advertise anyway");
            (void)impl_->startAdv();
        }
    } else {
        err = impl_->startAdv();
        if (err != ESP_OK) {
            impl_->wantAdv = false;
            return err;
        }
    }

    state_ = applet::State::Running;
    return ESP_OK;
}

void BleService::disable()
{
    if (state_ == applet::State::Stopped) return;
    if (impl_) {
        impl_->stopAdv();
        impl_->disconnectPeer();
    }
    state_ = applet::State::Stopped;
    ESP_LOGI(TAG, "stopped");
}

} // namespace embed

#else // NETBRIDGE (or other): BleBridgeService overrides; base stays inert

namespace embed {

namespace {
constexpr const char* TAG = "ble";
}

BleService::BleService() = default;
BleService::~BleService() = default;

void BleService::start() {}

void BleService::stop()
{
    disable();
}

esp_err_t BleService::enable()
{
    ESP_LOGW(TAG, "internal BLE backend not selected");
    return ESP_ERR_NOT_SUPPORTED;
}

void BleService::disable()
{
    state_ = applet::State::Stopped;
}

} // namespace embed

#endif
