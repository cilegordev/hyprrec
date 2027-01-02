#include "record.hpp"
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <mutex>
#include <poll.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

static std::string statePath() {
    return runtimeDir() + "/hyprcapture.state";
}

bool readState(RecState& s) {
    std::ifstream f(statePath());
    return (bool)(f >> s.pid >> s.total >> s.since) && s.pid > 1 && kill(s.pid, 0) == 0;
}

static void writeState(long total, long since) {
    const std::string tmp = statePath() + ".tmp";
    std::ofstream(tmp) << getpid() << ' ' << total << ' ' << since << '\n';
    rename(tmp.c_str(), statePath().c_str());
}

static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static std::string ffmpegEncoders() {
    FILE* p = popen("ffmpeg -hide_banner -encoders 2>/dev/null", "r");
    if (!p)
        fail("cannot run ffmpeg");
    std::string out;
    char        buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof(buf), p)) > 0;)
        out.append(buf, n);
    pclose(p);
    if (out.empty())
        fail("ffmpeg is required for recording and was not found");
    return out;
}

static std::vector<std::string> codecArgs(std::string enc) {
    if (enc == "auto") {
        const auto list = ffmpegEncoders();
        auto       has  = [&](const char* n) { return list.find(std::string(" ") + n + " ") != std::string::npos; };
        enc             = has("libx264") ? "x264" : has("libopenh264") ? "openh264" : has("libvpx-vp9") ? "vp9" : "mpeg4";
    }
    const std::string yuv = "format=yuv420p";
    if (enc == "x264")
        return {"-vf", yuv, "-c:v", "libx264", "-preset", "veryfast", "-crf", "26"};
    if (enc == "openh264")
        return {"-vf", yuv, "-c:v", "libopenh264", "-b:v", "5M"};
    if (enc == "vp9")
        return {"-vf", yuv, "-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-row-mt", "1", "-crf", "34", "-b:v", "0"};
    if (enc == "mpeg4")
        return {"-vf", yuv, "-c:v", "mpeg4", "-q:v", "5"};
    if (enc == "vaapi")
        return {"-vaapi_device", "/dev/dri/renderD128", "-vf", "format=nv12,hwupload", "-c:v", "h264_vaapi", "-qp", "26"};
    fail("unknown encoder: " + enc);
}

// Write to a non-blocking fd, giving up when quit is set.
static bool writeAudio(int fd, const char* p, size_t len, const std::atomic<bool>& quit) {
    while (len && !quit) {
        const ssize_t n = write(fd, p, len);
        if (n > 0) {
            p += n, len -= n;
        } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
            return false;
        } else {
            pollfd pfd{fd, POLLOUT, 0};
            poll(&pfd, 1, 50);
        }
    }
    return true;
}

namespace {
    constexpr int    RATE  = 48000;
    constexpr size_t CHUNK = 1920; // 20 ms of interleaved stereo

    // Records from PulseAudio or pipewire-pulse itself, so ffmpeg does not need libpulse.
    // The audio track follows the recording clock and missing sound becomes silence,
    // so a source that starts late or stalls cannot shift or shorten the track.
    class Audio {
      public:
        void open(const char* device) {
            const pa_sample_spec spec{PA_SAMPLE_S16LE, RATE, 2};
            const pa_buffer_attr attr{(uint32_t)-1, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, CHUNK * 2};
            int                  err = 0;
            auto* pa = pa_simple_new(nullptr, "hyprcapture", PA_STREAM_RECORD, device, "recording", &spec, nullptr, &attr, &err);
            if (!pa)
                fail(std::string("cannot record audio: ") + pa_strerror(err));
            m_sources.push_back(std::make_unique<Source>());
            m_sources.back()->pa = pa;
        }
        void start(int writeFd) {
            m_fd = writeFd;
            fcntl(m_fd, F_SETFL, O_NONBLOCK);
            m_since = now();
            for (auto& s : m_sources)
                s->thread = std::thread([this, src = s.get()] { read(*src); });
            m_writer = std::thread([this] { write(); });
        }
        void setPaused(bool paused) {
            const std::lock_guard lock(m_mutex);
            if (paused)
                m_done += now() - m_since;
            else
                m_since = now();
            m_paused = paused;
        }
        // Writes the track up to `seconds`, then closes the pipe. Call join() afterwards.
        void finish(double seconds) {
            m_end = (long long)(seconds * RATE) * 2;
        }
        void join() {
            if (m_writer.joinable())
                m_writer.join();
        }
        ~Audio() {
            m_quit = true;
            join();
            for (auto& s : m_sources) {
                if (s->thread.joinable())
                    s->thread.join();
                pa_simple_free(s->pa);
            }
        }

