#include "embed_mqtt/mqtt_service.hpp"
#include "embed/log_rate.hpp"

#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if defined(CONFIG_MQTT_PROTOCOL_5)
#include "mqtt5_client.h"
#endif
#include <cstring>
#include <new>

#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5) && \
    CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX > 0
#include "embed_mqtt/topic_alias_map.hpp"
#include "freertos/semphr.h"
#endif

namespace embed {

static const char* TAG = "mqtt";
static const char* TAG_SM = "mqtt.sm";

#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5) && \
    CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX > 0
// Full-style topics (iot/v1/{product}/{device}/up/...) pay for an alias;
// short ones (v1/me/t) do not: the alias property costs more than the name.
static constexpr size_t kAliasMinTopicLen = 8;
static constexpr size_t kAliasTopicCapacity = 96;

struct MqttService::TopicAliasTable {
    TopicAliasMap<CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX, kAliasTopicCapacity> map;
    SemaphoreHandle_t mutex = nullptr;
};
#endif

MqttService::MqttService(MqttCredentials& credentials)
    : credentials_(&credentials) {}

MqttService::~MqttService() {
    stop();
}

void MqttService::start() {
    ESP_LOGD(TAG, "start (wait wifi)");

    // Connect to WifiService signals
    auto& reg = ServiceRegistry::instance();
    auto* wifi = reg.getService<WifiService>();

    if (wifi) {
        wifiConnectedSlot_.connect(wifi->onConnected);
        wifiDisconnectedSlot_.connect(wifi->onDisconnected);
        ESP_LOGD(TAG, "wifi slots linked");
    } else {
        ESP_LOGW(TAG, "no wifi service");
    }
}

void MqttService::stop() {
    if (reconnectTimer_) {
        esp_timer_stop(reconnectTimer_);
        esp_timer_delete(reconnectTimer_);
        reconnectTimer_ = nullptr;
    }

    destroyMqttClient();

    wifiConnectedSlot_.disconnect();
    wifiDisconnectedSlot_.disconnect();
}

// ── WiFi signal handlers ────────────────────────────────────────────────

void MqttService::setBrokerEnabled(bool enabled)
{
    if (brokerEnabled_ == enabled) {
        return;
    }
    brokerEnabled_ = enabled;
    if (!enabled) {
        ESP_LOGD(TAG, "broker off");
        if (reconnectTimer_) {
            esp_timer_stop(reconnectTimer_);
        }
        handle(MqttStopEvent{});
        return;
    }
    ESP_LOGD(TAG, "broker on");
    handle(MqttStartEvent{});
}

void MqttService::onWifiConnected(const WifiConnected& /*msg*/, void* ctx) {
    auto* self = static_cast<MqttService*>(ctx);
    if (!self->brokerEnabled_) {
        ESP_LOGD(TAG, "wifi up, broker held");
        return;
    }
    ESP_LOGD(TAG, "wifi up -> connect");
    self->handle(MqttStartEvent{});
}

void MqttService::onWifiDisconnected(const WifiDisconnected& /*msg*/, void* ctx) {
    auto* self = static_cast<MqttService*>(ctx);
    ESP_LOGW(TAG, "wifi down -> stop");
    if (self->reconnectTimer_) {
        esp_timer_stop(self->reconnectTimer_);
    }
    self->handle(MqttStopEvent{});
}

// ── State transition handlers ───────────────────────────────────────────

void MqttService::onStateChanged(const TransitionTo<MqttConnectingState>&) {
    ESP_LOGD(TAG_SM, "connecting retry=%d", retryCount_);

    // Recreate the client on every connect/reconnect attempt. Calling
    // esp_mqtt_client_start() again after a failed session returns ESP_FAIL
    // ("Client has started") when auto-reconnect is disabled.
    if (mqttInitialized_) {
        destroyMqttClient();
    }

    esp_err_t ret = initMqttClient();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "init fail: %s", esp_err_to_name(ret));
        handle(MqttErrorEvent{.error = ret});
        return;
    }

    ret = esp_mqtt_client_start(client_);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "start fail: %s", esp_err_to_name(ret));
        handle(MqttErrorEvent{.error = ret});
    }
}

