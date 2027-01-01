#include "../fltk_support.h"
#include "../fltk_pixels.h"
#include "../shared/project_info.h"
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Box.H>
#include <generated/build_info.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/prctl.h>
#include <sys/utsname.h>
extern "C" {
#include <reliefos/png.h>
#include <reliefos/prctl.h>
}

class Logo : public Fl_Widget {
    uint32_t *pixels_ = nullptr;
    uint32_t width_ = 0, height_ = 0;
    int draw_width_ = 0, draw_height_ = 0;
public:
    Logo(int x, int y, int size) : Fl_Widget(x, y, size, size)
    {
        if (reliefos_png_decode_file(RELIEFOS_PATH_LOGO_PNG, &pixels_, &width_, &height_) == 0 &&
            width_ && height_) {
            draw_width_ = w();
            draw_height_ = (uint64_t)height_ * draw_width_ / width_;
            if (draw_height_ > h()) {
                draw_height_ = h();
                draw_width_ = (uint64_t)width_ * draw_height_ / height_;
            }
        }
    }
    ~Logo() override { reliefos_png_free(pixels_); }
    void draw() override
    {
        fl_color(FL_WHITE);
        fl_rectf(x(), y(), w(), h());
        if (pixels_) {
            reliefos_fltk::draw_pixels(pixels_, width_, height_,
                x() + (w() - draw_width_) / 2, y() + (h() - draw_height_) / 2,
                draw_width_, draw_height_);
        } else {
            fl_font(FL_HELVETICA, 13);
            fl_color(FL_FOREGROUND_COLOR);
            fl_draw(T("Logo unavailable"), x(), y(), w(), h(), FL_ALIGN_CENTER);
        }
    }
};

struct CopyContext {
    const std::string *text;
    Fl_Box *status;
};

static std::string read_os_release_value(const char *key)
{
    FILE *file = fopen("/etc/os-release", "r");
    if (!file) return {};

    const size_t key_length = strlen(key);
    char line[512];
    std::string result;
    while (fgets(line, sizeof(line), file)) {
        if (strncmp(line, key, key_length) || line[key_length] != '=') continue;
        char *value = line + key_length + 1;
        value[strcspn(value, "\r\n")] = 0;
        size_t length = strlen(value);
        if (length >= 2 && (value[0] == '"' || value[0] == '\'') &&
            value[length - 1] == value[0]) {
            value[length - 1] = 0;
            ++value;
        }
        result = value;
        break;
    }
    fclose(file);
    return result;
}

static std::string desktop_session()
{
    FILE *file = fopen("/etc/reliefos/desktop-session", "r");
    if (!file) return T("Unavailable");

    char value[64];
    if (!fgets(value, sizeof(value), file)) {
        fclose(file);
        return T("Unavailable");
    }
    fclose(file);
    value[strcspn(value, "\r\n")] = 0;
    if (!strcmp(value, "icewm")) return "IceWM";
    if (!strcmp(value, "xfce")) return "Xfce";
    return *value ? value : T("Unavailable");
}

static std::string core_package_versions()
{
    FILE *query = popen("/usr/bin/pacman -Q glibc systemd pacman 2>/dev/null", "r");
    if (!query) return T("Unavailable");

    char line[256];
    std::string result;
    while (fgets(line, sizeof(line), query)) {
        char package[64], version[128];
        if (sscanf(line, "%63s %127s", package, version) != 2) continue;
        if (!result.empty()) result += "  |  ";
        result += package;
        result += " ";
        result += version;
    }
    (void)pclose(query);
    return result.empty() ? std::string(T("Unavailable")) : result;
}

static std::string system_details(const std::string &release,
                                 const std::string &kernel,
                                 const std::string &architecture,
                                 const std::string &desktop,
                                 const std::string &components)
{
    std::string text = "ReliefOS ";
    text += release;
    text += "\n";
    text += T("Kernel");
    text += ": ";
    text += kernel;
    text += "\n";
    text += T("Architecture");
    text += ": ";
    text += architecture;
    text += "\n";
    text += T("Desktop session");
    text += ": ";
    text += desktop;
    text += "\n";
    text += T("Build time (UTC)");
    text += ": ";
    text += RELIEFOS_BUILD_TIME;
    text += "\n";
    text += T("Source revision");
    text += ": ";
    text += RELIEFOS_SOURCE_ID;
    text += "\n";
    text += T("Core packages");
    text += ": ";
    text += components;
    return text;
}

