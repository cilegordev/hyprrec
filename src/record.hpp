#pragma once
#include "common.hpp"
#include <functional>

struct RecordOptions {
    std::string file, encoder = "auto";
    int         fps   = 30;
    double      limit = 0; // seconds, 0 = none
    bool        system = false, mic = false;
};

// $XDG_RUNTIME_DIR/hyprcapture.state holds "pid seconds since" and is read by hyprstat.
struct RecState {
    long pid = 0, total = 0, since = 0; // since = 0 means paused
};
bool readState(RecState& out);

// Records frames from grab() until SIGTERM, the time limit, or a capture error.
// Returns an empty string on success, or a warning when the file was saved after a capture error.
std::string record(const RecordOptions& opt, const std::function<Image()>& grab);
