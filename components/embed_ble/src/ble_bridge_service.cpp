#include "embed_ble/ble_bridge_service.hpp"

#include "embed_applet/console.hpp"
#include "embed_core/device_settings.hpp"
#include "embed_core/wifi_bridge_service.hpp"
#include "embed/registry.hpp"

#include "esp_log.h"
#include "net/net_link_task.h"
#include "netlink/net_link_proto.h"

#include <cstdio>
#include <cstring>

namespace embed {

namespace {

constexpr const char* TAG = "ble.bridge";

constexpr uint16_t kUuidProvSvc = 0xFFE0;
constexpr uint16_t kUuidSsid    = 0xFFE1;
constexpr uint16_t kUuidPass    = 0xFFE2;
constexpr uint16_t kUuidApply   = 0xFFE3;
constexpr uint16_t kUuidConsSvc = 0xFFF0;
constexpr uint16_t kUuidRx      = 0xFFF1;
constexpr uint16_t kUuidTx      = 0xFFF2;

void put_uuid16(uint8_t out[2], uint16_t uuid)
{
    out[0] = static_cast<uint8_t>(uuid & 0xFF);
    out[1] = static_cast<uint8_t>((uuid >> 8) & 0xFF);
}

} // namespace

void BleBridgeService::start()
{
    auto* bridge = ServiceRegistry::instance().getService<WifiBridgeService>();
    link_ = bridge ? bridge->netLink() : nullptr;
    if (!link_) {
        ESP_LOGW(TAG, "no netbridge link; BLE idle");
        return;
    }
    if (!rt_) rt_ = std::make_unique<Runtime>();
    link_->set_ble_cb(&BleBridgeService::onBleEvt, this);
}

void BleBridgeService::stop()
{
    disable();
    if (link_) {
        link_->set_ble_cb(nullptr, nullptr);
    }
    link_ = nullptr;
    rt_.reset();
}

void BleBridgeService::onBleEvt(const net::NetLink::BleEvt& ev, void* ctx)
{
    static_cast<BleBridgeService*>(ctx)->handleEvt(ev);
}

void BleBridgeService::handleEvt(const net::NetLink::BleEvt& ev)
{
    using Kind = net::NetLink::BleEvtKind;
    Runtime* rt = rt_.get();
    switch (ev.kind) {
    case Kind::Connected: {
        BleConnected msg{};
        std::memcpy(msg.addr, ev.addr, 6);
        msg.addr_type = ev.addr_type;
        ESP_LOGI(TAG, "connected");
        onConnected.emit(msg);
        break;
    }
    case Kind::Disconnected: {
        BleDisconnected msg{};
        msg.reason = ev.reason;
        ESP_LOGI(TAG, "disconnected reason=%u", static_cast<unsigned>(ev.reason));
        onDisconnected.emit(msg);
        if (rt) rt->lineLen = 0;
        break;
    }
    case Kind::Write: {
        BleWriteMsg msg{};
        msg.handle = ev.handle;
        msg.len = ev.data_len;
        onWrite.emit(msg);
        if (!rt) break;

        if (ev.handle == rt->hSsid && ev.data && ev.data_len > 0) {
            const size_t n = ev.data_len < sizeof rt->ssid - 1 ? ev.data_len : sizeof rt->ssid - 1;
            std::memcpy(rt->ssid.data(), ev.data, n);
            rt->ssid[n] = '\0';
        } else if (ev.handle == rt->hPass && ev.data) {
            const size_t n = ev.data_len < sizeof rt->pass - 1 ? ev.data_len : sizeof rt->pass - 1;
            std::memcpy(rt->pass.data(), ev.data, n);
            rt->pass[n] = '\0';
        } else if (ev.handle == rt->hApply && ev.data_len > 0 && ev.data[0] != 0) {
            (void)applyWifiCreds();
        } else if (ev.handle == rt->hRx && ev.data && ev.data_len > 0) {
            for (uint16_t i = 0; i < ev.data_len; ++i) {
                const char c = static_cast<char>(ev.data[i]);
                if (c == '\r') continue;
                if (c == '\n') {
                    rt->line[rt->lineLen] = '\0';
                    char out[applet::Console::kReplyCap]{};
                    (void)applet::Console::instance().execLine(rt->line.data(), out, sizeof out);
                    if (link_ && rt->hTx != 0 && out[0] != '\0') {
                        (void)link_->ble_notify(rt->hTx, reinterpret_cast<const uint8_t*>(out),
                                                static_cast<uint16_t>(std::strlen(out)));
                    }
                    rt->lineLen = 0;
                } else if (rt->lineLen + 1 < sizeof rt->line) {
                    rt->line[rt->lineLen++] = c;
                } else {
                    rt->lineLen = 0;
                }
            }
        }
        break;
    }
    case Kind::Cccd:
        ESP_LOGD(TAG, "cccd handle=%u bits=0x%04x", static_cast<unsigned>(ev.handle),
                 static_cast<unsigned>(ev.cccd));
        break;
    }
}

esp_err_t BleBridgeService::applyWifiCreds()
{
    Runtime* rt = rt_.get();
    if (!rt || rt->ssid[0] == '\0') {
        ESP_LOGW(TAG, "apply: empty ssid");
        return ESP_ERR_INVALID_ARG;
    }
    WifiSettings ws{};
    std::strncpy(ws.ssid.data(), rt->ssid.data(), ws.ssid.size() - 1);
    std::strncpy(ws.password.data(), rt->pass.data(), ws.password.size() - 1);
    const esp_err_t err = saveWifiSettings(ws);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save wifi: %s", esp_err_to_name(err));
        return err;
    }
    auto* bridge = ServiceRegistry::instance().getService<WifiBridgeService>();
    auto* nl = bridge ? bridge->netLink() : nullptr;
    if (nl) {
        const netlink::Status st = nl->wifi_config(ws.ssid.data(), ws.password.data(), true);
        ESP_LOGI(TAG, "bridge wifi_config status=%d ssid=%s", static_cast<int>(st), ws.ssid.data());
        return st == netlink::Status::Ok ? ESP_OK : ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t BleBridgeService::buildSampleGatt(net::NetLinkTask& link)
{
    if (!rt_) rt_ = std::make_unique<Runtime>();
    Runtime& rt = *rt_;
    uint8_t u16[2];

    auto check = [](const char* step, netlink::Status st) -> bool {
        if (st == netlink::Status::Ok) return true;
        ESP_LOGW(TAG, "%s status=%d", step, static_cast<int>(st));
        return false;
    };

    put_uuid16(u16, kUuidProvSvc);
    if (!check("add_svc FFE0", link.ble_gatt_add_service(u16, 2))) return ESP_FAIL;

    put_uuid16(u16, kUuidSsid);
    if (!check("add_char FFE1",
               link.ble_gatt_add_char(u16, 2, netlink::kBlePropRead | netlink::kBlePropWrite, 32,
                                      rt.hSsid))) {
        return ESP_FAIL;
    }
    put_uuid16(u16, kUuidPass);
    if (!check("add_char FFE2",
               link.ble_gatt_add_char(u16, 2, netlink::kBlePropWrite, 64, rt.hPass))) {
        return ESP_FAIL;
    }
    put_uuid16(u16, kUuidApply);
    if (!check("add_char FFE3",
               link.ble_gatt_add_char(u16, 2, netlink::kBlePropWrite, 1, rt.hApply))) {
        return ESP_FAIL;
    }

    put_uuid16(u16, kUuidConsSvc);
    if (!check("add_svc FFF0", link.ble_gatt_add_service(u16, 2))) return ESP_FAIL;

    put_uuid16(u16, kUuidRx);
    if (!check("add_char FFF1",
               link.ble_gatt_add_char(u16, 2, netlink::kBlePropWrite | netlink::kBlePropWriteNr,
                                      244, rt.hRx))) {
        return ESP_FAIL;
    }
    put_uuid16(u16, kUuidTx);
    if (!check("add_char FFF2",
               link.ble_gatt_add_char(u16, 2, netlink::kBlePropNotify, 244, rt.hTx))) {
        return ESP_FAIL;
    }

    if (rt.ssid[0] == '\0') {
        WifiSettings ws{};
        if (loadWifiSettings(ws) && ws.ssid[0] != '\0') {
            std::strncpy(rt.ssid.data(), ws.ssid.data(), rt.ssid.size() - 1);
            (void)link.ble_gatt_set_value(rt.hSsid, reinterpret_cast<const uint8_t*>(rt.ssid.data()),
                                          static_cast<uint16_t>(std::strlen(rt.ssid.data())));
        }
    }
    return ESP_OK;
}

esp_err_t BleBridgeService::enable()
{
    if (state_ == applet::State::Running) return ESP_OK;
    if (!link_) {
        start();
    }
    if (!link_) return ESP_ERR_INVALID_STATE;
    if (!link_->ready()) {
        ESP_LOGW(TAG, "netlink not ready");
        return ESP_ERR_INVALID_STATE;
    }
    if (!link_->peer_has_ble()) {
        ESP_LOGW(TAG, "peer has no BLE feature");
        return ESP_ERR_NOT_SUPPORTED;
    }

    netlink::Status st = link_->ble_enable();
    if (st != netlink::Status::Ok) {
        ESP_LOGW(TAG, "ble_enable status=%d", static_cast<int>(st));
        return ESP_FAIL;
    }
    st = link_->ble_gatt_clear();
    if (st != netlink::Status::Ok && st != netlink::Status::BadState) {
        ESP_LOGW(TAG, "ble_gatt_clear status=%d", static_cast<int>(st));
        return ESP_FAIL;
    }
    if (buildSampleGatt(*link_) != ESP_OK) {
        (void)link_->ble_disable();
        return ESP_FAIL;
    }

    uint8_t mac[6]{};
    char name[16] = "embed-ble";
    auto* bridge = ServiceRegistry::instance().getService<WifiBridgeService>();
    if (bridge) {
        const auto up = bridge->netLink() ? bridge->netLink()->wifi_up() : net::NetLink::WifiUp{};
        std::memcpy(mac, up.sta_mac, 6);
        if (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) {
            std::snprintf(name, sizeof name, "embed-%02X%02X", mac[4], mac[5]);
        }
    }
    st = link_->ble_adv_start(name, 0);
    if (st != netlink::Status::Ok) {
        ESP_LOGW(TAG, "ble_adv_start status=%d", static_cast<int>(st));
        (void)link_->ble_disable();
        return ESP_FAIL;
    }

    state_ = applet::State::Running;
    ESP_LOGI(TAG, "advertising as %s", name);
    return ESP_OK;
}

void BleBridgeService::disable()
{
    if (state_ == applet::State::Stopped) return;
    if (link_) {
        (void)link_->ble_adv_stop();
        (void)link_->ble_disconnect();
        (void)link_->ble_disable();
    }
    state_ = applet::State::Stopped;
    ESP_LOGI(TAG, "stopped");
}

} // namespace embed
