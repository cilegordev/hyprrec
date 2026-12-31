#pragma once
#include "config.hpp"
#include "ipc.hpp"
#include "wayland.hpp"
#include <map>
#include <optional>

// ---- region and window picker ----
struct Selection {
    std::string monitor;
    Rect        rect;        // logical, relative to the monitor
    uint32_t    window = 0;  // set when a window was clicked
};
// windowOnly: only a click on a window selects. frozen: screenshots to show behind the dimming.
std::optional<Selection> pick(Wayland& wl, const Config& cfg, const std::vector<MonitorInfo>& monitors,
                              const std::vector<WindowInfo>& windows, bool windowOnly, const std::map<std::string, Image>* frozen);

// ---- panel ----
enum Area { AREA_SCREEN = 0, AREA_REGION = 1, AREA_WINDOW = 2 };
struct PanelChoice {
    int  tab = 0; // 0 = screenshot, 1 = record
    int  area = AREA_SCREEN, delay = 0, fps = 30;
    bool shotCursor = false, recCursor = true, system = false, mic = false;
};
// Returns true when a capture was requested. Pause and stop are handled inside the panel.
bool panel(Wayland& wl, const Config& cfg, const MonitorInfo& monitor, PanelChoice& choice);
