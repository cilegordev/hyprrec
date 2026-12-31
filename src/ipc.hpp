#pragma once
#include "common.hpp"
#include <cstdint>
#include <string>
#include <vector>

struct MonitorInfo {
    std::string name;
    int         x = 0, y = 0, w = 0, h = 0; // logical, rotation applied
    double      scale     = 1;
    int         workspace = 0, special = 0;
    bool        focused = false;
};

struct WindowInfo {
    uint32_t    handle = 0; // for hyprland-toplevel-export
    Rect        box;        // global logical coordinates
    int         workspace = 0, focusOrder = 0;
    bool        floating = false, fullscreen = false;
    std::string title;
};

// Hyprland request socket (.socket.sock), no hyprctl or jq needed.
class Ipc {
  public:
    Ipc();
    std::vector<MonitorInfo> monitors() const;
    std::vector<WindowInfo>  visibleWindows() const; // top-most first
    bool                     activeWindow(WindowInfo& out) const;
    bool                     style(uint32_t& accent, int& rounding) const;

  private:
    std::string request(const std::string& cmd) const;
    std::string m_socket;
};
