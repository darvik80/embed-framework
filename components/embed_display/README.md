# embed_display

SPI LCD `embed::display::DisplayService` for ESP-IDF ≥5.5.

- Controllers: **GC9A01** (default) / ST7789 (Kconfig)
- API: fill, text, RGB565 blit, PNG decode/scale, GIF animator
- Assets: project-root `assets/*.{png,gif}` embedded at build time

App owns product UI (which asset / when). Example consumer: `bar-tech/bar-face`.

```cpp
registry.createService<embed::display::DisplayService>();
// later:
display->showAsset("barmen-idle");
```
