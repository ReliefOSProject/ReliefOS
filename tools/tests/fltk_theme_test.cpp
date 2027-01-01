// SPDX-License-Identifier: Apache-2.0
#include "fltk_support.h"
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Counter.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Image_Surface.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Round_Button.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Tree.H>
#include <FL/Fl_Value_Slider.H>
#include <array>
#include <cstdio>
#include <cstring>

static bool check_rendering()
{
    constexpr unsigned char background[] = {255, 0, 255};
    Fl_Image_Surface surface(48, 48);
    Fl_Surface_Device::push_current(&surface);
    for (int box = FL_UP_BOX; box < FL_FREE_BOXTYPE; ++box) {
        for (int size : {0, 1, 2, 3, 8, 23}) {
            fl_color(fl_rgb_color(background[0], background[1], background[2]));
            fl_rectf(0, 0, 48, 48);
            fl_draw_box(static_cast<Fl_Boxtype>(box), 8, 8, size, size, FL_BACKGROUND_COLOR);
            unsigned char *pixels = fl_read_image(nullptr, 0, 0, 48, 48);
            bool valid = pixels != nullptr;
            for (int y = 0; pixels && y < 48; ++y) {
                for (int x = 0; x < 48; ++x) {
                    if (x >= 8 && y >= 8 && x < 8 + size && y < 8 + size) continue;
                    if (memcmp(pixels + (y * 48 + x) * 3, background, 3)) valid = false;
                }
            }
            delete[] pixels;
            if (!valid) {
                fprintf(stderr, "theme drawing escaped bounds: box=%d size=%d\n", box, size);
                Fl_Surface_Device::pop_current();
                return false;
            }
        }
    }
    Fl_Surface_Device::pop_current();
    return true;
}

static int check_theme(int argc, char **argv)
{
    std::array<Fl_Box_Draw_F *, FL_FREE_BOXTYPE> drawing{};
    for (int box = FL_UP_BOX; box < FL_FREE_BOXTYPE; ++box)
        drawing[box] = Fl::get_boxtype(static_cast<Fl_Boxtype>(box));
    Fl_Double_Window window(640, 420, "Theme test");
    window.end();
    reliefos_fltk::show(window, argc, argv);
    for (int box = FL_UP_BOX; box < FL_FREE_BOXTYPE; ++box) {
        if (Fl::get_boxtype(static_cast<Fl_Boxtype>(box)) != drawing[box]) {
            fprintf(stderr, "theme reset by window.show: box=%d\n", box);
            return 1;
        }
    }
    if (Fl::get_boxtype(FL_UP_BOX) != reliefos_fltk::tigervnc_theme_detail::draw_raised_box ||
        Fl::get_boxtype(FL_BORDER_BOX) != reliefos_fltk::tigervnc_theme_detail::draw_border_box ||
        Fl::get_color(FL_BACKGROUND2_COLOR) != fl_rgb_color(255, 255, 255) ||
        !check_rendering()) return 1;
    printf("PASS modern theme: %d box types, tiny rendering bounds, show(argc, argv)\n",
           int(FL_FREE_BOXTYPE) - int(FL_UP_BOX));
    return 0;
}

static void open_dialog(Fl_Widget *, void *)
{
    fl_choice("The shared theme also applies to dialogs.\n中文与日本語の表示", "Cancel", "Continue", nullptr);
}

static int gallery()
{
    Fl_Double_Window window(920, 620, "ReliefOS widget theme");
    Fl_Tabs tabs(20, 18, 880, 522);
    Fl_Group controls(20, 52, 880, 488, "Controls");
    auto *input = new Fl_Input(160, 82, 320, 32, "Name");
    input->value("ReliefOS · 中文 · 日本語");
    auto *choice = new Fl_Choice(160, 132, 320, 32, "Connection");
    choice->add("Automatic|Ethernet|Wi-Fi");
    choice->value(0);
    auto *check = new Fl_Check_Button(160, 182, 320, 28, "Connect automatically");
    check->value(1);
    auto *radio = new Fl_Round_Button(160, 222, 320, 28, "Use system settings");
    radio->type(FL_RADIO_BUTTON);
    radio->value(1);
    auto *disabled = new Fl_Check_Button(160, 262, 320, 28, "Unavailable option");
    disabled->value(1);
    disabled->deactivate();
    auto *spinner = new Fl_Spinner(640, 82, 160, 32, "Copies");
    spinner->range(1, 99);
    spinner->value(3);
    auto *counter = new Fl_Counter(640, 132, 160, 32, "");
    counter->value(12);
    auto *slider = new Fl_Value_Slider(160, 320, 640, 32, "Volume");
    slider->type(FL_HOR_NICE_SLIDER);
    slider->bounds(0, 100);
    slider->value(65);
    auto *progress = new Fl_Progress(160, 382, 640, 24, "65%");
    progress->selection_color(FL_SELECTION_COLOR);
    progress->value(65);
    auto *normal = new Fl_Button(160, 452, 144, 34, "Dialog…");
    normal->callback(open_dialog);
    normal->tooltip("Shared buttons and dialogs");
    auto *inactive = new Fl_Button(322, 452, 144, 34, "Unavailable");
    inactive->deactivate();
    controls.end();
    Fl_Group content(20, 52, 880, 488, "Lists and text");
    auto *tree = new Fl_Tree(40, 82, 270, 432);
    tree->add("Devices/Network/Ethernet");
    tree->add("Devices/Network/Wi-Fi");
    tree->add("Devices/Input/Touchpad");
    auto *browser = new Fl_Hold_Browser(330, 82, 270, 432);
    browser->add("Documents");
    browser->add("Pictures");
    browser->add("Downloads");
    browser->value(2);
    Fl_Text_Buffer text;
    text.text("Modern shared controls\n\nReadable text and selection.\n中文与日本語。\n");
    auto *display = new Fl_Text_Display(620, 82, 260, 432);
    display->buffer(text);
    content.end();
    tabs.end();
    auto *close = new Fl_Return_Button(756, 566, 144, 34, "Close");
    close->callback([](Fl_Widget *, void *data) { static_cast<Fl_Window *>(data)->hide(); }, &window);
    window.end();
    reliefos_fltk::style(&window);
    window.show();
    const int result = Fl::run();
    display->buffer(nullptr);
    return result;
}

int main(int argc, char **argv)
{
    reliefos_fltk::init("fileman");
    if (argc == 2 && !strcmp(argv[1], "--gallery")) return gallery();
    return check_theme(argc, argv);
}
