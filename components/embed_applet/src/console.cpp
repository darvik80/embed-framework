#include "embed_applet/console.hpp"
#include "embed_applet/runtime.hpp"

#include "esp_rom_crc.h"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

namespace embed::applet {

namespace {

int b64Val(char c) noexcept
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
    if (c >= '0' && c <= '9') return 52 + (c - '0');
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int b64Decode(const char* src, uint8_t* dst, size_t cap) noexcept
{
    const size_t len = std::strlen(src);
    if (len == 0 || (len % 4u) != 0) {
        return -1;
    }
    size_t out = 0;
    for (size_t i = 0; i < len; i += 4u) {
        const int a = b64Val(src[i]);
        const int b = b64Val(src[i + 1]);
        const bool padC = (src[i + 2] == '=');
        const bool padD = (src[i + 3] == '=');
        const int c = padC ? 0 : b64Val(src[i + 2]);
        const int d = padD ? 0 : b64Val(src[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            return -1;
        }
        if (padC && !padD) {
            return -1;
        }
        if ((padC || padD) && i + 4u != len) {
            return -1;
        }
        const uint32_t triple = (static_cast<uint32_t>(a) << 18) |
                                (static_cast<uint32_t>(b) << 12) |
                                (static_cast<uint32_t>(c) << 6) |
                                static_cast<uint32_t>(d);
        if (out >= cap) {
            return -1;
        }
        dst[out++] = static_cast<uint8_t>((triple >> 16) & 0xFFu);
        if (!padC) {
            if (out >= cap) {
                return -1;
            }
            dst[out++] = static_cast<uint8_t>((triple >> 8) & 0xFFu);
        }
        if (!padD) {
            if (out >= cap) {
                return -1;
            }
            dst[out++] = static_cast<uint8_t>(triple & 0xFFu);
        }
    }
    return static_cast<int>(out);
}

char* nextTok(char*& p) noexcept
{
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '\0') {
        return nullptr;
    }
    char* start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        ++p;
    }
    if (*p != '\0') {
        *p++ = '\0';
    }
    return start;
}

bool parseU32(const char* s, int base, uint32_t& out) noexcept
{
    if (!s || *s == '\0') {
        return false;
    }
    uint64_t v = 0;
    for (const char* p = s; *p; ++p) {
        const char c = *p;
        unsigned d = 0;
        if (c >= '0' && c <= '9') {
            d = static_cast<unsigned>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = static_cast<unsigned>(c - 'a') + 10u;
        } else if (c >= 'A' && c <= 'F') {
            d = static_cast<unsigned>(c - 'A') + 10u;
        } else {
            return false;
        }
        if (d >= static_cast<unsigned>(base)) {
            return false;
        }
        v = v * static_cast<unsigned>(base) + d;
        if (v > 0xFFFFFFFFu) {
            return false;
        }
    }
    out = static_cast<uint32_t>(v);
    return true;
}

bool isFlashVol(const char* s) noexcept
{
    return s && std::strcmp(s, "flash") == 0;
}

void joinStoragePath(char* out, size_t cap, const char* rel) noexcept
{
    if (!rel || rel[0] == '\0' || std::strcmp(rel, "/") == 0) {
        std::snprintf(out, cap, "%s", kStorageBase);
        return;
    }
    if (rel[0] == '/') {
        std::snprintf(out, cap, "%s%s", kStorageBase, rel);
    } else {
        std::snprintf(out, cap, "%s/%s", kStorageBase, rel);
    }
}

char toUpper(char c) noexcept
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

bool isSpace(char c) noexcept
{
    return c == ' ' || c == '\t';
}

const char* firstWord(const char* line, char* word, size_t cap) noexcept
{
    const char* p = (*line == '!') ? line + 1 : line;
    size_t n = 0;
    while (p[n] && !isSpace(p[n])) {
        if (n + 1 >= cap) {
            return nullptr;
        }
        word[n] = toUpper(p[n]);
        ++n;
    }
    word[n] = '\0';
    return p + n;
}

struct CaptureCtx {
    char* buf;
    size_t cap;
    size_t len;
    Console::Hooks prev;
};

void captureTx(const char* data, size_t len, void* raw)
{
    auto* c = static_cast<CaptureCtx*>(raw);
    if (!c || !c->buf || c->cap == 0) {
        return;
    }
    const size_t room = (c->cap > 1 && c->len < c->cap - 1) ? (c->cap - 1 - c->len) : 0;
    const size_t n = len < room ? len : room;
    if (n) {
        std::memcpy(c->buf + c->len, data, n);
        c->len += n;
        c->buf[c->len] = '\0';
    }
}

} // namespace

