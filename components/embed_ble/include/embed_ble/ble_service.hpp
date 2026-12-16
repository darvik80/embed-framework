#pragma once

#include "embed/embed.hpp"
#include "embed_applet/capability.hpp"
#include "embed_applet/runtime.hpp"

#include "esp_err.h"
#include "sdkconfig.h"

#include <cstdint>
#include <memory>

namespace embed {

struct BleConnected {
    uint8_t addr[6]{};
    uint8_t addr_type = 0;
};
static_assert(Message<BleConnected>);

struct BleDisconnected {
    uint8_t reason = 0;
};
static_assert(Message<BleDisconnected>);

struct BleWriteMsg {
    uint16_t handle = 0;
    uint16_t len = 0;
    // Payload stays on the radio path; this event is a signal only.
};
static_assert(Message<BleWriteMsg>);

/// BLE peripheral façade. Consumers use getService<BleService>().
///
/// Backend is chosen at build time (Kconfig EMBED_BLE_BACKEND_*):
/// - INTERNAL — ESP NimBLE on the board radio (sample GATT FFE0/FFF0)
/// - NETBRIDGE_SPI — BleBridgeService drives GATT on the BW16 radio
class BleService : public Service, public applet::Capability {
public:
    const char* serviceName() const override { return "BleService"; }

    BleService();
    ~BleService() override;

    void start() override;
    void stop() override;

    applet::State state() const override { return state_; }
    size_t ramBytes() const override { return 4096; }
    esp_err_t enable() override;
    void disable() override;

    Signal<BleConnected> onConnected;
    Signal<BleDisconnected> onDisconnected;
    Signal<BleWriteMsg> onWrite;

protected:
    applet::State state_ = applet::State::Stopped;

#if defined(CONFIG_EMBED_BLE_BACKEND_INTERNAL) && CONFIG_EMBED_BLE_BACKEND_INTERNAL
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
#endif
};

void registerBleApplets(applet::Runtime& rt);

} // namespace embed