      private:
        struct Source {
            pa_simple*          pa = nullptr;
            std::thread         thread;
            std::deque<int16_t> queue; // guarded by m_mutex
        };

        void read(Source& s) {
            std::vector<int16_t> in(CHUNK);
            while (!m_quit && pa_simple_read(s.pa, in.data(), in.size() * 2, nullptr) >= 0) {
                const std::lock_guard lock(m_mutex);
                if (m_paused)
                    continue;
                s.queue.insert(s.queue.end(), in.begin(), in.end());
                while (s.queue.size() > RATE) // half a second at most, so delay cannot build up
                    s.queue.pop_front();
            }
        }
        void write() {
            std::vector<int16_t> mix(CHUNK);
            long long            sent = 0; // samples
            while (!m_quit) {
                const long long end = m_end;
                long long       due;
                {
                    const std::lock_guard lock(m_mutex);
                    const double          t = m_done + (m_paused ? 0 : now() - m_since);
                    // Stay 100 ms behind the clock so captured sound has time to arrive.
                    due = end >= 0 ? end : (long long)((t - 0.1) * RATE) * 2;
                    if (sent + (long long)CHUNK <= due) {
                        std::fill(mix.begin(), mix.end(), 0);
                        for (auto& s : m_sources)
                            for (size_t i = 0; i < CHUNK && !s->queue.empty(); ++i) {
                                mix[i] = (int16_t)std::clamp(mix[i] + s->queue.front(), -32768, 32767);
                                s->queue.pop_front();
                            }
                    }
                }
                if (sent + (long long)CHUNK <= due) {
                    if (!writeAudio(m_fd, (const char*)mix.data(), CHUNK * 2, m_quit))
                        break;
                    sent += CHUNK;
                } else if (end >= 0)
                    break;
                else
                    poll(nullptr, 0, 10);
            }
            close(m_fd);
            m_quit = true; // stops the readers
        }

        std::vector<std::unique_ptr<Source>> m_sources;
        std::thread                          m_writer;
        std::mutex                           m_mutex;
        std::atomic<bool>                    m_quit{false};
        std::atomic<long long>               m_end{-1};
        double                               m_since = 0, m_done = 0;
        bool                                 m_paused = false;
        int                                  m_fd     = -1;
    };
}