void MqttService::onStateChanged(const TransitionTo<MqttConnectedState>&) {
    retryCount_ = 0;
    ESP_LOGD(TAG_SM, "connected");

    MqttConnected msg;
    if (credentials_) {
        msg.brokerUri = credentials_->brokerUri();
    }
    onConnected.emit(msg);
}

void MqttService::onStateChanged(const TransitionTo<MqttDisconnectedState>&) {
    retryCount_++;
    ESP_LOGD(TAG_SM, "disconnected retry=%d/%d",
             retryCount_, CONFIG_EMBED_MQTT_MAX_RETRY);

    if (std::holds_alternative<MqttConnectedState*>(getPrevState())) {
        onDisconnected.emit(MqttDisconnected{});
    }

    if (retryCount_ <= CONFIG_EMBED_MQTT_MAX_RETRY) {
        ESP_LOGD(TAG, "reconnect in %dms", CONFIG_EMBED_MQTT_RECONNECT_INTERVAL_MS);

        if (!reconnectTimer_) {
            const esp_timer_create_args_t args = {
                .callback = reconnectTimerCallback,
                .arg = this,
                .dispatch_method = ESP_TIMER_TASK,
                .name = "mqtt_reconnect",
                .skip_unhandled_events = true
            };
            esp_timer_create(&args, &reconnectTimer_);
        }
        esp_timer_start_once(reconnectTimer_, CONFIG_EMBED_MQTT_RECONNECT_INTERVAL_MS * 1000);
    } else {
        ESP_LOGE(TAG, "max retry %d", CONFIG_EMBED_MQTT_MAX_RETRY);
        handle(MqttErrorEvent{.error = ESP_ERR_TIMEOUT});
    }
}

void MqttService::onStateChanged(const TransitionTo<MqttIdleState>&) {
    ESP_LOGD(TAG_SM, "idle");
    if (reconnectTimer_) {
        esp_timer_stop(reconnectTimer_);
    }
    destroyMqttClient();
}

void MqttService::onStateChanged(const TransitionTo<MqttErrorState>&) {
    ESP_LOGD(TAG_SM, "error");
    if (reconnectTimer_) {
        esp_timer_stop(reconnectTimer_);
    }
    if (std::holds_alternative<MqttConnectedState*>(getPrevState())) {
        onDisconnected.emit(MqttDisconnected{});
    }
    destroyMqttClient();
}

void MqttService::onStateChanged(const Nothing&) {
    ESP_LOGD(TAG_SM, "noop");
}

// ── Reconnect timer ─────────────────────────────────────────────────────

void MqttService::reconnectTimerCallback(void* arg) {
    auto* self = static_cast<MqttService*>(arg);
    if (!self->brokerEnabled_) {
        ESP_LOGD(TAG, "reconnect skip (broker off)");
        return;
    }
    ESP_LOGD(TAG, "reconnect timer");
    self->handle(MqttStartEvent{});
}

// ── MQTT client lifecycle ───────────────────────────────────────────────

