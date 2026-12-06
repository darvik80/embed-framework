#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

#include <memory>

namespace embed::applet {

/// Operator console over Cogitor RPC (`cmd` + applet install-* transfer lines).
/// Same command set as uart (minus reboot / streaming on `cmd`).
class RpcApplet final : public Applet {
public:
    const char* name() const override { return "rpc"; }
    Kind kind() const override { return Kind::Builtin; }
    State state() const override { return state_; }
    size_t ramBytes() const override { return state_ == State::Running ? 2048 : 0; }
    const char* version() const override { return "1.0.0"; }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override
    {
        return "{\"kind\":\"builtin\",\"title\":\"RPC console\",\"abi\":1,\"exports\":[\"cmd\"]}";
    }

    /// Run one filtered console command; used by Cogitor RPC `cmd`.
    static int exec(const char* line, char* out, uint32_t cap);
    /// Run one transfer line (!PUT/!D/!END/!ABORT).
    static int transfer(const char* line, char* out, uint32_t cap);

private:
    State state_ = State::Stopped;
};

class RpcFactory final : public Factory {
public:
    const char* name() const override { return "rpc"; }
    std::unique_ptr<Applet> create() override { return std::make_unique<RpcApplet>(); }
};

} // namespace embed::applet
