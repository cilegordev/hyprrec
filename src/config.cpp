#include "config.hpp"
#include "common.hpp"
#include <cstdio>
#include <filesystem>
#include <hyprlang.hpp>

std::string Config::defaultPath() {
    return envOr("XDG_CONFIG_HOME", envOr("HOME", ".") + "/.config") + "/hypr/hyprcapture.conf";
}

Config Config::load(const std::string& path) {
    Config     c;
    const auto home   = envOr("HOME", ".");
    c.screenshotDir   = envOr("XDG_PICTURES_DIR", home + "/Pictures");
    c.videoDir        = envOr("XDG_VIDEOS_DIR", home + "/Videos");
    if (!std::filesystem::exists(path))
        return c;

    Hyprlang::SConfigOptions opts;
    opts.throwAllErrors = true;
    Hyprlang::CConfig cfg(path.c_str(), opts);

    auto addI = [&](const char* n, int64_t v) { cfg.addConfigValue(n, Hyprlang::INT{v}); };
    auto addS = [&](const char* n, const std::string& v) { cfg.addConfigValue(n, Hyprlang::STRING{v.c_str()}); };
    addS("general:screenshot_dir", "");
    addS("general:video_dir", "");
    addS("general:encoder", c.encoder);
    addS("general:font", c.font);
    addI("general:fps", c.fps);
    addI("general:rounding", c.rounding);
    addI("general:notify", 1);
    addI("general:follow_accent", 1);
    const std::pair<const char*, uint32_t*> colors[] = {{"color:glass", &c.glass},   {"color:foreground", &c.foreground},
                                                        {"color:muted", &c.muted},   {"color:accent", &c.accent},
                                                        {"color:urgent", &c.urgent}, {"color:on_accent", &c.onAccent}};
    for (auto& [name, ptr] : colors)
        addI(name, *ptr);

    cfg.commence();
    if (const auto result = cfg.parse(); result.error)
        fprintf(stderr, "hyprcapture: config error:\n%s\n", result.getError());

    auto getI = [&](const char* n) { return std::any_cast<Hyprlang::INT>(cfg.getConfigValue(n)); };
    auto getS = [&](const char* n) { return std::string(std::any_cast<Hyprlang::STRING>(cfg.getConfigValue(n))); };
    auto dir  = [&](const char* n, std::string& out) {
        std::string v = getS(n);
        if (v.starts_with("~/"))
            v = home + v.substr(1);
        if (!v.empty())
            out = v;
    };
    dir("general:screenshot_dir", c.screenshotDir);
    dir("general:video_dir", c.videoDir);
    c.encoder      = getS("general:encoder");
    c.font         = getS("general:font");
    c.fps          = std::clamp<int64_t>(getI("general:fps"), 1, 240);
    c.rounding     = std::clamp<int64_t>(getI("general:rounding"), -1, 100);
    c.notify       = getI("general:notify");
    c.followAccent = getI("general:follow_accent");
    for (auto& [name, ptr] : colors)
        *ptr = (uint32_t)getI(name);
    return c;
}