Console& Console::instance()
{
    static Console c;
    return c;
}

void Console::reply(const char* text) noexcept
{
    if (hooks_.tx && text) {
        hooks_.tx(text, std::strlen(text), hooks_.ctx);
    }
}

void Console::replyErr(const char* reason) noexcept
{
    char buf[96];
    std::snprintf(buf, sizeof(buf), "!ERR %s\n", reason ? reason : "error");
    reply(buf);
}

void Console::feed(const uint8_t* data, size_t len) noexcept
{
    for (size_t i = 0; i < len; ++i) {
        feedChar(static_cast<char>(data[i]));
    }
}

void Console::feedChar(char c) noexcept
{
    if (c == '\r') {
        return;
    }
    if (c == '\n') {
        if (lineOverflow_) {
            lineOverflow_ = false;
            lineLen_ = 0;
            replyErr("line too long");
            return;
        }
        line_[lineLen_] = '\0';
        lineLen_ = 0;
        if (line_[0] == '!') {
            handleLine(line_);
        }
        return;
    }
    if (lineOverflow_) {
        return;
    }
    if (lineLen_ + 1 >= kLineCap) {
        lineOverflow_ = true;
        return;
    }
    line_[lineLen_++] = c;
}

int Console::execLine(const char* line, char* out, size_t cap) noexcept
{
    if (!line || !out || cap == 0) {
        return -1;
    }
    out[0] = '\0';
    const size_t len = std::strlen(line);
    if (len == 0 || len > kLineCap - 3) {
        return -1;
    }

    CaptureCtx capCtx{out, cap, 0, hooks_};
    Hooks h = hooks_;
    h.tx = captureTx;
    h.ctx = &capCtx;
    hooks_ = h;

    char buf[kLineCap];
    size_t n = 0;
    if (line[0] != '!') {
        buf[n++] = '!';
    }
    std::memcpy(buf + n, line, len);
    n += len;
    buf[n++] = '\n';
    buf[n] = '\0';
    feed(reinterpret_cast<const uint8_t*>(buf), n);

    hooks_ = capCtx.prev;
    return 0;
}

void Console::abortTransfer(bool sendReply) noexcept
{
    if (txActive_) {
        txActive_ = false;
        if (txFile_) {
            std::fclose(static_cast<FILE*>(txFile_));
            txFile_ = nullptr;
            std::remove(txPath_);
        }
        if (hooks_.setQuiet) {
            hooks_.setQuiet(false, hooks_.ctx);
        }
    }
    if (sendReply) {
        reply("!OK ABORTED\n");
    }
}

void Console::handleLine(char* line) noexcept
{
    char* p = line;
    char* cmd = nextTok(p);
    if (!cmd) {
        return;
    }
    for (char* c = cmd; *c; ++c) {
        if (*c >= 'a' && *c <= 'z') {
            *c = static_cast<char>(*c - 'a' + 'A');
        }
    }

    if (std::strcmp(cmd, "!PING") == 0) {
        reply("!OK PONG\n");
    } else if (std::strcmp(cmd, "!PUT") == 0) {
        cmdPut(p);
    } else if (std::strcmp(cmd, "!D") == 0) {
        cmdData(p);
    } else if (std::strcmp(cmd, "!END") == 0) {
        cmdEnd();
    } else if (std::strcmp(cmd, "!ABORT") == 0) {
        abortTransfer(true);
    } else if (std::strcmp(cmd, "!RM") == 0) {
        cmdRm(p);
    } else if (std::strcmp(cmd, "!LS") == 0) {
        cmdLs(p);
    } else if (std::strcmp(cmd, "!APPS") == 0) {
        cmdApps();
    } else if (std::strcmp(cmd, "!START") == 0) {
        cmdStart(p);
    } else if (std::strcmp(cmd, "!STOP") == 0) {
        cmdStop(p);
    } else if (std::strcmp(cmd, "!BOOT") == 0) {
        cmdBoot(p);
    } else if (std::strcmp(cmd, "!REBOOT") == 0) {
        reply("!OK\n");
        if (hooks_.reboot) {
            hooks_.reboot(hooks_.ctx);
        }
    } else {
        replyErr("unknown command");
    }
}

