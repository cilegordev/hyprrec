#include "ui.hpp"
#include "glass.hpp"
#include "record.hpp"
#include "viewporter-client-protocol.h"
#define namespace namespace_ // a C++ keyword used as an argument name
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#include <cmath>
#include <functional>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>
#include <unistd.h>
#include <wayland-cursor.h>

namespace {
    // A layer surface drawn with cairo at the monitor's physical resolution.
    struct Surface {
        Wayland&               wl;
        std::string            monitor;
        double                 scale;
        wl_surface*            surface  = nullptr;
        zwlr_layer_surface_v1* layer    = nullptr;
        wp_viewport*           viewport = nullptr;
        wl_callback*           frame    = nullptr;
        ShmBuffer              buffers[2];
        int                    w = 0, h = 0; // logical
        bool                   dirty = false, closed = false;
        std::function<void(cairo_t*, int, int)> draw;

        // width = 0 covers the whole monitor
        Surface(Wayland& wl_, const MonitorInfo& m, const char* ns, int width, int height) : wl(wl_), monitor(m.name), scale(m.scale) {
            surface  = wl_compositor_create_surface(wl.compositor);
            viewport = wp_viewporter_get_viewport(wl.viewporter, surface);
            layer    = zwlr_layer_shell_v1_get_layer_surface(wl.layerShell, surface, wl.output(m.name).output,
                                                             ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, ns);
            static const zwlr_layer_surface_v1_listener LISTENER = {
                .configure =
                    [](void* d, zwlr_layer_surface_v1* l, uint32_t serial, uint32_t cw, uint32_t ch) {
                        auto& s = *(Surface*)d;
                        zwlr_layer_surface_v1_ack_configure(l, serial);
                        s.w = cw, s.h = ch, s.dirty = true;
                    },
                .closed = [](void* d, zwlr_layer_surface_v1*) { ((Surface*)d)->closed = true; },
            };
            zwlr_layer_surface_v1_add_listener(layer, &LISTENER, this);
            if (!width)
                zwlr_layer_surface_v1_set_anchor(layer, 15);
            zwlr_layer_surface_v1_set_size(layer, width, height);
            zwlr_layer_surface_v1_set_exclusive_zone(layer, -1);
            zwlr_layer_surface_v1_set_keyboard_interactivity(layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
            wl_surface_commit(surface);
        }
        Surface(const Surface&) = delete;
        ~Surface() {
            if (frame)
                wl_callback_destroy(frame);
            wp_viewport_destroy(viewport);
            zwlr_layer_surface_v1_destroy(layer);
            wl_surface_destroy(surface);
        }

        void render() {
            if (!dirty || frame || w <= 0 || h <= 0)
                return;
            const int pw = (int)std::lround(w * scale), ph = (int)std::lround(h * scale);
            ShmBuffer* b = nullptr;
            for (auto& c : buffers)
                if (!c.busy) {
                    b = &c;
                    break;
                }
            if (!b)
                return;
            if (!b->buffer || b->w != pw || b->h != ph) {
                b->create(wl.shm, pw, ph, pw * 4, WL_SHM_FORMAT_ARGB8888);
                static const wl_buffer_listener RELEASE = {.release = [](void* d, wl_buffer*) { ((ShmBuffer*)d)->busy = false; }};
                wl_buffer_add_listener(b->buffer, &RELEASE, b);
            }
            auto* img = cairo_image_surface_create_for_data((unsigned char*)b->data, CAIRO_FORMAT_ARGB32, pw, ph, pw * 4);
            auto* cr  = cairo_create(img);
            cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
            cairo_paint(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
            cairo_scale(cr, (double)pw / w, (double)ph / h);
            draw(cr, w, h);
            cairo_destroy(cr);
            cairo_surface_destroy(img);

            static const wl_callback_listener DONE = {.done = [](void* d, wl_callback* cb, uint32_t) {
                ((Surface*)d)->frame = nullptr;
                wl_callback_destroy(cb);
            }};
            frame = wl_surface_frame(surface);
            wl_callback_add_listener(frame, &DONE, this);
            wp_viewport_set_destination(viewport, w, h);
            wl_surface_attach(surface, b->buffer, 0, 0);
            wl_surface_damage_buffer(surface, 0, 0, pw, ph);
            wl_surface_commit(surface);
            b->busy = true;
            dirty   = false;
        }
    };

    struct Input {
        Wayland&         wl;
        wl_pointer*      pointer  = nullptr;
        wl_keyboard*     keyboard = nullptr;
        wl_cursor_theme* theme    = nullptr;
        wl_surface*      cursor   = nullptr;
        const char*      shape;
        wl_surface*      focus = nullptr;
        double           x = 0, y = 0;

        std::function<void()>         motion, press, release, cancel, confirm;

        Input(Wayland& wl_, const char* shape_) : wl(wl_), shape(shape_) {
            if (!wl.seat || !(wl.seatCaps & WL_SEAT_CAPABILITY_POINTER))
                fail("no pointer on the input seat");
            const int size = atoi(envOr("XCURSOR_SIZE", "24").c_str());
            theme          = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size > 0 ? size : 24, wl.shm);
            cursor         = wl_compositor_create_surface(wl.compositor);
            pointer        = wl_seat_get_pointer(wl.seat);
            if (wl.seatCaps & WL_SEAT_CAPABILITY_KEYBOARD)
                keyboard = wl_seat_get_keyboard(wl.seat);
            static const wl_pointer_listener POINTER = {
                .enter =
                    [](void* d, wl_pointer* p, uint32_t serial, wl_surface* s, wl_fixed_t x, wl_fixed_t y) {
                        auto& in = *(Input*)d;
                        in.focus = s;
                        in.x = wl_fixed_to_double(x), in.y = wl_fixed_to_double(y);
                        wl_cursor* c = in.theme ? wl_cursor_theme_get_cursor(in.theme, in.shape) : nullptr;
                        if (!c && in.theme)
                            c = wl_cursor_theme_get_cursor(in.theme, "left_ptr");
                        if (c) {
                            auto* img = c->images[0];
                            wl_pointer_set_cursor(p, serial, in.cursor, img->hotspot_x, img->hotspot_y);
                            wl_surface_attach(in.cursor, wl_cursor_image_get_buffer(img), 0, 0);
                            wl_surface_damage(in.cursor, 0, 0, img->width, img->height);
                            wl_surface_commit(in.cursor);
                        }
                        in.motion();
                    },
                .leave = [](void*, wl_pointer*, uint32_t, wl_surface*) {},
                .motion =
                    [](void* d, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
                        auto& in = *(Input*)d;
                        in.x = wl_fixed_to_double(x), in.y = wl_fixed_to_double(y);
                        in.motion();
                    },
                .button =
                    [](void* d, wl_pointer*, uint32_t, uint32_t, uint32_t button, uint32_t state) {
                        auto& in = *(Input*)d;
                        if (button == BTN_RIGHT && state)
                            in.cancel();
                        else if (button == BTN_LEFT)
                            state ? in.press() : in.release();
                    },
                .axis = [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {},
            };
            static const wl_keyboard_listener KEYBOARD = {
                .keymap = [](void*, wl_keyboard*, uint32_t, int32_t fd, uint32_t) { close(fd); },
                .enter  = [](void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {},
                .leave  = [](void*, wl_keyboard*, uint32_t, wl_surface*) {},
                .key =
                    [](void* d, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
                        auto& in = *(Input*)d;
                        if (state && key == KEY_ESC)
                            in.cancel();
                        else if (state && (key == KEY_ENTER || key == KEY_KPENTER))
                            in.confirm();
                    },
                .modifiers   = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {},
                .repeat_info = [](void*, wl_keyboard*, int32_t, int32_t) {},
            };
            wl_pointer_add_listener(pointer, &POINTER, this);
            if (keyboard)
                wl_keyboard_add_listener(keyboard, &KEYBOARD, this);
        }
        Input(const Input&) = delete;
        ~Input() {
            wl_pointer_destroy(pointer);
            if (keyboard)
                wl_keyboard_destroy(keyboard);
            wl_surface_destroy(cursor);
            if (theme)
                wl_cursor_theme_destroy(theme);
        }
    };

    void color(cairo_t* cr, uint32_t c) {
        cairo_set_source_rgba(cr, (c >> 16 & 0xff) / 255.0, (c >> 8 & 0xff) / 255.0, (c & 0xff) / 255.0, (c >> 24) / 255.0);
    }

    // Text centered vertically on cy. align: 0 = left of x, 0.5 = centered, 1 = ends at x.
    void text(cairo_t* cr, const std::string& font, const std::string& s, double x, double cy, uint32_t c, double align = 0) {
        auto* layout = pango_cairo_create_layout(cr);
        auto* desc   = pango_font_description_from_string(font.c_str());
        pango_layout_set_font_description(layout, desc);
        pango_layout_set_text(layout, s.c_str(), -1);
        int w, h;
        pango_layout_get_pixel_size(layout, &w, &h);
        color(cr, c);
        cairo_move_to(cr, x - w * align, cy - h / 2.0);
        pango_cairo_show_layout(cr, layout);
        pango_font_description_free(desc);
        g_object_unref(layout);
    }

    bool inside(const Rect& r, double x, double y) {
        return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
    }
}

std::optional<Selection> pick(Wayland& wl, const Config& cfg, const std::vector<MonitorInfo>& monitors,
                              const std::vector<WindowInfo>& windows, bool windowOnly, const std::map<std::string, Image>* frozen) {
    std::vector<std::unique_ptr<Surface>> surfaces;
    Input                                 in(wl, windowOnly ? "left_ptr" : "crosshair");
    std::optional<Selection>              result;
    bool                                  finished = false, dragging = false;
    double                                sx = 0, sy = 0;
    Surface*                              active = nullptr;
    Selection                             current; // what is highlighted now

    auto monitorOf = [&](const Surface& s) -> const MonitorInfo& {
        for (auto& m : monitors)
            if (m.name == s.monitor)
                return m;
        return monitors.front();
    };
    auto update = [&] {
        Surface* under = nullptr;
        for (auto& s : surfaces)
            if (s->surface == in.focus)
                under = s.get();
        if (!under)
            return;
        if (active && active != under)
            active->dirty = true;
        active = under;
        const auto& m = monitorOf(*active);
        current       = {active->monitor, {}, 0};
        if (dragging && !windowOnly && (std::abs(in.x - sx) > 4 || std::abs(in.y - sy) > 4)) {
            const int x0 = std::clamp((int)std::min(sx, in.x), 0, active->w), x1 = std::clamp((int)std::ceil(std::max(sx, in.x)), 0, active->w);
            const int y0 = std::clamp((int)std::min(sy, in.y), 0, active->h), y1 = std::clamp((int)std::ceil(std::max(sy, in.y)), 0, active->h);
            current.rect = {x0, y0, x1 - x0, y1 - y0};
        } else
            for (auto& w : windows) {
                const Rect local{w.box.x - m.x, w.box.y - m.y, w.box.w, w.box.h};
                if ((w.workspace == m.workspace || (m.special && w.workspace == m.special)) && inside(local, in.x, in.y)) {
                    const int x0 = std::max(0, local.x), y0 = std::max(0, local.y);
                    current.rect   = {x0, y0, std::min(active->w, local.x + local.w) - x0, std::min(active->h, local.y + local.h) - y0};
                    current.window = w.handle;
                    break;
                }
            }
        active->dirty = true;
    };
    auto accept = [&] {
        if (active && current.rect.w >= 2 && current.rect.h >= 2)
            result = current, finished = true;
    };
    in.motion  = update;
    in.press   = [&] { update(), sx = in.x, sy = in.y, dragging = true; };
    in.release = [&] {
        if (!dragging)
            return;
        update();
        dragging = false;
        accept();
    };
    in.cancel  = [&] { finished = true; };
    in.confirm = [&] { // Enter takes the whole monitor under the pointer
        if (active && !windowOnly)
            result = Selection{active->monitor, {0, 0, active->w, active->h}, 0}, finished = true;
    };

    for (auto& m : monitors) {
        auto&      s     = *surfaces.emplace_back(std::make_unique<Surface>(wl, m, "hyprrec-select", 0, 0));
        const Image* bg  = nullptr;
        if (frozen)
            if (auto it = frozen->find(m.name); it != frozen->end())
                bg = &it->second;
        s.draw = [&, bg, self = &s](cairo_t* cr, int w, int h) {
            if (bg) {
                auto* img = cairo_image_surface_create_for_data((unsigned char*)bg->px.data(), CAIRO_FORMAT_RGB24, bg->w, bg->h, bg->w * 4);
                cairo_save(cr);
                cairo_scale(cr, (double)w / bg->w, (double)h / bg->h);
                cairo_set_source_surface(cr, img, 0, 0);
                cairo_paint(cr);
                cairo_restore(cr);
                cairo_surface_destroy(img);
            }
            const Rect r = self == active ? current.rect : Rect{};
            cairo_rectangle(cr, 0, 0, w, h);
            if (r.w > 0)
                cairo_rectangle(cr, r.x, r.y, r.w, r.h);
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
            color(cr, 0x80000000);
            cairo_fill(cr);
            if (r.w > 0) {
                cairo_rectangle(cr, r.x - 1, r.y - 1, r.w + 2, r.h + 2);
                color(cr, cfg.accent);
                cairo_set_line_width(cr, 2);
                cairo_stroke(cr);
                text(cr, cfg.font, std::to_string(r.w) + " x " + std::to_string(r.h), r.x + 6, r.y > 24 ? r.y - 12 : r.y + 14, 0xffffffff);
            }
            const char* help = windowOnly ? "Click a window.  Esc cancels." : "Drag a region or click a window.  Enter: full screen.  Esc cancels.";
            paintGlass(cr, w / 2.0 - 240, h - 64, 480, 32, 16, 0xd0101722);
            text(cr, cfg.font, help, w / 2.0, h - 48, cfg.foreground, 0.5);
        };
    }

    while (!finished && !gStop) {
        for (auto& s : surfaces) {
            if (s->closed)
                finished = true;
            s->render();
        }
        wl.pump(100);
    }
    surfaces.clear();
    active = nullptr; // events may still arrive during the roundtrip
    wl_display_roundtrip(wl.display);
    return result;
}

bool panel(Wayland& wl, const Config& cfg, const MonitorInfo& monitor, PanelChoice& c) {
    constexpr int W = 340, H = 368;
    struct Hit {
        Rect                  r;
        std::function<void()> run;
    };
    std::vector<Hit> hits;
    bool             finished = false, capture = false;
    RecState         rec;
    bool             recording = readState(rec);

    Surface s(wl, monitor, "hyprrec", W, H);
    Input   in(wl, "left_ptr");

    s.draw = [&](cairo_t* cr, int w, int h) {
        hits.clear();
        const double radius = cfg.rounding >= 0 ? cfg.rounding : 12;
        paintGlass(cr, 0, 0, w, h, radius, 0xd0000000 | (cfg.glass & 0xffffff));

        auto button = [&](Rect r, const std::string& label, bool on, std::function<void()> run, uint32_t fill = 0) {
            glassPath(cr, r.x, r.y, r.w, r.h, std::min(radius, r.h / 2.0));
            color(cr, on ? (fill ? fill : cfg.accent) : 0x20ffffff);
            cairo_fill(cr);
            text(cr, cfg.font, label, r.x + r.w / 2.0, r.y + r.h / 2.0, on ? cfg.onAccent : cfg.foreground, 0.5);
            hits.push_back({r, std::move(run)});
        };
        auto label = [&](const char* t, int y) { text(cr, cfg.font, t, 16, y + 15, cfg.muted); };

        text(cr, cfg.font, "HyprRec", 16, 25, cfg.foreground);
        button({W - 42, 12, 28, 26}, "✕", false, [&] { finished = true; });
        button({16, 48, 150, 32}, "Screenshot", c.tab == 0, [&] { c.tab = 0; });
        button({174, 48, 150, 32}, "Screen Record", c.tab == 1, [&] { c.tab = 1; });

        if (c.tab == 1 && recording) {
            const long secs = rec.total + (rec.since ? time(nullptr) - rec.since : 0);
            char       t[48];
            snprintf(t, sizeof(t), "%s  %02ld:%02ld", rec.since ? "REC" : "PAUSED", secs / 60, secs % 60);
            text(cr, cfg.font, t, W / 2.0, 150, cfg.foreground, 0.5);
            button({16, 190, 150, 40}, rec.since ? "Pause" : "Resume", false, [&] { kill(rec.pid, SIGUSR1); });
            button({174, 190, 150, 40}, "Stop", true, [&] { kill(rec.pid, SIGTERM), finished = true; }, cfg.urgent);
            return;
        }

        label("Area", 92);
        const char* areas[] = {"Screen", "Region", "Window"};
        for (int i = 0; i < 3; ++i)
            button({94 + i * 78, 92, 74, 30}, areas[i], c.area == i, [&, i] { c.area = i; });

        label("Delay", 130);
        button({94, 130, 40, 30}, "−", false, [&] { c.delay = std::max(0, c.delay - 1); });
        text(cr, cfg.font, std::to_string(c.delay) + " s", 172, 145, cfg.foreground, 0.5);
        button({210, 130, 40, 30}, "+", false, [&] { c.delay = std::min(60, c.delay + 1); });

        bool& cursor = c.tab == 0 ? c.shotCursor : c.recCursor;
        label("Cursor", 168);
        button({94, 168, 74, 30}, cursor ? "Shown" : "Hidden", cursor, [&] { cursor = !cursor; });

        if (c.tab == 1) {
            label("Audio", 206);
            button({94, 206, 113, 30}, "System", c.system, [&] { c.system = !c.system; });
            button({211, 206, 113, 30}, "Microphone", c.mic, [&] { c.mic = !c.mic; });
            label("FPS", 244);
            const int rates[] = {15, 30, 60};
            for (int i = 0; i < 3; ++i)
                button({94 + i * 78, 244, 74, 30}, std::to_string(rates[i]), c.fps == rates[i], [&, v = rates[i]] { c.fps = v; });
        }

        std::string dir  = c.tab == 0 ? cfg.screenshotDir : cfg.videoDir;
        if (const auto home = envOr("HOME", ""); !home.empty() && dir.starts_with(home))
            dir = "~" + dir.substr(home.size());
        text(cr, cfg.font, "Saves to " + dir, W / 2.0, 296, cfg.muted, 0.5);
        button({16, 314, W - 32, 40}, c.tab == 0 ? "Take Screenshot" : "Start Recording", true, [&] { capture = finished = true; });
    };

    in.motion  = [] {};
    in.release = [] {};
    in.press   = [&] {
        for (auto& h : hits)
            if (inside(h.r, in.x, in.y)) {
                h.run();
                s.dirty = true;
                return;
            }
    };
    in.cancel  = [&] { finished = true; };
    in.confirm = [&] {
        if (!(c.tab == 1 && recording))
            capture = finished = true;
    };

    long shown = 0;
    while (!finished && !s.closed && !gStop) {
        recording = readState(rec);
        const long tick = recording ? time(nullptr) * 2 + (rec.since != 0) : 0;
        if (tick != shown)
            shown = tick, s.dirty = true;
        s.render();
        wl.pump(100);
    }
    return capture && !gStop;
}
