#include "config.hpp"
#include "ipc.hpp"
#include "record.hpp"
#include "ui.hpp"
#include "wayland.hpp"
#include <cairo/cairo.h>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <getopt.h>
#include <sys/file.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

volatile sig_atomic_t gStop = 0, gPauseToggle = 0;

static const char* USAGE = "usage: hyprcapture [shot|start|toggle|stop|pause|status] [options]\n"
                           "  without arguments the panel opens\n"
                           "  -r            drag a region (or click a window in it)\n"
                           "  -W            click a window to capture\n"
                           "  -w            capture the active window\n"
                           "  -g \"X,Y WxH\"  capture a region in global logical coordinates\n"
                           "  -m NAME       monitor (default: focused)\n"
                           "  -s            record system audio\n"
                           "  -i            record the microphone\n"
                           "  -f FPS        frame rate\n"
                           "  -e ENC        auto | x264 | openh264 | vp9 | mpeg4 | vaapi\n"
                           "  -o FILE       output file (.png or .mp4)\n"
                           "  -d SECS       delay before starting\n"
                           "  -t SECS       stop recording automatically\n"
                           "  -C            hide the cursor\n"
                           "  -c FILE       config file\n";

enum class Target { Monitor, Region, PickWindow, ActiveWindow, Geometry };
struct Job {
    bool          shot    = false;
    Target        target  = Target::Monitor;
    Rect          geometry;
    std::string   monitor;
    int           delay  = 0;
    bool          cursor = true;
    RecordOptions rec;
};

// path as shown in notifications: relative to the home directory when the file is inside it
static std::string shortPath(const std::string& path) {
    const auto home = envOr("HOME", "");
    return !home.empty() && path.starts_with(home + "/") ? path.substr(home.size() + 1) : path;
}

static void notify(const Config& cfg, const std::string& body) {
    if (!cfg.notify)
        return;
    sd_bus*         bus = nullptr;
    sd_bus_message* m   = nullptr;
    if (sd_bus_open_user(&bus) >= 0 &&
        sd_bus_message_new_method_call(bus, &m, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                       "org.freedesktop.Notifications", "Notify") >= 0 &&
        sd_bus_message_append(m, "susssasa{sv}i", "hyprcapture", 0u, "hyprcapture", "HyprCapture", body.c_str(), 0, 0, 5000) >= 0) {
        sd_bus_send(bus, m, nullptr);
        sd_bus_flush(bus);
    }
    sd_bus_message_unref(m);
    sd_bus_unref(bus);
}

static int lockPath(std::string& path) {
    path = runtimeDir() + "/hyprcapture.lock";
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        fail("cannot open " + path);
    return fd;
}

// pid of the process that holds the recording lock, or 0
static pid_t recorderPid() {
    std::string path;
    const int   fd = lockPath(path);
    pid_t       pid = 0;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        char buf[32] = {};
        if (pread(fd, buf, sizeof(buf) - 1, 0) > 0)
            pid = atoi(buf);
    }
    close(fd);
    return pid > 1 ? pid : 0;
}

static void takeLock() {
    std::string path;
    const int   fd = lockPath(path); // held until the process exits
    if (flock(fd, LOCK_EX | LOCK_NB) != 0)
        fail("another recording is running");
    const auto pid = std::to_string(getpid());
    if (ftruncate(fd, 0) != 0 || pwrite(fd, pid.c_str(), pid.size(), 0) < 0)
        fail("cannot write " + path);
}

// Sleep that keeps the Wayland connection served and reacts to stop.
static void idle(Wayland& wl, int ms) {
    timespec start, t;
    clock_gettime(CLOCK_MONOTONIC, &start);
    do {
        wl.pump(20);
        clock_gettime(CLOCK_MONOTONIC, &t);
    } while (!gStop && (t.tv_sec - start.tv_sec) * 1000 + (t.tv_nsec - start.tv_nsec) / 1000000 < ms);
}

static std::string outputFile(const Config& cfg, const Job& job) {
    std::string file = job.rec.file;
    if (file.empty()) {
        char         name[64];
        const time_t t = time(nullptr);
        strftime(name, sizeof(name), job.shot ? "Screenshot_%Y-%m-%d_%H-%M-%S.png" : "Record_%Y-%m-%d_%H-%M-%S.mp4", localtime(&t));
        file = (job.shot ? cfg.screenshotDir : cfg.videoDir) + "/" + name;
    }
    if (!job.shot && !file.ends_with(".mp4"))
        fail("video file name must end in .mp4");
    if (const auto dir = std::filesystem::path(file).parent_path(); !dir.empty())
        std::filesystem::create_directories(dir);
    if (std::filesystem::exists(file))
        fail("file already exists: " + file);
    return file;
}

static void savePng(const Image& img, const std::string& file) {
    auto* s = cairo_image_surface_create_for_data((unsigned char*)img.px.data(), CAIRO_FORMAT_RGB24, img.w, img.h, img.w * 4);
    const auto status = cairo_surface_write_to_png(s, file.c_str());
    cairo_surface_destroy(s);
    if (status != CAIRO_STATUS_SUCCESS)
        fail("cannot write " + file + ": " + cairo_status_to_string(status));
}

