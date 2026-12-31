#pragma once
#include "common.hpp"
#include <memory>
#include <string>
#include <vector>
#include <wayland-client.h>

struct ShmBuffer {
    wl_buffer* buffer = nullptr;
    void*      data   = nullptr;
    size_t     size   = 0;
    int        w = 0, h = 0, stride = 0;
    uint32_t   format = 0;
    bool       busy   = false;

    ShmBuffer() = default;
    ShmBuffer(const ShmBuffer&) = delete;
    ~ShmBuffer() { destroy(); }
    void create(wl_shm* shm, int w, int h, int stride, uint32_t format);
    void destroy();
};

struct OutputInfo {
    wl_output*  output    = nullptr;
    int         transform = 0;
    std::string name;
};

class Wayland {
  public:
    Wayland();
    ~Wayland();

    OutputInfo& output(const std::string& name);
    // Dispatch events, waiting at most timeoutMs. Throws when the connection is lost.
    void pump(int timeoutMs);

    // Both return the picture as it looks on screen, in physical pixels.
    Image captureOutput(const std::string& monitor, bool cursor);
    Image captureWindow(uint32_t handle, const std::string& monitor, bool cursor);

    wl_display*                                display    = nullptr;
    wl_compositor*                             compositor = nullptr;
    wl_shm*                                    shm        = nullptr;
    wl_seat*                                   seat       = nullptr;
    uint32_t                                   seatCaps   = 0;
    struct zwlr_screencopy_manager_v1*         screencopy = nullptr;
    struct zwlr_layer_shell_v1*                layerShell = nullptr;
    struct wp_viewporter*                      viewporter = nullptr;
    struct hyprland_toplevel_export_manager_v1* toplevel  = nullptr;
    std::vector<std::unique_ptr<OutputInfo>>   outputs;

  private:
    ShmBuffer m_outputBuf, m_windowBuf, m_kickBuf;
};
