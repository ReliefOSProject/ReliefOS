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
#include <FL/Fl_Tooltip.H>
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

    fl_push_clip(x, y, width, height);
    Fl::set_box_color(color);
    fl_pie(x, y, width, height, 0, 360);
    Fl::set_box_color(light_border(color));
    fl_arc(x, y, width, height, 0, 180);
    Fl::set_box_color(dark_border(color));
    fl_arc(x, y, width, height, 180, 360);
    Fl::set_box_color(fl_color_average(light_border(color), dark_border(color), 0.5f));
    fl_arc(x, y, width, height, 225, 315);
    fl_pop_clip();
}

inline void draw_round_recessed_box(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;

    fl_push_clip(x, y, width, height);
    Fl::set_box_color(color);
    fl_pie(x, y, width, height, 0, 360);
    Fl::set_box_color(fl_color_average(light_border(color), dark_border(color), 0.5f));
    fl_arc(x, y, width, height, 0, 180);
    Fl::set_box_color(dark_border(color));
    fl_arc(x, y, width, height, 45, 135);
    Fl::set_box_color(light_border(color));
    fl_arc(x, y, width, height, 180, 360);
    fl_pop_clip();
}

inline void draw_border_frame(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;
    Fl::set_box_color(dark_border(color));
    fl_rect(x, y, width, height);
}

inline void draw_border_box(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;
    Fl::set_box_color(color);
    fl_rectf(x, y, width, height);
    draw_border_frame(x, y, width, height, color);
}

inline void draw_oval_frame(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;
    fl_push_clip(x, y, width, height);
    Fl::set_box_color(dark_border(color));
    fl_arc(x, y, width, height, 0, 360);
    fl_pop_clip();
}

inline void draw_oval_fill(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;
    fl_push_clip(x, y, width, height);
    Fl::set_box_color(color);
    fl_pie(x, y, width, height, 0, 360);
    fl_pop_clip();
}

inline void draw_oval_box(int x, int y, int width, int height, Fl_Color color)
{
    draw_oval_fill(x, y, width, height, color);
    draw_oval_frame(x, y, width, height, color);
}

inline void draw_diamond_box(int x, int y, int width, int height, Fl_Color color)
{
    if (width <= 0 || height <= 0)
        return;
    fl_push_clip(x, y, width, height);
    const int middle_x = x + (width - 1) / 2;
    const int middle_y = y + (height - 1) / 2;
    const int right = x + width - 1;
    const int bottom = y + height - 1;
    Fl::set_box_color(color);
    fl_polygon(middle_x, y, right, middle_y, middle_x, bottom, x, middle_y);
    Fl::set_box_color(dark_border(color));
    fl_loop(middle_x, y, right, middle_y, middle_x, bottom, x, middle_y);
    fl_pop_clip();
}

} // namespace tigervnc_theme_detail

