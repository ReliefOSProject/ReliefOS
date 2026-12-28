/* SPDX-License-Identifier: Apache-2.0 */
#include "../fltk_support.h"
#include <FL/Fl_Double_Window.H>
#include <FL/x.H>
#include <cmath>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <glib.h>
#include <poll.h>
#include <unistd.h>

namespace {
double monotonic_seconds()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

class Fireworks : public Fl_Double_Window {
    static constexpr double Duration = 10.0;
    const double start_ = monotonic_seconds();

    static void tick(void *data)
    {
        auto &window = *static_cast<Fireworks *>(data);
        if (monotonic_seconds() - window.start_ >= Duration) {
            window.hide();
            return;
        }
        window.redraw();
        Fl::repeat_timeout(1.0 / 30, tick, data);
    }

    void draw() override
    {
        static constexpr unsigned char palette[][3] = {
            {108, 198, 255}, {255, 209, 105}, {250, 125, 178}, {139, 244, 202}, {188, 157, 255}
        };
        const double time = monotonic_seconds() - start_;
        const double scale = std::fmin(w() / 900.0, h() / 580.0);
        fl_color(fl_rgb_color(9, 16, 36));
        fl_rectf(0, 0, w(), h());
        // Each rocket follows a short ascent before its sparks spread and fall.
        for (unsigned burst = 0; burst < 14; ++burst) {
            const double x = w() * (0.16 + ((burst * 37 + 17) % 79) / 113.0);
            const double y = h() * (0.18 + ((burst * 17 + 9) % 31) / 105.0);
            const double age = time - 0.42 - burst * 0.50;
            if (age < -.40 || age > 2.75) continue;
            const auto &rgb = palette[burst % 5];
            if (age < 0) {
                const double tail = y + (-age / .40) * (h() - y);
                fl_color(fl_rgb_color(rgb[0], rgb[1], rgb[2]));
                fl_line(static_cast<int>(x), static_cast<int>(tail),
                        static_cast<int>(x), static_cast<int>(tail + 19 * scale));
                continue;
            }
            for (unsigned spark = 0; spark < 42; ++spark) {
                const double theta = spark * 2.399963 + burst * .71;
                const double speed = (44 + (spark * 19 + burst * 11) % 108) * scale;
                const double fade = std::fmax(0.0, 1.0 - age / (2.08 + (spark % 7) * .11));
                if (fade <= 0) continue;
                double px = x, py = y;
                for (int i = 7; i >= 0; --i) {
                    const double t = std::fmax(0.0, age - i * .023);
                    px = x + std::cos(theta) * speed * t / (1 + .33 * t);
                    py = y + std::sin(theta) * speed * t / (1 + .33 * t) + 19 * scale * t * t;
                    const double light = fade * (8 - i) / 8;
                    fl_color(fl_rgb_color(9 + light * (rgb[0] - 9), 16 + light * (rgb[1] - 16),
                                          36 + light * (rgb[2] - 36)));
                    const int radius = i ? 1 : std::fmax(1.0, 2.3 * scale);
                    fl_pie(static_cast<int>(px) - radius, static_cast<int>(py) - radius,
                           2 * radius + 1, 2 * radius + 1, 0, 360);
                }
            }
        }
        if (time > .6) {
            const double fade = std::fmin(1.0, std::fmin((time - .6) * 2, (Duration - time) * 3));
            fl_font(FL_HELVETICA_BOLD, std::fmax(20.0, 42 * scale));
            fl_color(fl_rgb_color(9 + fade * 230, 16 + fade * 230, 36 + fade * 219));
            fl_draw(T("Happy New Year!"), 0, h() * .69, w(), h() * .16, FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
        }
    }

  public:
    Fireworks() : Fl_Double_Window(800, 600, T("Happy New Year!"))
    {
        end();
        fullscreen();
        Fl::add_timeout(0, tick, this);
    }
    ~Fireworks() override { Fl::remove_timeout(tick, this); }
    int handle(int event) override
    {
        if (event == FL_KEYDOWN && Fl::event_key() == FL_Escape) {
            hide();
            return 1;
        }
        return Fl_Double_Window::handle(event);
    }
};

// The exclusive marker also covers simultaneous desktop logins in one account.
bool mark_year(int year)
{
    const char *base = getenv("XDG_STATE_HOME");
    if (!base || *base != '/') base = g_get_user_state_dir();
    if (!base || *base != '/') return true;
    gchar *directory = g_build_filename(base, "reliefos", nullptr);
    gchar *path = g_strdup_printf("%s/fireworks-%d", directory, year);
    int fd = -1, error = 0;
    if (g_mkdir_with_parents(directory, 0700) == 0) {
        fd = open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_CREAT | O_EXCL, 0600);
        error = fd < 0 ? errno : 0;
        if (fd >= 0) close(fd);
    } else {
        error = errno;
    }
    g_free(path);
    g_free(directory);
    if (error && error != EEXIST)
        fprintf(stderr, "[reliefhello] could not record the annual animation (%d)\n", error);
    return error != EEXIST;
}
} // namespace

int preview_fireworks()
{
    if (!getenv("DISPLAY") || !*getenv("DISPLAY")) return 0;
    reliefos_fltk::init("reliefhello");
    Fireworks animation;
    animation.show();
    return Fl::run();
}

int watch_new_year()
{
    if (!getenv("DISPLAY") || !*getenv("DISPLAY")) return 0;
    Display *connection = XOpenDisplay(nullptr);
    if (!connection) return 0;
    pollfd display{ConnectionNumber(connection), 0, 0};
    int checked_year = -1;
    // The connection hangs up as soon as Xorg stops the graphical session.
    for (;;) {
        time_t now = time(nullptr);
        tm local{};
        if (localtime_r(&now, &local) && local.tm_mon == 0 && local.tm_mday == 1 &&
            local.tm_year != checked_year) {
            checked_year = local.tm_year;
            if (mark_year(local.tm_year + 1900)) preview_fireworks();
        }
        int result = poll(&display, 1, 15000);
        if (result > 0 || (result < 0 && errno != EINTR)) return 0;
    }
}