static int check_running_kernel()
{
    utsname uts{};
    if (uname(&uts) != 0) {
        perror("osver: uname");
        return 1;
    }
    if (!strcmp(uts.sysname, "ReliefNT") ||
        prctl(RELIEFOS_PR_GET_UNAME_LINUX, 0UL, 0UL, 0UL, 0UL) >= 0)
        return 0;

    fl_message_title(T("ReliefOS kernel notice"));
    fl_alert(T("This session is running on %s %s.\n\n"
               "ReliefOS normally uses ReliefNT. Some hardware or system features may behave differently."),
             uts.sysname, uts.release);
    return 0;
}

int main(int argc, char **argv)
{
    reliefos_fltk::init("osver");
    if (argc == 2 && !strcmp(argv[1], "--check-kernel")) return check_running_kernel();

    std::string release = read_os_release_value("VERSION_ID");
    if (release.empty()) release = RELIEFOS_KERNEL_VERSION;
    if (release.empty()) release = T("Unavailable");

    utsname uts{};
    std::string kernel = T("Unavailable");
    std::string architecture = T("Unavailable");
    if (uname(&uts) == 0) {
        kernel = uts.sysname;
        kernel += " ";
        kernel += uts.release;
        architecture = uts.machine;
    }

    const std::string desktop = desktop_session();
    const std::string components = core_package_versions();
    const std::string build_time = RELIEFOS_BUILD_TIME;
    const std::string source_revision = RELIEFOS_SOURCE_ID;
    const std::string copyright = RELIEFOS_COPYRIGHT;
    const std::string report = system_details(
        release, kernel, architecture, desktop, components);

    Fl_Double_Window window(680, 420, T("About ReliefOS"));
    new Logo(34, 30, 96);

    Fl_Box *title = new Fl_Box(154, 35, 492, 40, "ReliefOS");
    title->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    title->labelfont(FL_HELVETICA_BOLD);
    title->labelsize(25);

    char version_label[128];
    snprintf(version_label, sizeof(version_label), T("Version %s"), release.c_str());
    Fl_Box *version = new Fl_Box(156, 77, 490, 28, version_label);
    version->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    version->labelsize(17);

    Fl_Box *header_rule = new Fl_Box(26, 132, 628, 2);
    header_rule->box(FL_THIN_UP_BOX);

    const char *labels[] = {
        T("Kernel"),
        T("Architecture"),
        T("Desktop session"),
        T("Build time (UTC)"),
        T("Source revision"),
        T("Core packages"),
    };
    const std::string values[] = {
        kernel,
        architecture,
        desktop,
        build_time,
        source_revision,
        components,
    };
    for (int index = 0; index < 6; ++index) {
        const int y = 148 + index * 31;
        Fl_Box *label = new Fl_Box(34, y, 142, 25, labels[index]);
        label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        Fl_Box *value = new Fl_Box(180, y, 464, 25, values[index].c_str());
        value->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        if (index == 5) value->labelsize(13);
    }

    Fl_Box *footer_rule = new Fl_Box(26, 341, 628, 2);
    footer_rule->box(FL_THIN_UP_BOX);

    Fl_Box *copyright_label = new Fl_Box(28, 348, 624, 20, copyright.c_str());
    copyright_label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    copyright_label->labelsize(11);

    Fl_Box *status = new Fl_Box(28, 379, 160, 26);
    status->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    status->labelsize(12);

    static char license[] = "/usr/share/licenses/reliefos-osver/LICENSE";
    auto *project = new Fl_Button(192, 376, 217, 30, T("License and contributors"));
    project->callback(show_project_info, license);
    CopyContext copy_context{&report, status};
    Fl_Button *copy = new Fl_Button(420, 376, 145, 30, T("Copy details"));
    copy->callback([](Fl_Widget *, void *data) {
        auto *context = static_cast<CopyContext *>(data);
        Fl::copy(context->text->c_str(), static_cast<int>(context->text->size()), 1);
        context->status->copy_label(T("System information copied"));
        context->status->redraw();
    }, &copy_context);

    Fl_Button *close = new Fl_Button(576, 376, 76, 30, T("Close"));
    close->callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });

    window.end();
    reliefos_fltk::style(&window);
    window.show();
    printf("[osver.elf] FLTK system information ready release=%s kernel=%s\n",
           release.c_str(), kernel.c_str());
    return Fl::run();
}