// Installed by reliefos_fltk::init() before constructing widgets on the UI thread.
// For command-line X resources, use reliefos_fltk::show(window, argc, argv).
inline void apply_tigervnc_theme()
{
    using namespace tigervnc_theme_detail;

    FL_NORMAL_SIZE = 13;
    Fl::foreground(46, 52, 54);
    Fl::background(246, 245, 244);
    Fl::background2(255, 255, 255);
    Fl::set_color(FL_SELECTION_COLOR, 53, 132, 228);
    Fl_Tooltip::color(fl_rgb_color(46, 52, 54));
    Fl_Tooltip::textcolor(FL_WHITE);
    Fl_Tooltip::font(FL_HELVETICA);
    Fl_Tooltip::size(13);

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

    // FLTK uses these IDs for group panels, menu popups, tabs, tables,
    // file choosers, progress bars and tooltips as well as ordinary buttons.
    Fl::set_boxtype(FL_BORDER_BOX, draw_border_box, 1, 1, 2, 2);
    Fl::set_boxtype(FL_BORDER_FRAME, draw_border_frame, 1, 1, 2, 2);
    Fl::set_boxtype(FL_ENGRAVED_BOX, draw_recessed_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_EMBOSSED_BOX, draw_thin_raised_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_ENGRAVED_FRAME, draw_recessed_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_EMBOSSED_FRAME, draw_raised_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_SHADOW_BOX, draw_border_box, 1, 1, 2, 2);
    Fl::set_boxtype(FL_SHADOW_FRAME, draw_border_frame, 1, 1, 2, 2);
    Fl::set_boxtype(FL_ROUNDED_BOX, draw_recessed_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_ROUNDED_FRAME, draw_recessed_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_RFLAT_BOX, draw_rounded_fill, 0, 0, 0, 0);
    Fl::set_boxtype(FL_RSHADOW_BOX, draw_recessed_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_DIAMOND_UP_BOX, draw_diamond_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_DIAMOND_DOWN_BOX, draw_diamond_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_OVAL_BOX, draw_oval_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_OSHADOW_BOX, draw_oval_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_OVAL_FRAME, draw_oval_frame, 2, 2, 4, 4);
    Fl::set_boxtype(FL_OFLAT_BOX, draw_oval_fill, 0, 0, 0, 0);

    // Some built-in widgets use scheme-specific IDs directly, particularly
    // slider thumbs and scrollbars. Initialize the lazy box families first.
    // The native desktop build also supports FLTK 1.3, so detect Oxy by its API.
    const Fl_Boxtype raised[] = {
        FL_GTK_UP_BOX, FL_GTK_THIN_UP_BOX, FL_PLASTIC_UP_BOX, FL_PLASTIC_THIN_UP_BOX,
        FL_GLEAM_UP_BOX, FL_GLEAM_THIN_UP_BOX,
#ifdef FL_OXY_UP_BOX
        FL_OXY_UP_BOX, FL_OXY_THIN_UP_BOX, FL_OXY_BUTTON_UP_BOX,
#endif
    };
    const Fl_Boxtype recessed[] = {
        FL_GTK_DOWN_BOX, FL_GTK_THIN_DOWN_BOX, FL_PLASTIC_DOWN_BOX, FL_PLASTIC_THIN_DOWN_BOX,
        FL_GLEAM_DOWN_BOX, FL_GLEAM_THIN_DOWN_BOX,
#ifdef FL_OXY_UP_BOX
        FL_OXY_DOWN_BOX, FL_OXY_THIN_DOWN_BOX, FL_OXY_BUTTON_DOWN_BOX,
#endif
    };
    const Fl_Boxtype raised_frames[] = {
        FL_GTK_UP_FRAME, FL_GTK_THIN_UP_FRAME, FL_PLASTIC_UP_FRAME,
        FL_GLEAM_UP_FRAME,
#ifdef FL_OXY_UP_BOX
        FL_OXY_UP_FRAME, FL_OXY_THIN_UP_FRAME,
#endif
    };
    const Fl_Boxtype recessed_frames[] = {
        FL_GTK_DOWN_FRAME, FL_GTK_THIN_DOWN_FRAME, FL_PLASTIC_DOWN_FRAME,
        FL_GLEAM_DOWN_FRAME,
#ifdef FL_OXY_UP_BOX
        FL_OXY_DOWN_FRAME, FL_OXY_THIN_DOWN_FRAME,
#endif
    };
    const Fl_Boxtype round_raised[] = {
        FL_GTK_ROUND_UP_BOX, FL_PLASTIC_ROUND_UP_BOX, FL_GLEAM_ROUND_UP_BOX,
#ifdef FL_OXY_UP_BOX
        FL_OXY_ROUND_UP_BOX,
#endif
    };
    const Fl_Boxtype round_recessed[] = {
        FL_GTK_ROUND_DOWN_BOX, FL_PLASTIC_ROUND_DOWN_BOX, FL_GLEAM_ROUND_DOWN_BOX,
#ifdef FL_OXY_UP_BOX
        FL_OXY_ROUND_DOWN_BOX,
#endif
    };
    for (Fl_Boxtype box : raised) Fl::set_boxtype(box, FL_UP_BOX);
    for (Fl_Boxtype box : recessed) Fl::set_boxtype(box, FL_DOWN_BOX);
    for (Fl_Boxtype box : raised_frames) Fl::set_boxtype(box, FL_UP_FRAME);
    for (Fl_Boxtype box : recessed_frames) Fl::set_boxtype(box, FL_THIN_DOWN_FRAME);
    for (Fl_Boxtype box : round_raised) Fl::set_boxtype(box, FL_ROUND_UP_BOX);
    for (Fl_Boxtype box : round_recessed) Fl::set_boxtype(box, FL_ROUND_DOWN_BOX);
}

} // namespace reliefos_fltk

#endif
