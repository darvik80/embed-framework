#include "embed_core/wifi_bridge_service.hpp"
#include "embed_core/device_settings.hpp"
#include "embed_core/nvs_store.hpp"
#include "embed/heap.hpp"

#include "netbridge.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "sdkconfig.h"

#include <cstdio>
#include <cstring>

namespace embed {

namespace {

constexpr const char* TAG = "wifi.bridge";

bool resolveWifiSettings(WifiSettings& ws)
{
    ws = {};
    if (!loadWifiSettings(ws) || ws.ssid[0] == '\0') {
        std::strncpy(ws.ssid.data(), CONFIG_EMBED_WIFI_SSID, ws.ssid.size() - 1);
        std::strncpy(ws.password.data(), CONFIG_EMBED_WIFI_PASSWORD, ws.password.size() - 1);
        if (ws.ssid[0] == '\0') {
            ESP_LOGE(TAG, "no ssid");
            return false;
        }
        const esp_err_t saveErr = saveWifiSettings(ws);
        if (saveErr != ESP_OK) {
            ESP_LOGW(TAG, "seed persist: %s", esp_err_to_name(saveErr));
        } else {
            ESP_LOGD(TAG, "seed ssid=%s", ws.ssid.data());
        }
    } else {
        ESP_LOGD(TAG, "nvs ssid=%s", ws.ssid.data());
    }
    return true;
}

} // namespace

struct WifiBridgeService::Impl {
    WifiBridgeService* owner = nullptr;
    std::unique_ptr<net::NetLinkTask> link;
    TaskHandle_t worker = nullptr;
    bool workerExtStack = false;
    esp_event_handler_instance_t ipHandler = nullptr;
    volatile bool running = false;
    bool gotIp = false;
    char ssid[33]{};
    char pass[65]{};

    static void ipEventHandler(void* arg, esp_event_base_t event_base,
                               int32_t event_id, void* event_data);
    static void workerEntry(void* arg);

    void onIpEvent(int32_t event_id, void* event_data);
    void workerLoop();
    bool netifHasIp() const;
};

WifiBridgeService::WifiBridgeService()
    : impl_(std::make_unique<Impl>())
{
    impl_->owner = this;
}

WifiBridgeService::~WifiBridgeService()
{
    stop();
}

void WifiBridgeService::start()
{
    ESP_LOGD(TAG, "start");
    if (!impl_) {
        return;
    }

    esp_err_t ret = NvsStore::initFlash();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "nvs init: %s", esp_err_to_name(ret));
        return;
    }

    ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "netif init: %s", esp_err_to_name(ret));
        return;
    }

    ret = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                              &Impl::ipEventHandler, impl_.get(),
                                              &impl_->ipHandler);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ip handler: %s", esp_err_to_name(ret));
        impl_->ipHandler = nullptr;
        return;
    }

    if (softApEnabled()) {
        ESP_LOGW(TAG, "softap is not available through the bridge; "
                      "use STA HTTP or UART provisioning");
    }

    impl_->ssid[0] = '\0';
    impl_->pass[0] = '\0';
    WifiSettings ws{};
    if (resolveWifiSettings(ws)) {
        std::strncpy(impl_->ssid, ws.ssid.data(), sizeof(impl_->ssid) - 1);
        std::strncpy(impl_->pass, ws.password.data(), sizeof(impl_->pass) - 1);
    } else {
        ESP_LOGW(TAG, "no host ssid; asking the bridge to reuse stored credentials");
    }

    impl_->link = std::make_unique<net::NetLinkTask>();
    if (!impl_->link->start()) {
        ESP_LOGE(TAG, "netbridge %s start failed", net::NetLink::transport_name());
        impl_->link.reset();
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, impl_->ipHandler);
        impl_->ipHandler = nullptr;
        return;
    }
    ESP_LOGI(TAG, "netbridge %s link started", net::NetLink::transport_name());

    impl_->running = true;
    if (embed::heap::createPreferPsram(
            &Impl::workerEntry, "wifi_bridge", 4096, impl_.get(), 5,
            &impl_->worker, &impl_->workerExtStack) != pdPASS) {
        ESP_LOGE(TAG, "bridge worker create failed");
        impl_->workerExtStack = false;
        impl_->running = false;
        impl_->link->stop();
        impl_->link.reset();
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, impl_->ipHandler);
        impl_->ipHandler = nullptr;
        return;
    }
}

