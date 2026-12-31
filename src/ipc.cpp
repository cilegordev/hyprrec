#include "ipc.hpp"
#include <cmath>
#include <json/json.h>
#include <memory>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static Json::Value parseJson(const std::string& s) {
    Json::Value                             v;
    Json::CharReaderBuilder                 b;
    std::string                             err;
    const std::unique_ptr<Json::CharReader> r(b.newCharReader());
    if (!r->parse(s.data(), s.data() + s.size(), &v, &err))
        return Json::Value();
    return v;
}

Ipc::Ipc() {
    const auto sig = envOr("HYPRLAND_INSTANCE_SIGNATURE", "");
    if (sig.empty())
        fail("HYPRLAND_INSTANCE_SIGNATURE is not set, run this from inside Hyprland");
    m_socket = runtimeDir() + "/hypr/" + sig + "/.socket.sock";
}

std::string Ipc::request(const std::string& cmd) const {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (m_socket.size() >= sizeof(addr.sun_path))
        fail("Hyprland socket path is too long");
    memcpy(addr.sun_path, m_socket.c_str(), m_socket.size());
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
        if (fd >= 0)
            close(fd);
        fail("cannot connect to " + m_socket);
    }
    timeval tv{1, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    std::string reply;
    if (write(fd, cmd.data(), cmd.size()) == (ssize_t)cmd.size()) {
        char    buf[8192];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0)
            reply.append(buf, n);
    }
    close(fd);
    return reply;
}

std::vector<MonitorInfo> Ipc::monitors() const {
    std::vector<MonitorInfo> out;
    for (auto& m : parseJson(request("j/monitors"))) {
        MonitorInfo i;
        i.name  = m["name"].asString();
        i.x     = m["x"].asInt();
        i.y     = m["y"].asInt();
        i.scale = m["scale"].asDouble() > 0 ? m["scale"].asDouble() : 1;
        int w = m["width"].asInt(), h = m["height"].asInt();
        if (m["transform"].asInt() % 2)
            std::swap(w, h);
        i.w         = (int)std::lround(w / i.scale);
        i.h         = (int)std::lround(h / i.scale);
        i.workspace = m["activeWorkspace"]["id"].asInt();
        i.special   = m["specialWorkspace"]["id"].asInt();
        i.focused   = m["focused"].asBool();
        out.push_back(i);
    }
    if (out.empty())
        fail("Hyprland reported no monitors");
    return out;
}

static WindowInfo toWindow(const Json::Value& c) {
    WindowInfo w;
    // Hyprland identifies a window by the lower 32 bits of its address.
    w.handle     = (uint32_t)strtoull(c["address"].asString().c_str(), nullptr, 16);
    w.box        = {c["at"][0].asInt(), c["at"][1].asInt(), c["size"][0].asInt(), c["size"][1].asInt()};
    w.workspace  = c["workspace"]["id"].asInt();
    w.focusOrder = c["focusHistoryID"].asInt();
    w.floating   = c["floating"].asBool();
    w.fullscreen = c["fullscreen"].asBool();
    w.title      = c["title"].asString();
    return w;
}

std::vector<WindowInfo> Ipc::visibleWindows() const {
    const auto              mons = monitors();
    std::vector<WindowInfo> out;
    for (auto& c : parseJson(request("j/clients"))) {
        if (!c["mapped"].asBool() || c["hidden"].asBool())
            continue;
        const auto w = toWindow(c);
        for (auto& m : mons)
            if (w.workspace == m.workspace || (m.special && w.workspace == m.special)) {
                out.push_back(w);
                break;
            }
    }
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) {
        const bool sa = a.workspace < 0, sb = b.workspace < 0; // special workspaces are drawn on top
        if (sa != sb)
            return sa;
        if (a.fullscreen != b.fullscreen)
            return a.fullscreen;
        if (a.floating != b.floating)
            return a.floating;
        return a.focusOrder < b.focusOrder;
    });
    return out;
}

bool Ipc::activeWindow(WindowInfo& out) const {
    const auto v = parseJson(request("j/activewindow"));
    if (!v.isObject() || !v.isMember("address"))
        return false;
    out = toWindow(v);
    return out.handle != 0;
}

bool Ipc::style(uint32_t& accent, int& rounding) const {
    bool found = false;
    if (const auto v = parseJson(request("j/getoption decoration:rounding")); v.isObject())
        rounding = v["int"].asInt();
    // Format: "ff33ccff ee00ff99 45deg"
    if (const auto v = parseJson(request("j/getoption general:col.active_border")); v.isObject()) {
        const auto s = v["custom"].asString();
        if (!s.empty()) {
            accent = (uint32_t)strtoul(s.c_str(), nullptr, 16) | 0xff000000;
            found  = true;
        }
    }
    return found;
}
