#pragma once

#include "embed/bytes.hpp"
#include "embed/message.hpp"
#include "embed/string.hpp"

#include <cstdint>
#include <string>
#include <string_view>

struct cJSON;

namespace cogitor::iot {

/// RPC request metadata + heap params JSON (payload_ref).
/// Caller must `params.free()` after dispatch (parse allocates the blob).
struct RpcRequest {
    embed::string<63> requestId;
    embed::string<63> method;
    embed::payload_ref params;
};
static_assert(embed::Message<RpcRequest>);

/// One parse of an RPC `params` JSON object. Missing/invalid JSON → empty object.
class RpcParams {
public:
    explicit RpcParams(std::string_view json);
    ~RpcParams();

    RpcParams(RpcParams&& other) noexcept;
    RpcParams& operator=(RpcParams&& other) noexcept;
    RpcParams(const RpcParams&) = delete;
    RpcParams& operator=(const RpcParams&) = delete;

    [[nodiscard]] bool empty() const;

    bool get(const char* key, int& out) const;
    bool get(const char* key, int64_t& out) const;
    bool get(const char* key, bool& out) const;
    bool get(const char* key, std::string& out) const;

    [[nodiscard]] int getInt(const char* key, int fallback = 0) const;
    [[nodiscard]] bool getBool(const char* key, bool fallback = false) const;
    [[nodiscard]] std::string getString(const char* key, const char* fallback = "") const;

    /// Print nested value (object/array/string/number) as JSON text.
    bool getJson(const char* key, std::string& out) const;

    /// Whole params object as JSON (`{}` if empty/invalid).
    [[nodiscard]] std::string dump() const;

private:
    cJSON* root_ = nullptr;

    cJSON* item(const char* key) const;
};

/// Fill `out` from a full RPC request body (`id` / `method` / `params`).
/// On success `out.params` owns a heap blob — caller must free.
/// Returns false if the payload is not a JSON object (nothing to free).
[[nodiscard]] bool parseRpcRequest(std::string_view payload, RpcRequest& out);

} // namespace cogitor::iot