esp_err_t MqttService::initMqttClient() {
    if (!credentials_) {
        ESP_LOGE(TAG, "no credentials");
        return ESP_ERR_INVALID_STATE;
    }

    esp_mqtt_client_config_t mqttCfg = {};

    mqttCfg.broker.address.uri = credentials_->brokerUri();
    mqttCfg.credentials.username = credentials_->username();
    mqttCfg.credentials.client_id = credentials_->clientId();
    mqttCfg.credentials.authentication.password = credentials_->password();
    // Reconnect policy is owned by MqttService state machine + esp_timer
    // (CONFIG_EMBED_MQTT_MAX_RETRY / CONFIG_EMBED_MQTT_RECONNECT_INTERVAL_MS).
    // Disable esp-mqtt auto-reconnect to avoid dual competing retry loops.
    mqttCfg.network.disable_auto_reconnect = true;
    mqttCfg.network.timeout_ms = 5000;
    mqttCfg.session.keepalive = CONFIG_EMBED_MQTT_KEEPALIVE;
#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5)
    mqttCfg.session.protocol_ver = MQTT_PROTOCOL_V_5;
#endif

    if (credentials_->willTopic() && credentials_->willMessage()) {
        mqttCfg.session.last_will.topic = credentials_->willTopic();
        mqttCfg.session.last_will.msg = credentials_->willMessage();
        size_t willLen = credentials_->willMessageLen();
        mqttCfg.session.last_will.msg_len =
            willLen > 0 ? static_cast<int>(willLen)
                        : static_cast<int>(std::strlen(credentials_->willMessage()));
        mqttCfg.session.last_will.qos = credentials_->willQos();
        mqttCfg.session.last_will.retain = credentials_->willRetain();
    }

    // TLS: use the built-in Mozilla CA bundle for wss:// and mqtts:// URIs.
    // A custom cert() can override this for self-signed / private CA setups.
    const char* uri = credentials_->brokerUri();
    bool isTls = uri && (strncmp(uri, "wss://", 6) == 0 || strncmp(uri, "mqtts://", 8) == 0);
    if (isTls) {
        if (credentials_->cert() != nullptr) {
            mqttCfg.broker.verification.certificate = credentials_->cert();
            size_t len = credentials_->certLen();
            mqttCfg.broker.verification.certificate_len =
                (len > 0) ? len : (std::strlen(credentials_->cert()) + 1);
        } else {
            mqttCfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
        }
    }

    client_ = esp_mqtt_client_init(&mqttCfg);
    if (!client_) {
        ESP_LOGE(TAG, "client init fail");
        return ESP_FAIL;
    }

#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5)
    // Advertise how many topic aliases the broker may use for downlinks.
    // esp-mqtt resolves inbound aliases before raising MQTT_EVENT_DATA.
    if (CONFIG_EMBED_MQTT_TOPIC_ALIAS_MAX > 0) {
        esp_mqtt5_connection_property_config_t props = {};
        props.topic_alias_maximum = CONFIG_EMBED_MQTT_TOPIC_ALIAS_MAX;
        esp_err_t aliasErr = esp_mqtt5_client_set_connect_property(client_, &props);
        if (aliasErr != ESP_OK) {
            ESP_LOGW(TAG, "alias max %d reject: %s",
                     CONFIG_EMBED_MQTT_TOPIC_ALIAS_MAX, esp_err_to_name(aliasErr));
        } else {
            ESP_LOGD(TAG, "mqtt5 alias max=%d",
                     CONFIG_EMBED_MQTT_TOPIC_ALIAS_MAX);
        }
    }
#endif

#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5) && \
    CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX > 0
    if (!aliasTable_) {
        aliasTable_ = new (std::nothrow) TopicAliasTable();
        if (aliasTable_) {
            aliasTable_->mutex = xSemaphoreCreateMutex();
        }
        if (!aliasTable_ || !aliasTable_->mutex) {
            ESP_LOGW(TAG, "alias OOM");
            delete aliasTable_;
            aliasTable_ = nullptr;
        }
    }
#endif

    esp_err_t ret = esp_mqtt_client_register_event(
        client_, MQTT_EVENT_ANY, &mqttEventHandler, this);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "handler fail: %s", esp_err_to_name(ret));
        esp_mqtt_client_destroy(client_);
        client_ = nullptr;
        return ret;
    }

    mqttInitialized_ = true;
    ESP_LOGD(TAG, "client %s", credentials_->brokerUri());
    return ESP_OK;
}

