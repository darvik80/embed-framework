#pragma once

#include "embed/service.hpp"
#include "display/gif_animator.hpp"

#include <cstdint>
#include <cstddef>

namespace embed::display {

/// SPI LCD display service (GC9A01 / ST7789 via Kconfig).
///
/// Pure rendering — no event subscriptions, no timers, no coupling to
/// voice/IoT. start() inits the panel via esp_lcd and leaves it white;
/// the application chooses what to render via showAsset() / draw*.
///
/// Asset table comes from the app project `assets/` folder (CMake
/// EMBED_FILES in this component globs `${CMAKE_SOURCE_DIR}/assets`).
/// showAsset() probes "<name>.png" then "<name>.gif".
class DisplayService : public embed::Service {
public:
    DisplayService() = default;
    const char* serviceName() const override { return "DisplayService"; }

    void start() override;
    void stop() override;

    /// Try to show an asset by base name (e.g. "barmen-listen").
    /// Stops any running animation first, then probes "<name>.png"
    /// (decoded at runtime by the built-in PNG decoder, scaled to
    /// fit the panel) and "<name>.gif" (animated, run through
    /// GifAnimator). Returns true when something was drawn.
    /// Logs a warning and leaves the panel unchanged when neither
    /// is embedded. Thread-safe — can be called from any task.
    bool showAsset(const char* name);

    /// Fill the entire screen with a 16-bit RGB565 colour.
    void fillColour(uint16_t rgb565);

    /// Draw a text string at (x, y) using the built-in 8×8 bitmap font.
    /// Colour is 16-bit RGB565.
    void drawText(int x, int y, const char* text, uint16_t colour);

    /// Draw raw RGB565 bitmap at (x, y). Low-level primitive.
    void drawBitmap(int x, int y, int w, int h, const uint16_t* rgb565);

    /// Decode PNG from memory buffer and draw at (x, y).
    /// Data can come from flash, FS, or network.
    /// Returns true on success.
    bool drawPng(int x, int y, const uint8_t* data, size_t size);

    /// Decode PNG from memory buffer, scale it to fit the destW x destH
    /// box preserving aspect ratio (centred inside the box), and draw.
    /// Alpha is blended against white. Returns true on success.
    bool drawPngScaled(int x, int y, int destW, int destH,
                       const uint8_t* data, size_t size);

    /// Blit a pre-formatted RGB565 image buffer at (x, y) of size w x h.
    /// The buffer must be a contiguous w*h array of uint16_t pixels in
    /// RGB565 LE format. No decode, no scaling, no dithering — a
    /// row-by-row copy straight to the panel.
    void drawRgb565(int x, int y, int w, int h, const uint16_t* rgb565);

    /// Copy native RGB565 from the soft framebuffer (mirrors panel draws).
    /// Returns false if soft FB missing / OOM / empty rect after clip.
    bool readRgb565(int x, int y, int w, int h, uint16_t* out) const;

    int width() const { return width_; }
    int height() const { return height_; }
    bool hasSoftFramebuffer() const { return softFb_ != nullptr; }

    /// Start playing an animated GIF at (x, y).
    /// The data buffer must remain valid for the lifetime of playback.
    /// Stops any previously running GIF animation.
    bool playGif(int x, int y, const uint8_t* data, size_t size);

    /// Stop current GIF animation.
    void stopGif();

private:
    bool initPanel();
    void ensureSoftFb();
    void stampSoftFb(int x, int y, int w, int h,
                     const uint16_t* native, int stride);
    void fillSoftFb(uint16_t native);

    void* panelHandle_ = nullptr;   ///< esp_lcd_panel_handle_t
    int width_  = 0;
    int height_ = 0;
    uint16_t* softFb_ = nullptr;    ///< native RGB565 mirror (PSRAM if possible)
    GifAnimator gifAnim_;
    char currentAsset_[48] = {};    ///< last showAsset() name; skip reload if same
};

} // namespace embed::display