void WifiBridgeService::stop()
{
    if (!impl_) {
        return;
    }

    if (impl_->ipHandler) {
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, impl_->ipHandler);
        impl_->ipHandler = nullptr;
    }

    impl_->running = false;
    if (impl_->worker) {
        for (int i = 0; i < 100 && impl_->worker != nullptr; ++i) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (impl_->worker != nullptr) {
            ESP_LOGW(TAG, "bridge worker still busy; leaving the link allocated");
            return;
        }
    }
    if (impl_->link) {
        impl_->link->stop();
        impl_->link.reset();
    }
    impl_->gotIp = false;
}

int8_t WifiBridgeService::rssi() const
{
    if (!impl_ || !impl_->link) {
        return 0;
    }
    return impl_->link->wifi_up().rssi;
}

bool WifiBridgeService::connected() const
{
    return impl_ && impl_->netifHasIp();
}

net::NetLinkTask* WifiBridgeService::netLink() const
{
    return impl_ ? impl_->link.get() : nullptr;
}

void WifiBridgeService::Impl::ipEventHandler(void* arg, esp_event_base_t /*event_base*/,
                                             int32_t event_id, void* event_data)
{
    static_cast<Impl*>(arg)->onIpEvent(event_id, event_data);
}

void WifiBridgeService::Impl::onIpEvent(int32_t event_id, void* event_data)
{
    if (!owner) {
        return;
    }
    switch (event_id) {
    case IP_EVENT_STA_GOT_IP: {
        if (gotIp) {
            break;
        }
        auto* event = static_cast<ip_event_got_ip_t*>(event_data);
        gotIp = true;
        WifiConnected msg{};
        std::snprintf(msg.ip.data(), msg.ip.capacity() + 1,
                      IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "connected ip=" IPSTR, IP2STR(&event->ip_info.ip));
        owner->onConnected.emit(msg);
        break;
    }
    case IP_EVENT_STA_LOST_IP:
        if (!gotIp) {
            break;
        }
        gotIp = false;
        ESP_LOGW(TAG, "disconnected (ip lost)");
        owner->onDisconnected.emit(WifiDisconnected{});
        break;
    default:
        break;
    }
}

void WifiBridgeService::Impl::workerEntry(void* arg)
{
    static_cast<Impl*>(arg)->workerLoop();
}

void WifiBridgeService::Impl::workerLoop()
{
    bool configured = false;

    while (running) {
        if (!link || !link->ready()) {
            configured = false;
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (!configured) {
            netlink::Status st = netlink::Status::Invalid;
            if (ssid[0] != '\0') {
                ESP_LOGD(TAG, "bridge provisioning ssid=%s", ssid);
                st = link->wifi_config(ssid, pass, true);
            } else {
                ESP_LOGD(TAG, "bridge reconnecting stored credentials");
                st = link->wifi_connect();
            }
            if (st == netlink::Status::Ok) {
                configured = true;
                ESP_LOGD(TAG, "bridge wifi command accepted");
            } else {
                ESP_LOGW(TAG, "bridge wifi status=%d", static_cast<int>(st));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    const bool ext = workerExtStack;
    worker = nullptr;
    workerExtStack = false;
    embed::heap::deleteSelf(ext);
}

bool WifiBridgeService::Impl::netifHasIp() const
{
    if (!link) {
        return false;
    }
    esp_netif_t* netif = link->netif();
    if (!netif) {
        return false;
    }
    esp_netif_ip_info_t ip{};
    return esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0;
}

} // namespace embed