void MqttService::destroyMqttClient() {
#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5) && \
    CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX > 0
    // Aliases die with their connection; drop the table for the next attempt.
    if (aliasTable_) {
        vSemaphoreDelete(aliasTable_->mutex);
        delete aliasTable_;
        aliasTable_ = nullptr;
    }
#endif
    if (client_) {
        // esp_mqtt_client_start() creates the task before the task sets
        // client->run. A wifi-down stop in that window returns
        // "not started" and destroy would free status_bits while mqtt_task
        // still runs → spinlock assert in xEventGroupClearBits. Retry stop
        // until the task has either exited or never appeared.
        esp_err_t stopErr = ESP_FAIL;
        for (int i = 0; i < 100; ++i) {
            stopErr = esp_mqtt_client_stop(client_);
            if (stopErr == ESP_OK) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (stopErr != ESP_OK) {
            ESP_LOGW(TAG, "stop race unresolved, destroying anyway");
        }
        esp_mqtt_client_destroy(client_);
        client_ = nullptr;
    }
    mqttInitialized_ = false;
}

// ── MQTT event handler ─────────────────────────────────────────────────

void MqttService::mqttEventHandler(void* arg, esp_event_base_t /*base*/,
                                   int32_t event_id, void* event_data) {
    auto* self = static_cast<MqttService*>(arg);
    self->processMqttEvent(event_id, event_data);
}

void MqttService::processMqttEvent(int32_t event_id, void* event_data) {
    auto* event = static_cast<esp_mqtt_event_handle_t>(event_data);

    switch (event->event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGD(TAG, "up");
        handle(MqttBrokerConnectedEvent{});
        break;

    case MQTT_EVENT_DISCONNECTED: {
        static int64_t s_downLastUs = 0;
        static uint32_t s_downSuppressed = 0;
        if (logRateAllow(s_downLastUs, s_downSuppressed)) {
            if (s_downSuppressed > 0) {
                ESP_LOGW(TAG, "down (+%u)", static_cast<unsigned>(s_downSuppressed));
                s_downSuppressed = 0;
            } else {
                ESP_LOGW(TAG, "down");
            }
        }
        handle(MqttBrokerDisconnectedEvent{});
        break;
    }

    case MQTT_EVENT_DATA: {
        MqttMessageReceived msg;
        if (event->topic && event->topic_len > 0) {
            msg.topic.assign(event->topic, event->topic_len);
        }
        if (event->data && event->data_len > 0) {
            auto blob = bytes::copyOf(event->data, static_cast<size_t>(event->data_len));
            if (!blob) {
                ESP_LOGW(TAG, "rx drop %d B %s (oversize or OOM)",
                         event->data_len, msg.topic.c_str());
                break;
            }
            msg.payload = blob.release();
        }
        ESP_LOGD(TAG, "rx %s len=%d", msg.topic.c_str(), event->data_len);
        if (!onMessage.emit(msg)) {
            msg.payload.free();
        }
        break;
    }

    case MQTT_EVENT_SUBSCRIBED: {
        const bool failed = event->error_handle &&
            event->error_handle->error_type == MQTT_ERROR_TYPE_SUBSCRIBE_FAILED;
        ESP_LOGD(TAG, "suback id=%d %s", event->msg_id, failed ? "FAIL" : "ok");
        if (event->data && event->data_len > 0) {
            for (int i = 0; i < event->data_len; ++i) {
                ESP_LOGD(TAG, "suback[%d]=0x%02x", i,
                         static_cast<unsigned>(static_cast<uint8_t>(event->data[i])));
            }
        }
        break;
    }

    case MQTT_EVENT_UNSUBSCRIBED:
        ESP_LOGD(TAG, "unsuback id=%d", event->msg_id);
        break;

    case MQTT_EVENT_PUBLISHED:
        ESP_LOGD(TAG, "pub id=%d", event->msg_id);
        break;

    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "error");
        if (event->error_handle) {
            switch (event->error_handle->error_type) {
            case MQTT_ERROR_TYPE_TCP_TRANSPORT:
                ESP_LOGE(TAG, "tls=%d stack=%d errno=%d",
                         event->error_handle->esp_tls_last_esp_err,
                         event->error_handle->esp_tls_stack_err,
                         event->error_handle->esp_transport_sock_errno);
                break;
            case MQTT_ERROR_TYPE_CONNECTION_REFUSED:
                ESP_LOGE(TAG, "refused 0x%x",
                         event->error_handle->connect_return_code);
                break;
            default:
                ESP_LOGE(TAG, "err_type=%d", event->error_handle->error_type);
                break;
            }
        }
        // Ensure SM leaves Connecting even if DISCONNECTED is delayed/missing.
        if (std::holds_alternative<MqttConnectingState*>(getCurrentState())) {
            handle(MqttBrokerDisconnectedEvent{});
        }
        break;

    default:
        ESP_LOGD(TAG, "event %ld", event_id);
        break;
    }
}

