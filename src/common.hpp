#pragma once
#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

// Set by the signal handlers in main.cpp.
extern volatile sig_atomic_t gStop, gPauseToggle;

[[noreturn]] inline void fail(const std::string& msg) {
    throw std::runtime_error(msg);
}

inline std::string envOr(const char* name, const std::string& fallback) {
    const char* v = getenv(name);
    return v && *v ? v : fallback;
}

inline std::string runtimeDir() {
    return envOr("XDG_RUNTIME_DIR", "/tmp");
}

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

// Pixels are 0x00RRGGBB, which is "bgr0" for ffmpeg and CAIRO_FORMAT_RGB24.
struct Image {
    int                   w = 0, h = 0;
    std::vector<uint32_t> px;

    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_, 0) {}

    // Copy the part of src that starts at (sx, sy) into this image. Outside stays black.
    void blit(const Image& src, int sx, int sy) {
        std::fill(px.begin(), px.end(), 0);
        const int x0 = std::max(0, -sx), x1 = std::min(w, src.w - sx);
        for (int y = 0; y < h; ++y)
            if (y + sy >= 0 && y + sy < src.h && x1 > x0)
                memcpy(&px[(size_t)y * w + x0], &src.px[(size_t)(y + sy) * src.w + sx + x0], (size_t)(x1 - x0) * 4);
    }
    Image crop(const Rect& r) const {
        Image out(std::max(1, r.w), std::max(1, r.h));
        out.blit(*this, r.x, r.y);
        return out;
    }
};
