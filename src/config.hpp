#pragma once
#include <cstdint>
#include <string>

// Colors are 0xAARRGGBB, the same as Hyprland and hyprstat.
struct Config {
    std::string screenshotDir, videoDir, encoder = "auto", font = "DejaVu Sans 10";
    int         fps = 30, rounding = -1;
    bool        followAccent = true, notify = true;
    uint32_t    glass = 0x66101722, foreground = 0xffe6e9ef, muted = 0xff6b7385;
    uint32_t    accent = 0xff33ccff, urgent = 0xffff5f6d, onAccent = 0xff0d1117;

    static std::string defaultPath();
    static Config      load(const std::string& path);
};
