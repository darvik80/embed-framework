#include "embed_extra/garland_effects.hpp"

#include <cmath>
#include <cstring>

namespace embed::garland {

namespace {

const char* kEffects[] = {
    "off", "white", "warm", "red", "green", "blue", "blink", "strobe", "breathe",
    "chase", "comet", "scanner", "fill", "theater", "sparkle", "fire", "rainbow",
    "police", "christmas", nullptr};

int clamp255(float v)
{
    if (v < 0) {
        return 0;
    }
    if (v > 255) {
        return 255;
    }
    return static_cast<int>(v + 0.5f);
}

void hsvRGB(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b)
{
    h = std::fmod(h, 360.f);
    if (h < 0) {
        h += 360.f;
    }
    const float c = v * s;
    const float x = c * (1.f - std::fabs(std::fmod(h / 60.f, 2.f) - 1.f));
    const float m = v - c;
    float rf = 0, gf = 0, bf = 0;
    if (h < 60) {
        rf = c;
        gf = x;
    } else if (h < 120) {
        rf = x;
        gf = c;
    } else if (h < 180) {
        gf = c;
        bf = x;
    } else if (h < 240) {
        gf = x;
        bf = c;
    } else if (h < 300) {
        rf = x;
        bf = c;
    } else {
        rf = c;
        bf = x;
    }
    r = static_cast<uint8_t>(clamp255((rf + m) * 255.f));
    g = static_cast<uint8_t>(clamp255((gf + m) * 255.f));
    b = static_cast<uint8_t>(clamp255((bf + m) * 255.f));
}

bool push(Cmd* out, int& n, int cap, Cmd c)
{
    if (n >= cap) {
        return false;
    }
    out[n++] = c;
    return true;
}

} // namespace

const char* normalizeEffect(const char* s)
{
    if (!s || !s[0]) {
        return "off";
    }
    for (int i = 0; kEffects[i]; ++i) {
        if (std::strcmp(s, kEffects[i]) == 0) {
            return kEffects[i];
        }
    }
    return "off";
}

bool effectNeedsTick(const char* effect)
{
    effect = normalizeEffect(effect);
    return !(std::strcmp(effect, "off") == 0 || std::strcmp(effect, "white") == 0 ||
             std::strcmp(effect, "warm") == 0 || std::strcmp(effect, "red") == 0 ||
             std::strcmp(effect, "green") == 0 || std::strcmp(effect, "blue") == 0);
}

int paintFrame(const Strip* strips, int stripCount, const char* effect, int frame, Cmd* out, int cap)
{
    effect = normalizeEffect(effect);
    int n = 0;
    if (!strips || !out || cap < 1) {
        return 0;
    }
    for (int si = 0; si < stripCount; ++si) {
        const int gpio = strips[si].gpio;
        const int len = strips[si].length;
        if (len < 1) {
            continue;
        }
        if (std::strcmp(effect, "off") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
        } else if (std::strcmp(effect, "white") == 0) {
            push(out, n, cap, {gpio, 0, len, 255, 255, 255, true});
        } else if (std::strcmp(effect, "warm") == 0) {
            push(out, n, cap, {gpio, 0, len, 255, 170, 60, true});
        } else if (std::strcmp(effect, "red") == 0) {
            push(out, n, cap, {gpio, 0, len, 255, 0, 0, true});
        } else if (std::strcmp(effect, "green") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 220, 0, true});
        } else if (std::strcmp(effect, "blue") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 255, true});
        } else if (std::strcmp(effect, "blink") == 0) {
            const bool on = ((frame / 4) % 2) == 0;
            push(out, n, cap, {gpio, 0, len, 255, 80, 20, on});
        } else if (std::strcmp(effect, "strobe") == 0) {
            push(out, n, cap, {gpio, 0, len, 255, 255, 255, (frame % 2) == 0});
        } else if (std::strcmp(effect, "breathe") == 0) {
            const float v = (std::sinf(static_cast<float>(frame) * 0.18f) + 1.f) / 2.f;
            uint8_t r, g, b;
            hsvRGB(30, 0.9f, 0.15f + 0.85f * v, r, g, b);
            push(out, n, cap, {gpio, 0, len, r, g, b, true});
        } else if (std::strcmp(effect, "chase") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            push(out, n, cap, {gpio, frame % len, 1, 0, 220, 255, true});
        } else if (std::strcmp(effect, "comet") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            const int head = frame % len;
            const float bri[] = {1.f, 0.45f, 0.18f};
            for (int k = 0; k < 3; ++k) {
                const int off = (head - k + len) % len;
                uint8_t r, g, b;
                hsvRGB(200, 0.85f, bri[k], r, g, b);
                push(out, n, cap, {gpio, off, 1, r, g, b, true});
            }
        } else if (std::strcmp(effect, "scanner") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            int cycle = len * 2 - 2;
            if (cycle < 1) {
                cycle = 1;
            }
            int p = frame % cycle;
            if (p >= len) {
                p = cycle - p;
            }
            push(out, n, cap, {gpio, p, 1, 255, 30, 30, true});
        } else if (std::strcmp(effect, "fill") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            const int l = frame % (len + 1);
            if (l > 0) {
                uint8_t r, g, b;
                hsvRGB(static_cast<float>((frame * 3) % 360), 0.9f, 1.f, r, g, b);
                push(out, n, cap, {gpio, 0, l, r, g, b, true});
            }
        } else if (std::strcmp(effect, "theater") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            for (int i = frame % 3; i < len; i += 3) {
                push(out, n, cap, {gpio, i, 1, 255, 200, 40, true});
            }
        } else if (std::strcmp(effect, "sparkle") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            const int a = (frame * 3) % len;
            const int b = (frame * 7 + 4) % len;
            push(out, n, cap, {gpio, a, 1, 255, 255, 255, true});
            if (b != a) {
                push(out, n, cap, {gpio, b, 1, 180, 220, 255, true});
            }
        } else if (std::strcmp(effect, "fire") == 0) {
            const float v =
                0.45f + 0.55f * std::fabs(std::sinf(static_cast<float>(frame) * 0.7f +
                                                    static_cast<float>(gpio)));
            uint8_t r, g, b;
            hsvRGB(18.f + static_cast<float>(frame % 8), 1.f, v, r, g, b);
            push(out, n, cap, {gpio, 0, len, r, g, b, true});
        } else if (std::strcmp(effect, "rainbow") == 0) {
            uint8_t r, g, b;
            hsvRGB(static_cast<float>((frame * 8) % 360), 1.f, 1.f, r, g, b);
            push(out, n, cap, {gpio, 0, len, r, g, b, true});
        } else if (std::strcmp(effect, "police") == 0) {
            if ((frame % 2) == 0) {
                push(out, n, cap, {gpio, 0, len, 255, 0, 0, true});
            } else {
                push(out, n, cap, {gpio, 0, len, 0, 0, 255, true});
            }
        } else if (std::strcmp(effect, "christmas") == 0) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            for (int i = 0; i < len; ++i) {
                if (((i + frame) % 2) == 0) {
                    push(out, n, cap, {gpio, i, 1, 220, 0, 0, true});
                } else {
                    push(out, n, cap, {gpio, i, 1, 0, 180, 40, true});
                }
            }
        } else {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
        }
    }
    return n;
}

} // namespace embed::garland
