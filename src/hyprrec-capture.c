/* hyprrec-capture: record the screen with wlr-screencopy and encode through an ffmpeg pipe. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-screencopy-client-protocol.h"

#define FOURCC(a,b,c,d) ((uint32_t)(a)|((uint32_t)(b)<<8)|((uint32_t)(c)<<16)|((uint32_t)(d)<<24))
#define MAX_OUTPUTS 16

struct output { struct wl_output *wl; char name[64]; };
static struct output outputs[MAX_OUTPUTS];
static int n_outputs;
static struct wl_display *display;
static struct wl_shm *shm;
static struct zwlr_screencopy_manager_v1 *manager;
static uint32_t manager_ver;
static volatile sig_atomic_t stop;

static struct {
    uint32_t format, w, h, stride;   /* requested by the compositor */
    struct wl_buffer *buf;
    uint8_t *data;
    uint32_t bw, bh, bstride, bfmt;  /* buffer already created */
    int y_invert, done, failed;
} fr;

static void on_signal(int s) { (void)s; stop = 1; }
static void die(const char *msg) { fprintf(stderr, "hyprrec: %s\n", msg); exit(1); }

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- wl_output ---- */
static void o_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                       int32_t sub, const char *mk, const char *md, int32_t tr) {}
static void o_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {}
static void o_done(void *d, struct wl_output *o) {}
static void o_scale(void *d, struct wl_output *o, int32_t s) {}
static void o_name(void *d, struct wl_output *o, const char *name) {
    struct output *out = d;
    snprintf(out->name, sizeof out->name, "%s", name);
}
static void o_desc(void *d, struct wl_output *o, const char *s) {}
static const struct wl_output_listener output_listener = {
    o_geometry, o_mode, o_done, o_scale, o_name, o_desc };

/* ---- registry ---- */
static void reg_global(void *d, struct wl_registry *r, uint32_t id, const char *iface, uint32_t ver) {
    if (!strcmp(iface, wl_shm_interface.name)) {
        shm = wl_registry_bind(r, id, &wl_shm_interface, 1);
    } else if (!strcmp(iface, wl_output_interface.name) && n_outputs < MAX_OUTPUTS) {
        struct output *out = &outputs[n_outputs++];
        out->wl = wl_registry_bind(r, id, &wl_output_interface, ver < 4 ? ver : 4);
        wl_output_add_listener(out->wl, &output_listener, out);
    } else if (!strcmp(iface, zwlr_screencopy_manager_v1_interface.name)) {
        manager_ver = ver < 3 ? ver : 3;
        manager = wl_registry_bind(r, id, &zwlr_screencopy_manager_v1_interface, manager_ver);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t id) {}
static const struct wl_registry_listener registry_listener = { reg_global, reg_remove };

/* ---- frame ---- */
static void do_copy(struct zwlr_screencopy_frame_v1 *f) {
    if (fr.buf && (fr.bw != fr.w || fr.bh != fr.h || fr.bstride != fr.stride || fr.bfmt != fr.format)) {
        fprintf(stderr, "hyprrec: screen size or format changed, recording stopped\n");
        fr.failed = 1;
        return;
    }
    if (!fr.buf) {
        size_t size = (size_t)fr.stride * fr.h;
        int fd = memfd_create("hyprrec", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, size) < 0) die("cannot create shared memory");
        fr.data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (fr.data == MAP_FAILED) die("mmap failed");
        struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
        fr.buf = wl_shm_pool_create_buffer(pool, 0, fr.w, fr.h, fr.stride, fr.format);
        wl_shm_pool_destroy(pool);
        close(fd);
        fr.bw = fr.w; fr.bh = fr.h; fr.bstride = fr.stride; fr.bfmt = fr.format;
    }
    zwlr_screencopy_frame_v1_copy(f, fr.buf);
}
static void f_buffer(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t fmt,
                     uint32_t w, uint32_t h, uint32_t stride) {
    fr.format = fmt; fr.w = w; fr.h = h; fr.stride = stride;
    if (manager_ver < 3) do_copy(f);
}
static void f_flags(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t flags) {
    fr.y_invert = flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT;
}
static void f_ready(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns) { fr.done = 1; }
static void f_failed(void *d, struct zwlr_screencopy_frame_v1 *f) { fr.failed = 1; }
static void f_damage(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {}
static void f_dmabuf(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t fmt, uint32_t w, uint32_t h) {}
static void f_buffer_done(void *d, struct zwlr_screencopy_frame_v1 *f) { do_copy(f); }
static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
    f_buffer, f_flags, f_ready, f_failed, f_damage, f_dmabuf, f_buffer_done };