static const MonitorInfo& findMonitor(const std::vector<MonitorInfo>& mons, const std::string& name) {
    for (auto& m : mons)
        if (name.empty() ? m.focused : m.name == name)
            return m;
    if (name.empty())
        return mons.front();
    fail("monitor not found: " + name);
}

// Logical rectangle to the pixels of a captured monitor image.
static Rect toPixels(const Rect& r, const MonitorInfo& m, const Image& img) {
    const double fx = (double)img.w / m.w, fy = (double)img.h / m.h;
    const int    x0 = std::clamp((int)std::lround(r.x * fx), 0, img.w - 1), y0 = std::clamp((int)std::lround(r.y * fy), 0, img.h - 1);
    const int    x1 = std::clamp((int)std::lround((r.x + r.w) * fx), x0 + 1, img.w);
    const int    y1 = std::clamp((int)std::lround((r.y + r.h) * fy), y0 + 1, img.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

static int run(Wayland& wl, const Ipc& ipc, const Config& cfg, Job job) {
    if (!job.shot)
        takeLock();
    const std::string requested = job.rec.file;
    if (!requested.empty())
        outputFile(cfg, job); // report a bad name before any waiting

    auto        monitors = ipc.monitors();
    std::string monitor  = findMonitor(monitors, job.monitor).name;
    Rect        region; // logical, on that monitor. Empty = whole monitor
    std::map<std::string, Image> frozen;

    const bool picking = job.target == Target::Region || job.target == Target::PickWindow;
    if (picking) {
        const bool freeze = job.shot;
        if (freeze) { // a screenshot shows a still picture to select from
            idle(wl, job.delay * 1000);
            for (auto& m : monitors)
                frozen[m.name] = wl.captureOutput(m.name, job.cursor);
        }
        const auto sel = pick(wl, cfg, monitors, ipc.visibleWindows(), job.target == Target::PickWindow, freeze ? &frozen : nullptr);
        if (!sel)
            return 1; // cancelled
        monitor = sel->monitor;
        region  = sel->rect;
        idle(wl, 150); // let the overlay disappear
    }
    if (!(job.shot && picking)) // a frozen screenshot already waited
        idle(wl, job.delay * 1000);
    if (gStop)
        return 1;

    if (job.target == Target::ActiveWindow) {
        WindowInfo w;
        if (!ipc.activeWindow(w))
            fail("no active window");
        // Cut the window out of the monitor picture. hyprland-toplevel-export is not used because
        // it took Hyprland 0.42 down together with the whole session.
        for (auto& m : monitors)
            if (w.box.x + w.box.w / 2 >= m.x && w.box.x + w.box.w / 2 < m.x + m.w && w.box.y + w.box.h / 2 >= m.y &&
                w.box.y + w.box.h / 2 < m.y + m.h) {
                monitor = m.name;
                region  = {w.box.x - m.x, w.box.y - m.y, w.box.w, w.box.h};
            }
        if (region.w <= 0)
            fail("the active window is outside all monitors");
    } else if (job.target == Target::Geometry) {
        const auto& g = job.geometry;
        monitor.clear();
        for (auto& m : monitors)
            if (g.x >= m.x && g.y >= m.y && g.x < m.x + m.w && g.y < m.y + m.h) {
                monitor = m.name;
                region  = {g.x - m.x, g.y - m.y, g.w, g.h};
            }
        if (monitor.empty())
            fail("region is outside all monitors");
    }

    const MonitorInfo info = findMonitor(monitors, monitor);
    auto grab = [&]() -> Image {
        Image img = wl.captureOutput(monitor, job.cursor);
        return region.w > 0 ? img.crop(toPixels(region, info, img)) : img;
    };

    const std::string file = outputFile(cfg, job);
    if (job.shot) {
        const auto it = frozen.find(monitor);
        savePng(it != frozen.end() ? it->second.crop(toPixels(region, info, it->second)) : grab(), file);
        notify(cfg, "Screenshot saved: " + shortPath(file));
    } else {
        job.rec.file = file;
        const auto warning = record(job.rec, grab);
        const auto shown   = shortPath(file);
        notify(cfg, warning.empty() ? "Recording saved: " + shown : "Recording stopped (" + warning + "), saved: " + shown);
    }
    printf("%s\n", file.c_str());
    return 0;
}

// The panel remembers its choices between runs.
static std::string memoryPath() {
    return envOr("XDG_STATE_HOME", envOr("HOME", ".") + "/.local/state") + "/hyprcapture/panel";
}

static int runPanel(Wayland& wl, const Ipc& ipc, const Config& cfg) {
    PanelChoice c;
    c.fps = cfg.fps;
    {
        std::ifstream f(memoryPath());
        PanelChoice   m = c;
        if (f >> m.tab >> m.area >> m.delay >> m.fps >> m.shotCursor >> m.recCursor >> m.system >> m.mic)
            c = m;
        c.tab = std::clamp(c.tab, 0, 1), c.area = std::clamp(c.area, 0, 2), c.delay = std::clamp(c.delay, 0, 60);
        c.fps = std::clamp(c.fps, 1, 240);
    }
    if (RecState s; readState(s))
        c.tab = 1;
    const auto monitors = ipc.monitors();
    if (!panel(wl, cfg, findMonitor(monitors, ""), c))
        return 0;
    std::filesystem::create_directories(std::filesystem::path(memoryPath()).parent_path());
    std::ofstream(memoryPath()) << c.tab << ' ' << c.area << ' ' << c.delay << ' ' << c.fps << ' ' << c.shotCursor << ' '
                                << c.recCursor << ' ' << c.system << ' ' << c.mic << '\n';
    wl_display_roundtrip(wl.display);
    idle(wl, 300); // the panel must be gone before the capture

    Job job;
    job.shot       = c.tab == 0;
    job.target     = c.area == AREA_REGION ? Target::Region : c.area == AREA_WINDOW ? Target::PickWindow : Target::Monitor;
    job.delay      = c.delay;
    job.cursor     = job.shot ? c.shotCursor : c.recCursor;
    job.rec.fps    = c.fps;
    job.rec.system = c.system;
    job.rec.mic    = c.mic;
    job.rec.encoder = cfg.encoder;
    return run(wl, ipc, cfg, job);
}

int main(int argc, char** argv) {
    std::string cmd;
    if (argc > 1 && argv[1][0] != '-')
        cmd = argv[1], --argc, ++argv;
    else if (argc > 1)
        cmd = "start";
    if (cmd == "record")
        cmd = "start";
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        fputs(USAGE, stdout);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--version")) {
        puts("hyprcapture " VERSION);
        return 0;
    }
    if (!cmd.empty() && cmd != "shot" && cmd != "start" && cmd != "toggle" && cmd != "stop" && cmd != "pause" && cmd != "status") {
        fputs(USAGE, stderr);
        return 2;
    }

    Job         job;
    std::string configPath = Config::defaultPath();
    int         fps = 0;
    std::string encoder;
    for (int o; (o = getopt(argc, argv, "rWwg:m:sif:e:o:d:t:Cc:")) != -1;) {
        switch (o) {
            case 'r': job.target = Target::Region; break;
            case 'W': job.target = Target::PickWindow; break;
            case 'w': job.target = Target::ActiveWindow; break;
            case 'g':
                job.target = Target::Geometry;
                if (auto& g = job.geometry; sscanf(optarg, "%d,%d %dx%d", &g.x, &g.y, &g.w, &g.h) != 4 || g.w < 2 || g.h < 2) {
                    fputs("hyprcapture: region format is \"X,Y WxH\"\n", stderr);
                    return 2;
                }
                break;
            case 'm': job.monitor = optarg; break;
            case 's': job.rec.system = true; break;
            case 'i': job.rec.mic = true; break;
            case 'f': fps = std::clamp(atoi(optarg), 1, 240); break;
            case 'e': encoder = optarg; break;
            case 'o': job.rec.file = optarg; break;
            case 'd': job.delay = std::clamp(atoi(optarg), 0, 3600); break;
            case 't': job.rec.limit = atof(optarg); break;
            case 'C': job.cursor = false; break;
            case 'c': configPath = optarg; break;
            default: fputs(USAGE, stderr); return 2;
        }
    }

    Config cfg;
    try {
        if (cmd == "status") {
            puts(recorderPid() ? "recording" : "not recording");
            return 0;
        }
        if (cmd == "stop" || cmd == "pause" || cmd == "toggle") {
            if (const pid_t pid = recorderPid()) {
                if (cmd == "pause") {
                    if (RecState s; !readState(s))
                        fail("not recording yet");
                }
                kill(pid, cmd == "pause" ? SIGUSR1 : SIGTERM);
                return 0;
            }
            if (cmd != "toggle")
                fail("not recording");
        }

        cfg = Config::load(configPath);
        // Key bindings have no terminal, so keep the messages in a log.
        if (!isatty(2) && !freopen((runtimeDir() + "/hyprcapture.log").c_str(), "a", stderr))
            return 1;

        struct sigaction sa{};
        sa.sa_handler = [](int sig) { sig == SIGUSR1 ? gPauseToggle = 1 : gStop = 1; };
        for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGUSR1})
            sigaction(sig, &sa, nullptr);
        signal(SIGPIPE, SIG_IGN);

        Wayland wl;
        Ipc     ipc;
        {
            uint32_t accent   = 0;
            int rounding = 12;
            if (ipc.style(accent, rounding) && cfg.followAccent)
                cfg.accent = accent;
            if (cfg.rounding < 0)
                cfg.rounding = rounding;
        }
        if (cmd.empty())
            return runPanel(wl, ipc, cfg);
        job.shot        = cmd == "shot";
        job.rec.fps     = fps ? fps : cfg.fps;
        job.rec.encoder = encoder.empty() ? cfg.encoder : encoder;
        return run(wl, ipc, cfg, job);
    } catch (const std::exception& e) {
        fprintf(stderr, "hyprcapture: %s\n", e.what());
        notify(cfg, std::string("Failed: ") + e.what());
        return 1;
    }
}
