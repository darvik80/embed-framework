#include "display/gif_animator.hpp"
#include "decoders/gif_decoder.hpp"
#include "embed/heap.hpp"

#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <cstring>

static constexpr char TAG_GIFA[] = "gif.anim";

namespace embed::display {

// ── RGB888 → RGB565 ────────────────────────────────────────────────────

static inline uint16_t to_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(
        ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// ── Destructor ─────────────────────────────────────────────────────────

GifAnimator::~GifAnimator() {
    stop();
}

// ── play() ─────────────────────────────────────────────────────────────

bool GifAnimator::play(void* panel, int x, int y,
                       const uint8_t* data, size_t size,
                       FrameBlit blit, void* blitCtx)
{
    // Stop any running animation first
    stop();

    if (!data || size == 0) return false;
    if (!blit && !panel) return false;

    // Open the GIF
    GifHandle* g = gif_open(data, size);
    if (!g) {
        ESP_LOGE(TAG_GIFA, "gif_open failed");
        return false;
    }

    const auto& info = gif_info(g);

    // Allocate DMA-capable line buffer (RGB565)
    uint16_t* lb = static_cast<uint16_t*>(
        heap_caps_malloc(info.canvas_w * sizeof(uint16_t), MALLOC_CAP_DMA));
    if (!lb) {
        ESP_LOGE(TAG_GIFA, "line buffer alloc failed");
        gif_close(g);
        return false;
    }

    panel_   = panel;
    drawX_   = x;
    drawY_   = y;
    gif_     = g;
    lineBuf_ = lb;
    blit_    = blit;
    blitCtx_ = blitCtx;
    if (blit_) {
        frameBuf_ = static_cast<uint16_t*>(embed::heap::mallocPreferPsram(
            static_cast<size_t>(info.canvas_w) * static_cast<size_t>(info.canvas_h) *
            sizeof(uint16_t)));
        if (!frameBuf_) {
            ESP_LOGE(TAG_GIFA, "frame buffer alloc failed");
            stop();
            return false;
        }
    }

    // Paint first frame NOW so status switch isn't blank/old until task runs.
    auto* lcd = static_cast<esp_lcd_panel_handle_t>(panel_);
    if (gif_next_frame(g) != 0) {
        const int cw = info.canvas_w;
        const int ch = info.canvas_h;
        const uint8_t* canvas = gif_canvas(g);
        if (blit_ && frameBuf_) {
            for (int i = 0; i < cw * ch; ++i) {
                frameBuf_[i] = to_rgb565(canvas[i * 3], canvas[i * 3 + 1],
                                         canvas[i * 3 + 2]);
            }
            blit_(blitCtx_, x, y, cw, ch, frameBuf_);
        } else {
            for (int row = 0; row < ch; ++row) {
                const uint8_t* src = canvas + row * cw * 3;
                for (int col = 0; col < cw; ++col) {
                    lb[col] = to_rgb565(src[col * 3], src[col * 3 + 1],
                                        src[col * 3 + 2]);
                }
                const int ly = y + row;
                esp_lcd_panel_draw_bitmap(lcd, x, ly, x + cw, ly + 1, lb);
            }
        }
    }

    running_ = true;

    // 8 KB stack — prefer PSRAM (internal DRAM near empty on face boards).
    animTask_ = embed::Task::createPinned(animTaskEntry, "gif_anim", 8192, this, 5, 1);
    if (!animTask_) {
        ESP_LOGE(TAG_GIFA, "task create failed");
        running_ = false;
        gif_close(g);
        heap_caps_free(lb);
        gif_ = nullptr;
        lineBuf_ = nullptr;
        return false;
    }

    ESP_LOGI(TAG_GIFA, "GIF playback started: %ux%u at (%d,%d) stack=%s",
             info.canvas_w, info.canvas_h, x, y,
             animTask_.usesPsramStack() ? "PSRAM" : "DRAM");
    return true;
}

// ── stop() ─────────────────────────────────────────────────────────────

void GifAnimator::stop() {
    if (!running_ && !animTask_ && !gif_) return;

    running_ = false;

    if (animTask_) {
        // Wait for anim task to exit cleanly (clears handle via suicide).
        for (int i = 0; i < 30 && animTask_; ++i) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (animTask_) {
            eTaskState state = eTaskGetState(animTask_.get());
            if (state != eDeleted) {
                animTask_.reset();
            } else {
                (void)animTask_.release();
            }
        }
    }

    if (gif_) {
        gif_close(gif_);
        gif_ = nullptr;
    }
    if (lineBuf_) {
        heap_caps_free(lineBuf_);
        lineBuf_ = nullptr;
    }
    if (frameBuf_) {
        heap_caps_free(frameBuf_);
        frameBuf_ = nullptr;
    }
    blit_ = nullptr;
    blitCtx_ = nullptr;

    ESP_LOGI(TAG_GIFA, "GIF playback stopped");
}

// ── FreeRTOS task entry ────────────────────────────────────────────────

void GifAnimator::animTaskEntry(void* arg) {
    auto* self = static_cast<GifAnimator*>(arg);
    self->animTask();
    self->animTask_.suicide();
}

// ── Animation loop ─────────────────────────────────────────────────────

void GifAnimator::animTask() {
    auto* panel = static_cast<esp_lcd_panel_handle_t>(panel_);
    const auto& info = gif_info(gif_);
    const int cw = info.canvas_w;
    const int ch = info.canvas_h;

    while (running_) {
        int ret = gif_next_frame(gif_);

        if (ret == 0) {
            // No more frames — rewind and loop
            gif_rewind(gif_);
            ret = gif_next_frame(gif_);
            if (ret == 0) {
                ESP_LOGW(TAG_GIFA, "empty GIF after rewind");
                break;
            }
        }

        const auto& fr = gif_frame(gif_);
        const uint8_t* canvas = gif_canvas(gif_);

        if (blit_ && frameBuf_) {
            for (int i = 0; i < cw * ch && running_; ++i) {
                frameBuf_[i] = to_rgb565(canvas[i * 3],
                                          canvas[i * 3 + 1],
                                          canvas[i * 3 + 2]);
            }
            if (running_) {
                blit_(blitCtx_, drawX_, drawY_, cw, ch, frameBuf_);
            }
        } else {
            // Fallback: line-by-line when no frame sink is wired.
            for (int row = 0; row < ch && running_; ++row) {
                const uint8_t* src = canvas + row * cw * 3;
                for (int col = 0; col < cw; ++col) {
                    lineBuf_[col] = to_rgb565(src[col * 3],
                                               src[col * 3 + 1],
                                               src[col * 3 + 2]);
                }
                int ly = drawY_ + row;
                esp_lcd_panel_draw_bitmap(panel,
                                          drawX_, ly,
                                          drawX_ + cw, ly + 1,
                                          lineBuf_);
            }
        }

        // Wait for frame delay (convert centiseconds → ticks)
        uint16_t delay_cs = fr.delay_cs;
        if (delay_cs < 2) delay_cs = 10; // minimum 20 ms to avoid busy-loop
        TickType_t ticks = pdMS_TO_TICKS(delay_cs * 10);
        if (ticks == 0) ticks = 1;
        vTaskDelay(ticks);
    }

    running_ = false;
    ESP_LOGI(TAG_GIFA, "animation task finished");
}

} // namespace embed::display
