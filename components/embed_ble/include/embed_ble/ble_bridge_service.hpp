#pragma once

#include "embed_ble/ble_service.hpp"

#include "net/net_link.h"

#include <memory>

namespace net {
class NetLinkTask;
}

namespace embed {

/// BLE peripheral backed by a netbridge peer radio (BW16 or ESP32-C3).
///
/// Parallel to WifiBridgeService: derives from BleService so applets and
/// consumers keep using getService<BleService>(). Host-driven GATT over
/// netlink; no Bluetooth stack on this MCU.
class BleBridgeService : public BleService {
public:
    const char* serviceName() const override { return "BleBridgeService"; }

    void start() override;
    void stop() override;

    esp_err_t enable() override;
    void disable() override;

private:
    struct Runtime {
        uint16_t hSsid = 0;
        uint16_t hPass = 0;
        uint16_t hApply = 0;
        uint16_t hRx = 0;
        uint16_t hTx = 0;
        char ssid[33]{};
        char pass[65]{};
        char line[320]{};
        size_t lineLen = 0;
    };

    static void onBleEvt(const net::NetLink::BleEvt& ev, void* ctx);
    void handleEvt(const net::NetLink::BleEvt& ev);
    esp_err_t buildSampleGatt(net::NetLinkTask& link);
    esp_err_t applyWifiCreds();

    net::NetLinkTask* link_ = nullptr;
    std::unique_ptr<Runtime> rt_;
};

} // namespace embed
