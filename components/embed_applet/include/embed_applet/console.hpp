#pragma once

/**
 * Line protocol shared by uart and rpc applets (STM32 UartLoader-compatible).
 *
 *   !PING
 *   !LS flash [dir]
 *   !PUT flash <path> <size> <crc32>
 *   !D <seq> <crc32> <base64>
 *   !END / !ABORT
 *   !RM flash <path>
 *   !APPS
 *   !START <name> / !STOP <name>
 *   !BOOT [normal|safe]
 *   !REBOOT
 */

#include <cstddef>
#include <cstdint>

namespace embed::applet {

class Console {
public:
    static constexpr size_t kLineCap = 320;
    static constexpr size_t kChunkMax = 192;
    static constexpr size_t kReplyCap = 512;

    struct Hooks {
        void (*tx)(const char* data, size_t len, void* ctx) = nullptr;
        void (*setQuiet)(bool quiet, void* ctx) = nullptr;
        void (*reboot)(void* ctx) = nullptr;
        bool (*boot)(const char* arg, char* out, size_t cap, void* ctx) = nullptr;
        void* ctx = nullptr;
    };

    static Console& instance();

    void setHooks(const Hooks& hooks) noexcept { hooks_ = hooks; }
    [[nodiscard]] const Hooks& hooks() const noexcept { return hooks_; }

    void feed(const uint8_t* data, size_t len) noexcept;
    void feedChar(char c) noexcept;

    /// Run one console line (optional leading '!'). Reply text into @p out.
    /// @return 0 on handled input, -1 on bad args.
    int execLine(const char* line, char* out, size_t cap) noexcept;

    [[nodiscard]] bool transferActive() const noexcept { return txActive_; }

    void abortTransfer(bool sendReply) noexcept;

private:
    Console() = default;

    void handleLine(char* line) noexcept;
    void cmdLs(char* args) noexcept;
    void cmdPut(char* args) noexcept;
    void cmdData(char* args) noexcept;
    void cmdEnd() noexcept;
    void cmdRm(char* args) noexcept;
    void cmdApps() noexcept;
    void cmdStart(char* args) noexcept;
    void cmdStop(char* args) noexcept;
    void cmdBoot(char* args) noexcept;

    void reply(const char* text) noexcept;
    void replyErr(const char* reason) noexcept;

    Hooks hooks_{};
    char line_[kLineCap]{};
    size_t lineLen_ = 0;
    bool lineOverflow_ = false;

    bool txActive_ = false;
    char txPath_[96]{};
    uint32_t txExpected_ = 0;
    uint32_t txReceived_ = 0;
    uint32_t txExpectCrc_ = 0;
    uint32_t txCrcState_ = 0xFFFFFFFFu;
    uint32_t txNextSeq_ = 0;
    void* txFile_ = nullptr; // FILE*
};

/// Commands allowed over Cogitor RPC method `cmd` (no streaming / reboot).
[[nodiscard]] bool consoleCommandAllowed(const char* line) noexcept;

/// Transfer lines (!PUT / !D / !END / !ABORT) for RPC applet install-* path.
[[nodiscard]] bool consoleTransferAllowed(const char* line) noexcept;

} // namespace embed::applet