void Console::cmdLs(char* args) noexcept
{
    if (!isFlashVol(nextTok(args))) {
        replyErr("bad volume");
        return;
    }
    const char* dir = nextTok(args);
    char path[128];
    joinStoragePath(path, sizeof(path), dir ? dir : "");

    DIR* d = opendir(path);
    if (!d) {
        replyErr("list failed");
        return;
    }

    char body[256] = "";
    size_t blen = 0;
    while (dirent* ent = readdir(d)) {
        if (!ent->d_name[0] || ent->d_name[0] == '.') {
            continue;
        }
        char full[288];
        if (std::snprintf(full, sizeof(full), "%s/%s", path, ent->d_name) >=
            static_cast<int>(sizeof(full))) {
            continue;
        }
        struct stat st {};
        const bool isDir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        char item[96];
        int n = 0;
        if (isDir) {
            n = std::snprintf(item, sizeof(item), "%s%s/", blen ? "," : "", ent->d_name);
        } else {
            n = std::snprintf(item, sizeof(item), "%s%s:%lu", blen ? "," : "", ent->d_name,
                              static_cast<unsigned long>(st.st_size));
        }
        if (n <= 0 || blen + static_cast<size_t>(n) >= sizeof(body) - 1) {
            break;
        }
        std::memcpy(body + blen, item, static_cast<size_t>(n));
        blen += static_cast<size_t>(n);
        body[blen] = '\0';
    }
    closedir(d);

    char out[272];
    std::snprintf(out, sizeof(out), "!OK %s\n", body);
    reply(out);
}

void Console::cmdPut(char* args) noexcept
{
    if (txActive_) {
        abortTransfer(false);
    }
    const char* vol = nextTok(args);
    const char* path = nextTok(args);
    const char* sizeS = nextTok(args);
    const char* crcS = nextTok(args);
    uint32_t size = 0;
    uint32_t crc = 0;
    if (!isFlashVol(vol) || !path || !parseU32(sizeS, 10, size) || !parseU32(crcS, 16, crc)) {
        replyErr("usage: !PUT flash <path> <size> <crc32>");
        return;
    }
    if (!Runtime::instance().storageMounted()) {
        replyErr("storage not mounted");
        return;
    }

    joinStoragePath(txPath_, sizeof(txPath_), path);
    // Ensure parent dirs exist one level (apps/).
    char* slash = std::strrchr(txPath_, '/');
    if (slash && slash != txPath_) {
        *slash = '\0';
        mkdir(txPath_, 0775);
        *slash = '/';
    }

    FILE* f = std::fopen(txPath_, "wb");
    if (!f) {
        replyErr("write_begin failed");
        return;
    }
    txFile_ = f;
    txActive_ = true;
    txExpected_ = size;
    txReceived_ = 0;
    txExpectCrc_ = crc;
    // esp_rom_crc32_le already ~init/~out — 0 starts IEEE 802.3 stream.
    txCrcState_ = 0;
    txNextSeq_ = 0;
    if (hooks_.setQuiet) {
        hooks_.setQuiet(true, hooks_.ctx);
    }
    reply("!OK READY\n");
}

void Console::cmdData(char* args) noexcept
{
    if (!txActive_ || !txFile_) {
        replyErr("no active transfer");
        return;
    }
    const char* seqS = nextTok(args);
    const char* crcS = nextTok(args);
    const char* b64 = nextTok(args);
    uint32_t seq = 0;
    uint32_t chunkCrc = 0;
    if (!parseU32(seqS, 10, seq) || !parseU32(crcS, 16, chunkCrc) || !b64) {
        replyErr("bad data frame");
        return;
    }
    if (seq != txNextSeq_) {
        replyErr("unexpected sequence");
        return;
    }

    uint8_t raw[kChunkMax];
    const int n = b64Decode(b64, raw, sizeof(raw));
    if (n <= 0) {
        replyErr("bad base64");
        return;
    }
    const uint32_t gotChunk = esp_rom_crc32_le(0, raw, static_cast<uint32_t>(n));
    if (gotChunk != chunkCrc) {
        replyErr("chunk crc mismatch");
        return;
    }
    if (txReceived_ + static_cast<uint32_t>(n) > txExpected_) {
        replyErr("size overflow");
        return;
    }
    if (std::fwrite(raw, 1, static_cast<size_t>(n), static_cast<FILE*>(txFile_)) !=
        static_cast<size_t>(n)) {
        abortTransfer(false);
        replyErr("write_chunk failed");
        return;
    }

    txCrcState_ = esp_rom_crc32_le(txCrcState_, raw, static_cast<uint32_t>(n));
    txReceived_ += static_cast<uint32_t>(n);
    ++txNextSeq_;

    char out[32];
    std::snprintf(out, sizeof(out), "!OK %lu\n", static_cast<unsigned long>(seq));
    reply(out);
}

