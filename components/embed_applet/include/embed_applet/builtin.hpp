#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

namespace embed::applet {

/// Lightweight builtin that tracks start/stop state (wraps always-on services).
class SimpleBuiltin final : public Applet {
public:
    SimpleBuiltin(const char* name, Role role = Role::Normal, const char* version = "builtin")
        : name_(name), role_(role), version_(version)
    {}

    const char* name() const override { return name_; }
    Kind kind() const override { return Kind::Builtin; }
    Role role() const override { return role_; }
    State state() const override { return state_; }
    size_t ramBytes() const override { return state_ == State::Running ? ramHint_ : 0; }
    const char* version() const override { return version_; }

    void setRamHint(size_t bytes) { ramHint_ = bytes; }

    esp_err_t start() override
    {
        state_ = State::Running;
        return ESP_OK;
    }

    esp_err_t stop() override
    {
        if (role_ == Role::Transport && state_ == State::Running) {
            // Caller (Runtime) already gates active transport.
        }
        state_ = State::Stopped;
        return ESP_OK;
    }

    std::string manifestJson() const override
    {
        return std::string("{\"kind\":\"builtin\",\"title\":\"") + name_ + "\",\"abi\":1}";
    }

private:
    const char* name_;
    Role role_;
    const char* version_;
    State state_ = State::Stopped;
    size_t ramHint_ = 0;
};

class SimpleFactory final : public Factory {
public:
    SimpleFactory(const char* name, Role role = Role::Normal, size_t ramHint = 0)
        : name_(name), role_(role), ramHint_(ramHint)
    {}

    const char* name() const override { return name_; }
    Role role() const override { return role_; }

    std::unique_ptr<Applet> create() override
    {
        auto a = std::make_unique<SimpleBuiltin>(name_, role_);
        a->setRamHint(ramHint_);
        return a;
    }

private:
    const char* name_;
    Role role_;
    size_t ramHint_;
};

/// Register default builtins: metrics, led, ota, mqtt, coap.
void registerDefaultBuiltins(Runtime& rt, bool ledEnabled);

} // namespace embed::applet
