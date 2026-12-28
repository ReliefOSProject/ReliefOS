#include "window.h"
#include <algorithm>
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--session-environment"))
        return rs::session_environment();
    if (argc == 2 && !strcmp(argv[1], "--session-scale"))
        return rs::session_scale();
    if (argc == 2 && !strcmp(argv[1], "--apply-session"))
        return rs::apply_session();
    if (argc != 1) {
        fputs("Usage: reliefsettings\n", stderr);
        return 2;
    }
    reliefos_fltk::init("reliefsettings");
#if FL_API_VERSION >= 10400
    // Keep the settings window accessible if the selected scale exceeds the
    // available desktop. This changes only the settings process on that screen.
    for (int screen = 0; screen < Fl::screen_count(); ++screen) {
        int x, y, width, height;
        Fl::screen_work_area(x, y, width, height, screen);
        float scale = Fl::screen_scale(screen);
        float fit = std::min(width / 900.0f, height / 630.0f);
        if (fit < 1.0f && scale > 1.0f)
            Fl::screen_scale(screen, std::max(1.0f, scale * fit));
    }
#endif
    rs::App app;
    app.show();
    return Fl::run();
}