void Console::cmdEnd() noexcept
{
    if (!txActive_ || !txFile_) {
        replyErr("no active transfer");
        return;
    }
    const uint32_t fileCrc = txCrcState_;
    const bool sizeOk = (txReceived_ == txExpected_);
    const bool crcOk = (fileCrc == txExpectCrc_);

    FILE* f = static_cast<FILE*>(txFile_);
    txActive_ = false;
    txFile_ = nullptr;
    if (hooks_.setQuiet) {
        hooks_.setQuiet(false, hooks_.ctx);
    }

    if (!sizeOk || !crcOk) {
        std::fclose(f);
        std::remove(txPath_);
        replyErr(!sizeOk ? "size mismatch" : "file crc mismatch");
        return;
    }
    if (std::fclose(f) != 0) {
        std::remove(txPath_);
        replyErr("write_end failed");
        return;
    }

    char out[48];
    std::snprintf(out, sizeof(out), "!OK STORED %lu\n", static_cast<unsigned long>(txReceived_));
    reply(out);
}

void Console::cmdRm(char* args) noexcept
{
    if (!isFlashVol(nextTok(args))) {
        replyErr("usage: !RM flash <path>");
        return;
    }
    const char* path = nextTok(args);
    if (!path) {
        replyErr("usage: !RM flash <path>");
        return;
    }
    char full[128];
    joinStoragePath(full, sizeof(full), path);
    if (std::remove(full) != 0) {
        replyErr("remove failed");
        return;
    }
    reply("!OK\n");
}

void Console::cmdApps() noexcept
{
    struct Ctx {
        char body[256];
        size_t len;
    } ctx{{}, 0};

    Runtime::instance().forEach(
        [](const CapabilityDef& d, State state, void* raw) {
            auto* c = static_cast<Ctx*>(raw);
            char item[48];
            const int n = std::snprintf(item, sizeof(item), "%s%s=%s", c->len ? "," : "",
                                        d.name, stateName(state));
            if (n > 0 && c->len + static_cast<size_t>(n) < sizeof(c->body) - 1) {
                std::memcpy(c->body + c->len, item, static_cast<size_t>(n));
                c->len += static_cast<size_t>(n);
                c->body[c->len] = '\0';
            }
        },
        &ctx);

    char out[272];
    std::snprintf(out, sizeof(out), "!OK %s\n", ctx.body);
    reply(out);
}

void Console::cmdStart(char* args) noexcept
{
    const char* name = nextTok(args);
    if (!name) {
        replyErr("usage: !START <name>");
        return;
    }
    const OpResult r = Runtime::instance().start(name);
    if (r.code != 0) {
        replyErr(r.message ? r.message : "load failed");
        return;
    }
    reply("!OK\n");
}

void Console::cmdStop(char* args) noexcept
{
    const char* name = nextTok(args);
    if (!name) {
        replyErr("usage: !STOP <name>");
        return;
    }
    if (std::strcmp(name, "uart") == 0 || std::strcmp(name, "rpc") == 0 ||
        std::strcmp(name, "iot") == 0 || std::strcmp(name, "mqtt") == 0 ||
        std::strcmp(name, "coap") == 0) {
        replyErr("stop via applet RPC, not console");
        return;
    }
    const OpResult r = Runtime::instance().stop(name);
    if (r.code != 0) {
        replyErr(r.message ? r.message : "unload failed");
        return;
    }
    reply("!OK\n");
}

void Console::cmdBoot(char* args) noexcept
{
    if (!hooks_.boot) {
        replyErr("boot control unavailable");
        return;
    }
    const char* arg = nextTok(args);
    char out[96] = "";
    if (!hooks_.boot(arg ? arg : "", out, sizeof(out), hooks_.ctx)) {
        replyErr(out[0] ? out : "boot command failed");
        return;
    }
    char line[128];
    std::snprintf(line, sizeof(line), "!OK %s\n", out);
    reply(line);
}

bool consoleCommandAllowed(const char* line) noexcept
{
    char word[8];
    if (!line || !firstWord(line, word, sizeof(word))) {
        return false;
    }
    return std::strcmp(word, "PING") == 0 || std::strcmp(word, "LS") == 0 ||
           std::strcmp(word, "APPS") == 0 || std::strcmp(word, "START") == 0 ||
           std::strcmp(word, "STOP") == 0 || std::strcmp(word, "BOOT") == 0 ||
           std::strcmp(word, "RM") == 0;
}

bool consoleTransferAllowed(const char* line) noexcept
{
    char word[8];
    if (!line || !firstWord(line, word, sizeof(word))) {
        return false;
    }
    return std::strcmp(word, "PUT") == 0 || std::strcmp(word, "D") == 0 ||
           std::strcmp(word, "END") == 0 || std::strcmp(word, "ABORT") == 0;
}

} // namespace embed::applet