// ── Public API ──────────────────────────────────────────────────────────

int MqttService::publish(const char* topic, const char* data, int len,
                         int qos, bool retain) {
    if (!client_) {
        ESP_LOGE(TAG, "no client");
        return -1;
    }
#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5) && \
    CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX > 0
    if (aliasTable_) {
        return publishWithAlias(topic, data, len, qos, retain);
    }
#endif
    int msgId = esp_mqtt_client_publish(client_, topic, data, len, qos, retain);
    if (msgId < 0) {
        ESP_LOGE(TAG, "pub fail %s", topic);
    }
    return msgId;
}

#if defined(CONFIG_MQTT_PROTOCOL_5) && defined(CONFIG_EMBED_MQTT_PROTOCOL_5) && \
    CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX > 0
int MqttService::publishWithAlias(const char* topic, const char* data, int len,
                                  int qos, bool retain) {
    TopicAliasTable& table = *aliasTable_;
    xSemaphoreTake(table.mutex, portMAX_DELAY);

    // set_publish_property() stores a pointer that the next publish on this
    // client consumes, so every publish has to run under the same lock. A
    // zeroed property is parked on failures so a stale alias can never attach
    // to an unrelated message.
    static esp_mqtt5_publish_property_config_t noProperties = {};

    TopicAliasMap<CONFIG_EMBED_MQTT_OUTBOUND_ALIAS_MAX, kAliasTopicCapacity>::
        Assignment slot{};
    if (isConnected() && topic != nullptr && std::strlen(topic) >= kAliasMinTopicLen) {
        slot = table.map.assign(topic);
    }

    int msgId = -1;
    if (slot.alias != 0) {
        esp_mqtt5_publish_property_config_t props = {};
        props.topic_alias = slot.alias;
        if (esp_mqtt5_client_set_publish_property(client_, &props) == ESP_OK) {
            // Registration PUBLISH carries the name; later ones send it empty.
            msgId = esp_mqtt_client_publish(client_, slot.registerAlias ? topic : "",
                                            data, len, qos, retain);
            if (msgId >= 0 && slot.registerAlias) {
                table.map.commit(slot.alias);
            }
        } else {
            if (slot.registerAlias) {
                table.map.reject(slot.alias);
            }
            ESP_LOGW(TAG, "alias %u refused -> full topic",
                     static_cast<unsigned>(slot.alias));
        }
    }
    if (msgId < 0) {
        if (slot.alias != 0) {
            esp_mqtt5_client_set_publish_property(client_, &noProperties);
        }
        msgId = esp_mqtt_client_publish(client_, topic, data, len, qos, retain);
    }

    xSemaphoreGive(table.mutex);
    if (msgId < 0) {
        ESP_LOGE(TAG, "pub fail %s", topic);
    }
    return msgId;
}
#endif

int MqttService::subscribe(const char* topic, int qos) {
    if (!client_) {
        ESP_LOGE(TAG, "no client");
        return -1;
    }
    int msgId = esp_mqtt_client_subscribe(client_, topic, qos);
    if (msgId < 0) {
        ESP_LOGE(TAG, "sub fail %s", topic);
    }
    return msgId;
}

int MqttService::unsubscribe(const char* topic) {
    if (!client_) {
        ESP_LOGE(TAG, "no client");
        return -1;
    }
    int msgId = esp_mqtt_client_unsubscribe(client_, topic);
    if (msgId < 0) {
        ESP_LOGE(TAG, "unsub fail %s", topic);
    }
    return msgId;
}

bool MqttService::isConnected() const {
    return std::holds_alternative<MqttConnectedState*>(getCurrentState());
}

} // namespace embed
