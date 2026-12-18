#pragma once

#include "embed/embed.hpp"

#include <atomic>
#include <cstdint>

namespace embed {

enum class ButtonAction : uint8_t {
    Press = 1,
    Release = 2,
    Repeat = 3,
};

/// Debounced GPIO button event. `id` is the value passed to `ButtonService::add`.
struct ButtonEvent {
    uint8_t id = 0;
    int16_t gpio = -1;
    ButtonAction action = ButtonAction::Press;
};
static_assert(embed::Message<ButtonEvent>);

/// Polls GPIO buttons and emits `ButtonEvent` after debounce.
///
/// Usage:
///   auto* buttons = registry.createService<ButtonService>();
///   buttons->add(1, 40);          // active-low, pull-up
///   buttons->onEvent ...
///
/// `add()` and `setTiming()` are setup calls. Use them before `startAll()`.
/// After the poll task starts, only that task touches button state.
class ButtonService : public Service {
public:
    static constexpr uint8_t kMaxButtons = 8;

    ButtonService() = default;

    const char* serviceName() const override { return "ButtonService"; }

    void start() override;
    void stop() override;

    /// Active-low buttons enable the internal pull-up. Active-high enable pull-down.
    bool add(uint8_t id, int gpio, bool activeLow = true);

    void setTiming(uint32_t debounceMs, uint32_t repeatMs, uint32_t pollMs);

    Signal<ButtonEvent> onEvent;

private:
    struct Button {
        uint8_t id = 0;
        int16_t gpio = -1;
        bool activeLow = true;
        bool rawDown = false;
        bool stableDown = false;
        TickType_t changedAt = 0;
        TickType_t nextRepeat = 0;
    };

    static void pollTaskEntry(void* arg);
    void pollLoop();
    bool readDown(const Button& button) const;

    Button buttons_[kMaxButtons]{};
    uint8_t count_ = 0;
    uint32_t debounceMs_ = 40;
    uint32_t repeatMs_ = 280;
    uint32_t pollMs_ = 20;
    embed::Task pollTask_;
    std::atomic<bool> running_{false};
};

} // namespace embed
