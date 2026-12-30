/*
 * Copyright 2011-2022 Pierre Ossman for Cendio AB
 *
 * Permission is hereby granted, free of charge, to any person obtaining
 * a copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NON-INFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#ifndef RELIEFOS_FLTK_TIGERVNC_THEME_H
#define RELIEFOS_FLTK_TIGERVNC_THEME_H

// Linux appearance adapted from TigerVNC v1.16.2.
// https://github.com/TigerVNC/tigervnc/blob/v1.16.2/vncviewer/fltk/theme.cxx

#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <algorithm>

namespace reliefos_fltk {
namespace tigervnc_theme_detail {

inline Fl_Color light_border(Fl_Color color)
{
    return fl_color_average(FL_BLACK, color, 0.12f);
}

inline Fl_Color dark_border(Fl_Color color)
{
    return fl_color_average(FL_BLACK, color, 0.33f);
}

inline int corner_radius(int width, int height)
{
    return std::min({4, (width - 1) / 2, (height - 1) / 2});
}

inline void draw_frame(int x, int y, int width, int height, Fl_Color color, bool raised)
{
    if (width <= 0 || height <= 0)
        return;

    const Fl_Color light = light_border(color);
    const Fl_Color dark = dark_border(color);
    const int radius = corner_radius(width, height);
    if (radius == 0) {
        Fl::set_box_color(light);
        fl_rect(x, y, width, height);
        return;
    }

    const Fl_Color middle = fl_color_average(light, dark, 0.5f);
    const int diameter = radius * 2;
    const int right = x + width;
    const int bottom = y + height;

    Fl::set_box_color(raised ? light : dark);
    fl_xyline(x + radius, y, right - radius - 1);
    Fl::set_box_color(raised ? light : middle);
    fl_arc(x, y, diameter, diameter, 90, 180);
    fl_arc(right - diameter, y, diameter, diameter, 0, 90);

    Fl::set_box_color(light);
    fl_yxline(x, y + radius, bottom - radius - 1);
    fl_yxline(right - 1, y + radius, bottom - radius - 1);

    Fl::set_box_color(raised ? middle : light);
    fl_arc(x, bottom - diameter, diameter, diameter, 180, 270);
    fl_arc(right - diameter, bottom - diameter, diameter, diameter, 270, 360);
    Fl::set_box_color(raised ? dark : light);
    fl_xyline(x + radius, bottom - 1, right - radius - 1);
}

inline void draw_rounded_fill(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;

    Fl::set_box_color(color);
    const int radius = corner_radius(width, height);
    if (radius == 0) {
        fl_rectf(x, y, width, height);
        return;
    }

    const int diameter = radius * 2;
    const int right = x + width;
    const int bottom = y + height;
    fl_rectf(x + radius, y, width - diameter, height);
    fl_rectf(x, y + radius, width, height - diameter);
    fl_pie(x, y, diameter, diameter, 90, 180);
    fl_pie(right - diameter, y, diameter, diameter, 0, 90);
    fl_pie(x, bottom - diameter, diameter, diameter, 180, 270);
    fl_pie(right - diameter, bottom - diameter, diameter, diameter, 270, 360);
}

inline void draw_raised_frame(int x, int y, int width, int height, Fl_Color color)
{
    draw_frame(x, y, width, height, color, true);
}

inline void draw_recessed_frame(int x, int y, int width, int height, Fl_Color color)
{
    draw_frame(x, y, width, height, color, false);
}

inline void draw_raised_box(int x, int y, int width, int height, Fl_Color color)
{
    draw_rounded_fill(x, y, width, height, fl_color_average(FL_WHITE, color, 0.75f));
    draw_raised_frame(x, y, width, height, color);
}

inline void draw_thin_raised_box(int x, int y, int width, int height, Fl_Color color)
{
    draw_rounded_fill(x, y, width, height, color);
    draw_raised_frame(x, y, width, height, color);
}

inline void draw_recessed_box(int x, int y, int width, int height, Fl_Color color)
{
    draw_rounded_fill(x, y, width, height, color);
    draw_recessed_frame(x, y, width, height, color);
}

inline void draw_round_raised_box(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;

    Fl::set_box_color(color);
    fl_pie(x, y, width, height, 0, 360);
    Fl::set_box_color(light_border(color));
    fl_arc(x, y, width, height, 0, 180);
    Fl::set_box_color(dark_border(color));
    fl_arc(x, y, width, height, 180, 360);
    Fl::set_box_color(fl_color_average(light_border(color), dark_border(color), 0.5f));
    fl_arc(x, y, width, height, 225, 315);
}

inline void draw_round_recessed_box(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;

    Fl::set_box_color(color);
    fl_pie(x, y, width, height, 0, 360);
    Fl::set_box_color(fl_color_average(light_border(color), dark_border(color), 0.5f));
    fl_arc(x, y, width, height, 0, 180);
    Fl::set_box_color(dark_border(color));
    fl_arc(x, y, width, height, 45, 135);
    Fl::set_box_color(light_border(color));
    fl_arc(x, y, width, height, 180, 360);
}

} // namespace tigervnc_theme_detail

// Call after reliefos_fltk::init() and before creating widgets on the UI thread.
// Use Fl_Window::show(). The overload that takes argv reloads the FLTK scheme.
inline void apply_tigervnc_theme()
{
    using namespace tigervnc_theme_detail;

    FL_NORMAL_SIZE = 13;
    Fl::foreground(46, 52, 54);
    Fl::background(246, 245, 244);
    Fl::set_color(FL_SELECTION_COLOR, 53, 132, 228);

    const Fl_Color button_color = fl_color_average(FL_WHITE, FL_BACKGROUND_COLOR, 0.5f);
    Fl::set_color(FL_LIGHT3, light_border(button_color));
    Fl::set_color(FL_DARK3, dark_border(button_color));
    Fl::scheme("gtk+");

    // Match TigerVNC's box and frame assignments using FLTK's standard IDs.
    Fl::set_boxtype(FL_UP_FRAME, draw_raised_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_DOWN_FRAME, draw_raised_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_THIN_UP_FRAME, draw_raised_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_THIN_DOWN_FRAME, draw_recessed_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_UP_BOX, draw_raised_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_DOWN_BOX, draw_recessed_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_THIN_UP_BOX, draw_thin_raised_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_THIN_DOWN_BOX, draw_recessed_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_ROUND_UP_BOX, draw_round_raised_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_ROUND_DOWN_BOX, draw_round_recessed_box, 2, 2, 4, 4);
}

} // namespace reliefos_fltk

#endif
