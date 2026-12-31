#include "wayland.hpp"
#include "hyprland-toplevel-export-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#define namespace namespace_ // a C++ keyword used as an argument name
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include <cerrno>
#include <ctime>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

void ShmBuffer::create(wl_shm* shm, int w_, int h_, int stride_, uint32_t format_) {
    if (buffer && w == w_ && h == h_ && stride == stride_ && format == format_)
        return;
    destroy();
    w = w_, h = h_, stride = stride_, format = format_;
    size         = (size_t)stride * h;
    const int fd = memfd_create("hyprrec", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) < 0)
        fail("cannot create shared memory");
    data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        data = nullptr;
        close(fd);
        fail("mmap failed");
    }
    auto* pool = wl_shm_create_pool(shm, fd, size);
    buffer     = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
}

void ShmBuffer::destroy() {
    if (buffer)
        wl_buffer_destroy(buffer);
    if (data)
        munmap(data, size);
    buffer = nullptr;
    data   = nullptr;
}

// ---- globals ----
static const wl_output_listener OUTPUT_LISTENER = {
    .geometry    = [](void* d, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*,
                   int32_t transform) { ((OutputInfo*)d)->transform = transform; },
    .mode        = [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
    .done        = [](void*, wl_output*) {},
    .scale       = [](void*, wl_output*, int32_t) {},
    .name        = [](void* d, wl_output*, const char* name) { ((OutputInfo*)d)->name = name; },
    .description = [](void*, wl_output*, const char*) {},
};

static const wl_seat_listener SEAT_LISTENER = {
    .capabilities = [](void* d, wl_seat*, uint32_t caps) { ((Wayland*)d)->seatCaps = caps; },
    .name         = [](void*, wl_seat*, const char*) {},
};

static const wl_registry_listener REGISTRY_LISTENER = {
    .global =
        [](void* d, wl_registry* r, uint32_t id, const char* iface, uint32_t ver) {
            auto&      wl = *(Wayland*)d;
            const auto is = [&](const wl_interface& i) { return !strcmp(iface, i.name); };
            const auto bind = [&](const wl_interface& i, uint32_t max) { return wl_registry_bind(r, id, &i, std::min(ver, max)); };
            if (is(wl_compositor_interface))
                wl.compositor = (wl_compositor*)bind(wl_compositor_interface, 4);
            else if (is(wl_shm_interface))
                wl.shm = (wl_shm*)bind(wl_shm_interface, 1);
            else if (is(wl_seat_interface) && !wl.seat) {
                wl.seat = (wl_seat*)bind(wl_seat_interface, 4);
                wl_seat_add_listener(wl.seat, &SEAT_LISTENER, &wl);
            }
            else if (is(zwlr_screencopy_manager_v1_interface))
                wl.screencopy = (zwlr_screencopy_manager_v1*)bind(zwlr_screencopy_manager_v1_interface, 3);
            else if (is(zwlr_layer_shell_v1_interface))
                wl.layerShell = (zwlr_layer_shell_v1*)bind(zwlr_layer_shell_v1_interface, 4);
            else if (is(wp_viewporter_interface))
                wl.viewporter = (wp_viewporter*)bind(wp_viewporter_interface, 1);
            else if (is(hyprland_toplevel_export_manager_v1_interface))
                wl.toplevel = (hyprland_toplevel_export_manager_v1*)bind(hyprland_toplevel_export_manager_v1_interface, 2);
            else if (is(wl_output_interface)) {
                auto& o   = *wl.outputs.emplace_back(std::make_unique<OutputInfo>());
                o.output  = (wl_output*)bind(wl_output_interface, 4);
                wl_output_add_listener(o.output, &OUTPUT_LISTENER, &o);
            }
        },
    .global_remove = [](void*, wl_registry*, uint32_t) {},
};

Wayland::Wayland() {
    display = wl_display_connect(nullptr);
    if (!display)
        fail("cannot connect to Wayland (check WAYLAND_DISPLAY)");
    wl_registry_add_listener(wl_display_get_registry(display), &REGISTRY_LISTENER, this);
    wl_display_roundtrip(display);
    wl_display_roundtrip(display); // output names
    if (!compositor || !shm || !screencopy || !layerShell || !viewporter)
        fail("the compositor lacks wlr-screencopy, wlr-layer-shell or viewporter");
}

Wayland::~Wayland() {
    m_outputBuf.destroy();
    m_windowBuf.destroy();
    m_kickBuf.destroy();
    if (display)
        wl_display_disconnect(display);
}

OutputInfo& Wayland::output(const std::string& name) {
    for (auto& o : outputs)
        if (o->name == name)
            return *o;
    fail("monitor not found: " + name);
}

void Wayland::pump(int timeoutMs) {
    while (wl_display_prepare_read(display) != 0)
        if (wl_display_dispatch_pending(display) < 0)
            fail("Wayland connection lost");
    wl_display_flush(display);
    pollfd p{wl_display_get_fd(display), POLLIN, 0};
    if (poll(&p, 1, timeoutMs) > 0) {
        if (wl_display_read_events(display) < 0)
            fail("Wayland connection lost");
    } else
        wl_display_cancel_read(display);
    if (wl_display_dispatch_pending(display) < 0)
        fail("Wayland connection lost");
}

// ---- frames ----
namespace {
    struct Frame {
        wl_shm*    shm;
        ShmBuffer* buf;
        uint32_t   format = 0;
        int        w = 0, h = 0, stride = 0;
        bool       yInvert = false, done = false, failed = false;
        // screencopy frame or toplevel export frame
        zwlr_screencopy_frame_v1*           sc = nullptr;
        hyprland_toplevel_export_frame_v1* te = nullptr;

        ~Frame() {
            if (sc)
                zwlr_screencopy_frame_v1_destroy(sc);
            if (te)
                hyprland_toplevel_export_frame_v1_destroy(te);
        }
        void copy() {
            if (!w || !h) {
                failed = true;
                return;
            }
            buf->create(shm, w, h, stride, format);
            if (sc)
                zwlr_screencopy_frame_v1_copy(sc, buf->buffer);
            else
                hyprland_toplevel_export_frame_v1_copy(te, buf->buffer, 1);
        }
        void info(uint32_t f, uint32_t w_, uint32_t h_, uint32_t s) {
            format = f, w = w_, h = h_, stride = s;
        }
    };

    const zwlr_screencopy_frame_v1_listener SC_LISTENER = {
        .buffer =
            [](void* d, zwlr_screencopy_frame_v1* f, uint32_t fmt, uint32_t w, uint32_t h, uint32_t stride) {
                ((Frame*)d)->info(fmt, w, h, stride);
                if (zwlr_screencopy_frame_v1_get_version(f) < 3)
                    ((Frame*)d)->copy();
            },
        .flags        = [](void* d, zwlr_screencopy_frame_v1*, uint32_t flags) { ((Frame*)d)->yInvert = flags & 1; },
        .ready        = [](void* d, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t) { ((Frame*)d)->done = true; },
        .failed       = [](void* d, zwlr_screencopy_frame_v1*) { ((Frame*)d)->failed = true; },
        .damage       = [](void*, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t, uint32_t) {},
        .linux_dmabuf = [](void*, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t) {},
        .buffer_done  = [](void* d, zwlr_screencopy_frame_v1*) { ((Frame*)d)->copy(); },
    };

    const hyprland_toplevel_export_frame_v1_listener TE_LISTENER = {
        .buffer = [](void* d, hyprland_toplevel_export_frame_v1*, uint32_t fmt, uint32_t w, uint32_t h,
                     uint32_t stride) { ((Frame*)d)->info(fmt, w, h, stride); },
        .damage = [](void*, hyprland_toplevel_export_frame_v1*, uint32_t, uint32_t, uint32_t, uint32_t) {},
        .flags  = [](void* d, hyprland_toplevel_export_frame_v1*, uint32_t flags) { ((Frame*)d)->yInvert = flags & 1; },
        .ready  = [](void* d, hyprland_toplevel_export_frame_v1*, uint32_t, uint32_t, uint32_t) { ((Frame*)d)->done = true; },
        .failed = [](void* d, hyprland_toplevel_export_frame_v1*) { ((Frame*)d)->failed = true; },
        .linux_dmabuf = [](void*, hyprland_toplevel_export_frame_v1*, uint32_t, uint32_t, uint32_t) {},
        .buffer_done  = [](void* d, hyprland_toplevel_export_frame_v1*) { ((Frame*)d)->copy(); },
    };

    double now() {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return t.tv_sec + t.tv_nsec / 1e9;
    }

    void wait(Wayland& wl, const Frame& a, const Frame* b = nullptr) {
        const double deadline = now() + 3;
        while (!(a.done || a.failed) || (b && !(b->done || b->failed))) {
            if (now() > deadline)
                fail("the compositor did not deliver a frame");
            wl.pump(50);
        }
    }

    // Convert to 0x00RRGGBB and undo y-invert.
    Image convert(const Frame& f) {
        constexpr uint32_t XB24 = 0x34324258, AB24 = 0x34324241, XR30 = 0x30335258, AR30 = 0x30335241, XB30 = 0x30334258,
                           AB30 = 0x30334241, BG24 = 0x34324742, RG24 = 0x34324752;
        Image out(f.w, f.h);
        for (int y = 0; y < f.h; ++y) {
            const auto* row = (const uint8_t*)f.buf->data + (size_t)(f.yInvert ? f.h - 1 - y : y) * f.stride;
            const auto* in  = (const uint32_t*)row;
            uint32_t*   dst = &out.px[(size_t)y * f.w];
            switch (f.format) {
                case WL_SHM_FORMAT_ARGB8888:
                case WL_SHM_FORMAT_XRGB8888:
                    for (int x = 0; x < f.w; ++x)
                        dst[x] = in[x] & 0xffffff;
                    break;
                case XB24:
                case AB24:
                    for (int x = 0; x < f.w; ++x)
                        dst[x] = (in[x] & 0x00ff00) | (in[x] >> 16 & 0xff) | (in[x] & 0xff) << 16;
                    break;
                case XR30:
                case AR30:
                    for (int x = 0; x < f.w; ++x)
                        dst[x] = (in[x] >> 22 & 0xff) << 16 | (in[x] >> 12 & 0xff) << 8 | (in[x] >> 2 & 0xff);
                    break;
                case XB30:
                case AB30:
                    for (int x = 0; x < f.w; ++x)
                        dst[x] = (in[x] >> 2 & 0xff) << 16 | (in[x] >> 12 & 0xff) << 8 | (in[x] >> 22 & 0xff);
                    break;
                case BG24: // bytes R G B
                    for (int x = 0; x < f.w; ++x)
                        dst[x] = row[x * 3] << 16 | row[x * 3 + 1] << 8 | row[x * 3 + 2];
                    break;
                case RG24: // bytes B G R
                    for (int x = 0; x < f.w; ++x)
                        dst[x] = row[x * 3 + 2] << 16 | row[x * 3 + 1] << 8 | row[x * 3];
                    break;
                default: fail("unsupported pixel format " + std::to_string(f.format));
            }
        }
        return out;
    }

    // Frames arrive in the panel's own orientation. Apply the wl_output transform to get what is on screen.
    Image orient(Image in, int transform) {
        if (transform == 0)
            return in;
        const int  rot = transform & 3;
        const bool flip = transform & 4;
        Image      out(rot & 1 ? in.h : in.w, rot & 1 ? in.w : in.h);
        for (int y = 0; y < out.h; ++y)
            for (int x = 0; x < out.w; ++x) {
                int sx = x, sy = y;
                if (rot == 1)
                    sx = y, sy = in.h - 1 - x;
                else if (rot == 2)
                    sx = in.w - 1 - x, sy = in.h - 1 - y;
                else if (rot == 3)
                    sx = in.w - 1 - y, sy = x;
                if (flip)
                    sx = in.w - 1 - sx;
                out.px[(size_t)y * out.w + x] = in.px[(size_t)sy * in.w + sx];
            }
        return out;
    }
}

Image Wayland::captureOutput(const std::string& monitor, bool cursor) {
    auto& o = output(monitor);
    Frame f{shm, &m_outputBuf};
    f.sc = zwlr_screencopy_manager_v1_capture_output(screencopy, cursor, o.output);
    zwlr_screencopy_frame_v1_add_listener(f.sc, &SC_LISTENER, &f);
    wait(*this, f);
    if (f.failed)
        fail("screen capture failed");
    return orient(convert(f), o.transform);
}

Image Wayland::captureWindow(uint32_t handle, const std::string& monitor, bool cursor) {
    if (!toplevel)
        fail("window capture needs Hyprland (hyprland-toplevel-export)");
    auto& o = output(monitor);
    Frame f{shm, &m_windowBuf};
    f.te = hyprland_toplevel_export_manager_v1_capture_toplevel(toplevel, cursor, handle);
    hyprland_toplevel_export_frame_v1_add_listener(f.te, &TE_LISTENER, &f);
    // Hyprland 0.42 sends a window frame only when the monitor commits, and copying a window does not
    // damage it. A 1x1 screencopy damages the monitor, so a still screen cannot stall the capture.
    Frame kick{shm, &m_kickBuf};
    kick.sc = zwlr_screencopy_manager_v1_capture_output_region(screencopy, 0, o.output, 0, 0, 1, 1);
    zwlr_screencopy_frame_v1_add_listener(kick.sc, &SC_LISTENER, &kick);
    wait(*this, f, &kick);
    if (f.failed)
        fail("window capture failed, was the window closed or hidden?");
    return orient(convert(f), o.transform);
}