static pid_t startFfmpeg(const RecordOptions& o, const std::vector<std::string>& codec, int w, int h, int& videoFd, int& audioFd) {
    const bool               audio = o.system || o.mic;
    std::vector<std::string> a     = {"ffmpeg", "-hide_banner", "-loglevel", "warning", "-nostdin", "-n",
                                      "-thread_queue_size", "64", "-probesize", "32", "-analyzeduration", "0", "-f", "rawvideo", "-pix_fmt", "bgr0",
                                      "-video_size", std::to_string(w) + "x" + std::to_string(h),
                                      "-framerate", std::to_string(o.fps), "-i", "pipe:0"};
    if (audio)
        a.insert(a.end(), {"-thread_queue_size", "1024", "-probesize", "32", "-analyzeduration", "0", "-f", "s16le", "-ar", "48000", "-ac", "2", "-i", "pipe:3"});
    a.insert(a.end(), codec.begin(), codec.end());
    if (audio)
        a.insert(a.end(), {"-c:a", "aac", "-b:a", "160k"});
    a.insert(a.end(), {"-movflags", "+faststart", o.file});

    int v[2], au[2] = {-1, -1};
    if (pipe2(v, O_CLOEXEC) < 0 || (audio && pipe2(au, O_CLOEXEC) < 0))
        fail("pipe failed");
    std::vector<char*> argv;
    for (auto& s : a)
        argv.push_back(s.data());
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0)
        fail("fork failed");
    if (pid == 0) {
        setpgid(0, 0); // Ctrl+C reaches only hyprcapture, ffmpeg ends at end of input
        // Move both ends above 3 first so that one dup2 cannot overwrite the other.
        const int in = fcntl(v[0], F_DUPFD, 10), snd = audio ? fcntl(au[0], F_DUPFD, 10) : -1;
        dup2(in, 0);
        close(in);
        if (audio) {
            dup2(snd, 3);
            close(snd);
        }
        execvp("ffmpeg", argv.data());
        perror("hyprcapture: cannot run ffmpeg");
        _exit(127);
    }
    close(v[0]);
    videoFd = v[1];
    if (audio) {
        close(au[0]);
        audioFd = au[1];
    }
    return pid;
}

std::string record(const RecordOptions& opt, const std::function<Image()>& grab) {
    const auto codec = codecArgs(opt.encoder);
    Audio      audio;
    if (opt.system)
        audio.open("@DEFAULT_MONITOR@");
    if (opt.mic)
        audio.open(nullptr);

    Image frame = grab();
    // The video size is fixed at the start and must be even for yuv420p.
    Image canvas(std::max(2, frame.w & ~1), std::max(2, frame.h & ~1));

    int         video = -1, sound = -1;
    const pid_t ff = startFfmpeg(opt, codec, canvas.w, canvas.h, video, sound);
    if (sound >= 0)
        audio.start(sound);

    bool        paused = false, broken = false;
    double      since = now(), done = 0; // done = seconds recorded before the last pause
    long        total = 0;
    long long   written = 0;
    std::string warning;
    writeState(0, ::time(nullptr));

    auto elapsed = [&] { return done + (paused ? 0 : now() - since); };
    auto emit    = [&] { // constant frame rate, frames are repeated when capture lags
        const double    end = opt.limit > 0 ? std::min(elapsed(), opt.limit) : elapsed();
        const long long due = (long long)(end * opt.fps) + 1;
        const size_t    len = canvas.px.size() * 4;
        while (written < due && !broken) {
            const char* p = (const char*)canvas.px.data();
            for (size_t left = len; left;) {
                const ssize_t n = write(video, p, left);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0) {
                    broken = true;
                    break;
                }
                p += n, left -= n;
            }
            ++written;
        }
    };

    canvas.blit(frame, 0, 0);
    emit();
    while (!gStop && !broken && !(opt.limit > 0 && elapsed() >= opt.limit)) {
        if (gPauseToggle) {
            gPauseToggle = 0;
            if (!paused) {
                done += now() - since;
                total  = (long)done;
                paused = true;
                writeState(total, 0);
            } else {
                since  = now();
                paused = false;
                writeState(total, ::time(nullptr));
            }
            audio.setPaused(paused);
        }
        if (paused) {
            poll(nullptr, 0, 100);
            continue;
        }
        const double wait = (double)written / opt.fps - elapsed();
        if (wait > 0) {
            poll(nullptr, 0, (int)std::ceil(std::min(wait, 0.1) * 1000));
            continue;
        }
        try {
            // A resized window or a changed mode is cut or padded to the first size.
            canvas.blit(grab(), 0, 0);
        } catch (const std::exception& e) {
            warning = e.what();
            break;
        }
        emit();
    }

    const bool hasAudio = opt.system || opt.mic;
    if (hasAudio)
        audio.finish((double)written / opt.fps);
    close(video);
    audio.join();
    int st = 0;
    while (waitpid(ff, &st, 0) < 0 && errno == EINTR) {}
    unlink(statePath().c_str());
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
        fail("ffmpeg failed");
    return warning;
}
