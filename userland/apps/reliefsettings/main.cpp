#include "window.h"
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--session-environment"))
        return rs::session_environment();
    if (argc == 2 && !strcmp(argv[1], "--apply-session"))
        return rs::apply_session();
    if (argc != 1) {
        fputs("Usage: reliefsettings\n", stderr);
        return 2;
    }
    reliefos_fltk::init("reliefsettings");
    rs::App app;
    app.show();
    return Fl::run();
}