/* Wait with a timeout so stop signals are handled on a static screen. */
static int pump(void) {
    while (wl_display_prepare_read(display) != 0)
        if (wl_display_dispatch_pending(display) < 0) return -1;
    wl_display_flush(display);
    struct pollfd p = { wl_display_get_fd(display), POLLIN, 0 };
    if (!fr.done && !fr.failed && poll(&p, 1, 100) > 0) {
        if (wl_display_read_events(display) < 0) return -1;
    } else {
        wl_display_cancel_read(display);
    }
    return wl_display_dispatch_pending(display) < 0 ? -1 : 0;
}

static const char *pix_fmt(uint32_t f, int *bpp) {
    *bpp = 4;
    if (f == WL_SHM_FORMAT_ARGB8888 || f == WL_SHM_FORMAT_XRGB8888) return "bgr0";
    if (f == FOURCC('X','B','2','4') || f == FOURCC('A','B','2','4')) return "rgb0";
    if (f == FOURCC('X','R','3','0') || f == FOURCC('A','R','3','0')) return "x2rgb10le";
    if (f == FOURCC('X','B','3','0') || f == FOURCC('A','B','3','0')) return "x2bgr10le";
    *bpp = 3;
    if (f == FOURCC('B','G','2','4')) return "rgb24";
    if (f == FOURCC('R','G','2','4')) return "bgr24";
    return NULL;
}

static pid_t start_ffmpeg(int *wfd, const char *pix, int fps, const char *afmt, const char *adev,
                          char **extra, int n_extra, const char *file) {
    char size[32], rate[16];
    snprintf(size, sizeof size, "%ux%u", fr.w, fr.h);
    snprintf(rate, sizeof rate, "%d", fps);
    const char **a = calloc(48 + n_extra, sizeof *a);
    int n = 0;
#define A(s) (a[n++] = (s))
    A("ffmpeg"); A("-hide_banner"); A("-loglevel"); A("warning"); A("-nostdin"); A("-n");
    A("-thread_queue_size"); A("64");
    A("-f"); A("rawvideo"); A("-pix_fmt"); A(pix); A("-video_size"); A(size);
    A("-framerate"); A(rate); A("-i"); A("pipe:0");
    if (adev) { A("-thread_queue_size"); A("1024"); A("-f"); A(afmt); A("-i"); A(adev); }
    for (int i = 0; i < n_extra; i++) A(extra[i]);
    if (adev) { A("-c:a"); A("aac"); A("-b:a"); A("128k"); A("-shortest"); }
    A(file);
    A(NULL);

    int p[2];
    if (pipe(p) < 0) die("pipe failed");
    pid_t pid = fork();
    if (pid < 0) die("fork failed");
    if (pid == 0) {
        setpgid(0, 0); /* the parent handles Ctrl+C and ffmpeg ends on EOF */
        dup2(p[0], 0);
        close(p[0]); close(p[1]);
        execvp("ffmpeg", (char *const *)a);
        perror("hyprrec: cannot run ffmpeg");
        _exit(127);
    }
    close(p[0]);
    *wfd = p[1];
    free(a);
    return pid;
}

static int write_all(int fd, const uint8_t *b, size_t len) {
    while (len) {
        ssize_t w = write(fd, b, len);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        b += w; len -= w;
    }
    return 0;
}

static void usage(void) {
    fprintf(stderr,
        "usage: hyprrec-capture [options] FILE [-- ffmpeg encoder arguments]\n"
        "  -o NAME   output/monitor (e.g. eDP-1)\n"
        "  -g X,Y,W,H  region, relative to the monitor (logical coordinates)\n"
        "  -r FPS    frame rate (default 30)\n"
        "  -t SECS   stop automatically\n"
        "  -a DEV    audio source      -A FMT  audio format (default pulse)\n"
        "  -1        capture a single frame\n"
        "  -C        hide the cursor\n");
    exit(2);
}

