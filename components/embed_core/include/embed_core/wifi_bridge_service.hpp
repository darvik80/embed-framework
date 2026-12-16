#pragma once

#include "embed_core/wifi_service.hpp"

#include <memory>

namespace net {
class NetLinkTask;
}

namespace embed {

/// Wi-Fi service backed by an external netbridge peer (BW16 / ESP32-C3) over SPI.
///
/// Parallel to WifiService: it derives from it so existing consumers
/// (MqttService, ConfigPortalService, MonitorService) find it through
/// getService<WifiService>() without changes. The board's internal Wi-Fi
/// stays untouched and unused while this service is registered.
///
/// Credentials come from the same NVS/Kconfig source as WifiService and are
/// provisioned to the bridge once the netlink handshake completes. Bridge
/// association progress arrives as DHCP lease events on the netif created by
/// netbridge_esp32 and is re-emitted as WifiConnected/WifiDisconnected.
class WifiBridgeService : public WifiService {
public:
    const char* serviceName() const override { return "WifiBridgeService"; }

    WifiBridgeService();
    ~WifiBridgeService() override;

    void start() override;
    void stop() override;

    /// Last Wi-Fi RSSI reported by the bridge in dBm (0 until the first Evt Up).
    int8_t rssi() const;

    /// true while the bridge netif holds a DHCP lease.
    bool connected() const;

    /// Underlying netlink task (BLE CtrlOp / Evt live here). nullptr before start.
    net::NetLinkTask* netLink() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace embed
