#include "embed_core/button_service.hpp"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace embed {

static constexpr char TAG[] = "button";

static_assert(sizeof(ButtonService) <= EMBED_SERVICE_SIZE,
              "ButtonService exceeds EMBED_SERVICE_SIZE");

void ButtonService::start() {
    if (count_ == 0) {
        ESP_LOGW(TAG, "no buttons added");
        return;
    }

    running_.store(true);
    pollTask_ = embed::Task::create(
        pollTaskEntry, "btn_poll", 3072, this, 5, embed::MemPlace::Internal);
    if (!pollTask_) {
        running_.store(false);
        ESP_LOGE(TAG, "poll task create failed");
        return;
    }
    ESP_LOGI(TAG, "polling %u button(s), debounce=%u ms repeat=%u ms",
             static_cast<unsigned>(count_),
             static_cast<unsigned>(debounceMs_),
             static_cast<unsigned>(repeatMs_));
}

void ButtonService::stop() {
    running_.store(false);
    if (pollTask_) {
        vTaskDelay(pdMS_TO_TICKS(pollMs_ + 20));
        pollTask_.reset();
    }
}

bool ButtonService::add(uint8_t id, int gpio, bool activeLow) {
    if (pollTask_ || gpio < 0 || count_ >= kMaxButtons) {
        return false;
    }
    for (uint8_t i = 0; i < count_; ++i) {
        if (buttons_[i].id == id || buttons_[i].gpio == gpio) {
            return false;
        }
    }

    gpio_config_t cfg{};
    cfg.pin_bit_mask = 1ULL << gpio;
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = activeLow ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = activeLow ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    if (gpio_config(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "gpio %d config failed", gpio);
        return false;
    }

    Button& button = buttons_[count_++];
    button.id = id;
    button.gpio = static_cast<int16_t>(gpio);
    button.activeLow = activeLow;
    button.rawDown = readDown(button);
    button.stableDown = false;
    button.changedAt = xTaskGetTickCount();
    ESP_LOGI(TAG, "add id=%u gpio=%d active_%s",
             static_cast<unsigned>(id), gpio, activeLow ? "low" : "high");
    return true;
}

void ButtonService::setTiming(uint32_t debounceMs, uint32_t repeatMs, uint32_t pollMs) {
    if (pollTask_) {
        return;
    }
    debounceMs_ = debounceMs;
    repeatMs_ = repeatMs;
    pollMs_ = pollMs == 0 ? 1 : pollMs;
}

void ButtonService::pollTaskEntry(void* arg) {
    static_cast<ButtonService*>(arg)->pollLoop();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

bool ButtonService::readDown(const Button& button) const {
    const int level = gpio_get_level(static_cast<gpio_num_t>(button.gpio));
    return button.activeLow ? level == 0 : level != 0;
}

void ButtonService::pollLoop() {
    while (running_.load()) {
        const TickType_t now = xTaskGetTickCount();
        const TickType_t debounce = pdMS_TO_TICKS(debounceMs_);
        const TickType_t repeat = pdMS_TO_TICKS(repeatMs_);
        ButtonEvent pending[kMaxButtons]{};
        uint8_t pendingCount = 0;

        for (uint8_t i = 0; i < count_; ++i) {
            Button& button = buttons_[i];
            const bool down = readDown(button);
            if (down != button.rawDown) {
                button.rawDown = down;
                button.changedAt = now;
            }

            ButtonAction action = ButtonAction::Press;
            bool fire = false;
            if (button.rawDown != button.stableDown &&
                (now - button.changedAt) >= debounce) {
                button.stableDown = button.rawDown;
                action = button.stableDown ? ButtonAction::Press : ButtonAction::Release;
                if (button.stableDown) {
                    button.nextRepeat = now + repeat;
                }
                fire = true;
            } else if (button.stableDown && repeatMs_ > 0 && now >= button.nextRepeat) {
                button.nextRepeat = now + repeat;
                action = ButtonAction::Repeat;
                fire = true;
            }
            if (fire && pendingCount < kMaxButtons) {
                pending[pendingCount].id = button.id;
                pending[pendingCount].gpio = button.gpio;
                pending[pendingCount].action = action;
                ++pendingCount;
            }
        }

        for (uint8_t i = 0; i < pendingCount; ++i) {
            onEvent.emit(pending[i]);
        }

        vTaskDelay(pdMS_TO_TICKS(pollMs_));
    }
}

} // namespace embed