int main(int argc, char **argv) {
    const char *oname = NULL, *geom = NULL, *adev = NULL, *afmt = "pulse";
    int fps = 30, cursor = 1, single = 0, c, gx = 0, gy = 0, gw = 0, gh = 0;
    double limit = 0;
    while ((c = getopt(argc, argv, "+o:g:r:t:a:A:C1h")) != -1) {
        switch (c) {
        case 'o': oname = optarg; break;
        case 'g': geom = optarg; break;
        case 'r': fps = atoi(optarg); break;
        case 't': limit = atof(optarg); break;
        case 'a': adev = optarg; break;
        case 'A': afmt = optarg; break;
        case 'C': cursor = 0; break;
        case '1': single = 1; break;
        default: usage();
        }
    }
    if (optind >= argc || fps < 1 || fps > 240) usage();
    const char *file = argv[optind++];
    if (optind < argc && !strcmp(argv[optind], "--")) optind++;
    if (geom && (sscanf(geom, "%d,%d,%d,%d", &gx, &gy, &gw, &gh) != 4 || gw < 2 || gh < 2))
        die("invalid -g format, use X,Y,W,H");

    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    display = wl_display_connect(NULL);
    if (!display) die("cannot connect to Wayland (check WAYLAND_DISPLAY)");
    struct wl_registry *reg = wl_display_get_registry(display);
    wl_registry_add_listener(reg, &registry_listener, NULL);
    wl_display_roundtrip(display);
    wl_display_roundtrip(display); /* output names */
    if (!shm || !manager) die("compositor does not support wlr-screencopy");
    if (!n_outputs) die("no monitor found");

    struct output *out = &outputs[0];
    if (oname) {
        out = NULL;
        for (int i = 0; i < n_outputs; i++)
            if (!strcmp(outputs[i].name, oname)) out = &outputs[i];
        if (!out) die("monitor not found (see: hyprctl monitors)");
    }

    pid_t ff = 0;
    int wfd = -1, rc = 0, bpp = 4;
    uint8_t *packed = NULL;
    size_t row = 0, frame_size = 0;
    long long written = 0;
    double start = 0;

    while (!stop) {
        fr.done = fr.failed = 0;
        struct zwlr_screencopy_frame_v1 *f = geom
            ? zwlr_screencopy_manager_v1_capture_output_region(manager, cursor, out->wl, gx, gy, gw, gh)
            : zwlr_screencopy_manager_v1_capture_output(manager, cursor, out->wl);
        zwlr_screencopy_frame_v1_add_listener(f, &frame_listener, NULL);
        while (!fr.done && !fr.failed && !stop)
            if (pump() < 0) { fprintf(stderr, "hyprrec: Wayland connection lost\n"); fr.failed = 1; }
        zwlr_screencopy_frame_v1_destroy(f);
        if (fr.failed) { rc = 1; break; }
        if (!fr.done) break;

        double t = now();
        if (!ff) {
            const char *pix = pix_fmt(fr.format, &bpp);
            if (!pix) { fprintf(stderr, "hyprrec: pixel format 0x%08x is not supported\n", fr.format); rc = 1; break; }
            row = (size_t)fr.w * bpp;
            frame_size = row * fr.h;
            packed = malloc(frame_size);
            if (!packed) die("out of memory");
            ff = start_ffmpeg(&wfd, pix, fps, afmt, adev, argv + optind, argc - optind, file);
            start = t;
            fprintf(stderr, "hyprrec: recording %ux%u @%d fps -> %s (Ctrl+C to stop)\n",
                    fr.w, fr.h, fps, file);
        }
        /* drop stride padding and flip the image if needed */
        for (uint32_t y = 0; y < fr.h; y++) {
            uint32_t src = fr.y_invert ? fr.h - 1 - y : y;
            memcpy(packed + y * row, fr.data + (size_t)src * fr.stride, row);
        }
        /* constant frame rate: repeat frames when capture lags */
        long long due = (long long)((t - start) * fps) + 1;
        while (written < due && !stop) {
            if (write_all(wfd, packed, frame_size) < 0) { rc = 1; stop = 1; break; }
            written++;
        }
        if (single || (limit > 0 && t - start >= limit)) break;

        double wait = start + (double)written / fps - now();
        if (wait > 0 && !stop) {
            struct timespec ts = { (time_t)wait, (long)((wait - (time_t)wait) * 1e9) };
            nanosleep(&ts, NULL);
        }
    }

    if (ff) {
        /* static screen at the end: match the duration to real time */
        long long due = (long long)((now() - start) * fps);
        if (limit > 0 && due > (long long)(limit * fps)) due = (long long)(limit * fps);
        while (!rc && written < due && write_all(wfd, packed, frame_size) == 0) written++;
        close(wfd);
        int st = 0, forced = 0;
        pid_t got = 0;
        if (adev) { /* with audio, ffmpeg can be slow to close the file, so allow 1 second */
            const struct timespec tick = { 0, 50000000 };
            for (int i = 0; i < 20 && (got = waitpid(ff, &st, WNOHANG)) == 0; i++) nanosleep(&tick, NULL);
            if (got == 0) { kill(ff, SIGINT); forced = 1; } /* SIGINT still finalizes the file */
        }
        while (got != ff && (got = waitpid(ff, &st, 0)) < 0 && errno == EINTR) {}
        if (!WIFEXITED(st) || (WEXITSTATUS(st) != 0 && !(forced && WEXITSTATUS(st) == 255))) { fprintf(stderr, "hyprrec: ffmpeg failed\n"); rc = 1; }
        else if (!rc) fprintf(stderr, "hyprrec: saved %s\n", file);
    } else if (!rc) {
        fprintf(stderr, "hyprrec: no frames were recorded\n");
        rc = 1;
    }
    wl_display_disconnect(display);
    return rc;
}
