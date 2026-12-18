#include "../fltk_support.h"
#include "canvas.h"
#include "render.h"
#include "window.h"
#include <FL/Fl_Color_Chooser.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Value_Input.H>
#include <FL/fl_utf8.h>
#include <algorithm>
#include <math.h>
#include <stdio.h>
namespace rp {
namespace {
void wait_dialog(Fl_Window &w) {
    int X, Y, W, H;
    Fl::screen_work_area(X, Y, W, H);
    w.position(X + (W - w.w()) / 2, Y + (H - w.h()) / 2);
    reliefos_fltk::style(&w);
    w.set_modal();
    w.show();
    while (w.shown())
        Fl::wait();
}
void number(Fl_Value_Input &i, double v, double lo, double hi) {
    i.value(v);
    i.bounds(lo, hi);
    i.step(1);
    i.align(FL_ALIGN_TOP_LEFT);
}
bool valid(const Fl_Value_Input &i, double low, double high) {
    return isfinite(i.value()) && i.value() >= low && i.value() <= high;
}
bool confirm_settings(Fl_Window &dialog) {
    Fl_Button cancel(dialog.w() - 222, dialog.h() - 46, 98, 30, T("Cancel"));
    cancel.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    bool accepted = false;
    Fl_Return_Button apply(dialog.w() - 114, dialog.h() - 46, 98, 30, T("Apply"));
    apply.callback([](Fl_Widget *widget, void *context) {
        *static_cast<bool *>(context) = true;
        widget->window()->hide();
    }, &accepted);
    dialog.end();
    wait_dialog(dialog);
    return accepted;
}
} // namespace
void PptWindow::find_text_dialog() {
    if (sorter_) show_sorter(false);
    Fl_Window dialog(526, 204, T("Find and replace"));
    Fl_Input query(128, 16, 378, 28, T("Find what"));
    Fl_Input replacement(128, 52, 378, 28, T("Replace with"));
    query.maximum_size(MaxTextBytes);
    replacement.maximum_size(MaxTextBytes);
    Fl_Box result(20, 87, 486, 61, T("Search all slide text boxes. Matches are case-sensitive."));
    result.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Return_Button next(20, 156, 112, 30, T("Find next"));
    Fl_Button replace(142, 156, 108, 30, T("Replace"));
    Fl_Button all(260, 156, 122, 30, T("Replace all"));
    Fl_Button close(392, 156, 114, 30, T("Close"));
    struct State {
        PptWindow &owner;
        Fl_Input &query, &replacement;
        Fl_Box &result;
        Fl_Button &replace, &all;
        Text term;
        TextMatch match, from;
    } state{*this, query, replacement, result, replace, all, {}, {}, {}};
    auto action = [](Fl_Widget *widget, void *context) {
        auto &s = *static_cast<State *>(context);
        PptWindow &owner = s.owner;
        if (!(s.term == s.query.value())) {
            if (!s.term.set(s.query.value())) {
                s.result.copy_label(T("Not enough memory"));
                return;
            }
            s.match = s.from = {};
        }
        if (s.term.empty()) {
            s.result.copy_label(T("Enter text to find"));
            return;
        }
        const bool replace_current = widget == &s.replace && s.match.object;
        if (widget == &s.all || replace_current) {
            Text replacement_text;
            if (!replacement_text.set(s.replacement.value())) {
                s.result.copy_label(T("Not enough memory"));
                return;
            }
            const bool replace_all = widget == &s.all;
            size_t replaced;
            if (!owner.editor.replace_text(s.term, replacement_text, replaced, replace_all ? nullptr : &s.match)) {
                s.result.copy_label(T(owner.editor.error.c_str()));
                return;
            }
            if (replaced) owner.changed();
            if (replace_all) {
                s.match = s.from = {};
                char line[224];
                snprintf(line, sizeof(line), T("Replaced %zu occurrences"), replaced);
                s.result.copy_label(line);
                return;
            }
            s.from = s.match;
            s.from.offset += replaced ? replacement_text.size() : s.term.size();
        } else if (s.match.object) {
            s.from = s.match;
            s.from.offset += s.term.size();
        }
        s.match = owner.editor.find_text(s.term, owner.editor.current, s.from, !replace_current);
        if (!s.match.object) {
            s.from = {};
            s.result.copy_label(replace_current ? T("No further matches before the end of the presentation")
                                               : T("No matching slide text"));
            return;
        }
        if (owner.editor.current != s.match.slide) {
            owner.editor.current = s.match.slide;
            owner.notes_page_ = SIZE_MAX;
        }
        owner.editor.select(s.match.object);
        const Object *object = owner.editor.deck.object(s.match.slide, s.match.object);
        owner.canvas->reveal(object->rect);
        owner.changed();
        char line[224];
        const int character = 1 + fl_utf_nb_char(
            reinterpret_cast<const unsigned char *>(object->text.c_str()), int(s.match.offset));
        snprintf(line, sizeof(line), T("Slide %zu · Text box %u · Character %d"),
            s.match.slide + 1, s.match.object, character);
        s.result.copy_label(line);
    };
    next.callback(action, &state);
    replace.callback(action, &state);
    all.callback(action, &state);
    close.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    dialog.end();
    wait_dialog(dialog);
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}
void PptWindow::slide_number_dialog() {
    Fl_Window dialog(370, 140, T("Slide numbers"));
    Fl_Choice mode(20, 26, 330, 33);
    mode.add(T("Off"));
    mode.add(T("Show on every slide"));
    mode.add(T("Show after the first slide"));
    mode.value(int(editor.deck.numbering));
    Fl_Button cancel(138, 89, 101, 30, T("Cancel"));
    cancel.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    bool accepted = false;
    Fl_Return_Button apply(249, 89, 101, 30, T("Apply"));
    apply.callback([](Fl_Widget *widget, void *context) {
        *static_cast<bool *>(context) = true;
        widget->window()->hide();
    }, &accepted);
    dialog.end();
    wait_dialog(dialog);
    if (accepted) {
        if (editor.set_numbering(static_cast<SlideNumbering>(mode.value()))) changed();
        else message(T(editor.error.c_str()));
    }
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}
void PptWindow::show_timing_dialog() {
    Fl_Window dialog(422, 228, T("Slide show timing"));
    Fl_Value_Input seconds(24, 49, 128, 30, T("Advance after (seconds)"));
    number(seconds, editor.deck.slides[editor.current].advance_seconds, 0, MaxSlideAdvanceSeconds);
    Fl_Box hint(164, 44, 236, 40, T("0 waits for manual advance"));
    hint.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Check_Button all(24, 96, 374, 27, T("Apply this timing to all slides"));
    Fl_Check_Button loop(24, 130, 374, 27, T("Loop the slide show"));
    loop.value(editor.deck.loop_show);
    Fl_Button cancel(190, 176, 98, 30, T("Cancel"));
    cancel.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    bool accepted = false;
    Fl_Return_Button apply(300, 176, 98, 30, T("Apply"));
    apply.callback([](Fl_Widget *widget, void *context) {
        *static_cast<bool *>(context) = true;
        widget->window()->hide();
    }, &accepted);
    dialog.end();
    for (;;) {
        accepted = false;
        wait_dialog(dialog);
        if (!accepted) break;
        if (!valid(seconds, 0, MaxSlideAdvanceSeconds) || floor(seconds.value()) != seconds.value()) {
            fl_alert("%s", T("Enter a whole number from 0 to 3600 seconds"));
            continue;
        }
        if (editor.set_show_timing(static_cast<uint16_t>(seconds.value()), all.value(), loop.value())) changed();
        else message(T(editor.error.c_str()));
        break;
    }
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}

void PptWindow::master_dialog() {
    Fl_Window dialog(448, 204, T("Slide master"));
    Fl_Box state(16, 10, 416, 25);
    state.align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT);
    const Slide *master = editor.deck.master_slide();
    char label[140];
    if (master) {
        snprintf(label, sizeof(label), T("Slide %zu is the master"), size_t(master - editor.deck.slides.data()) + 1);
        state.copy_label(label);
    } else state.label(T("This presentation has no master slide"));
    Fl_Choice action(16, 44, 416, 30);
    action.add(T("Use this slide as the master"));
    action.add(T("Inherit master on this slide"));
    action.add(T("Inherit master on all other slides"));
    action.add(T("Detach this slide from the master"));
    action.add(T("Remove the master from the presentation"));
    action.value(int(master ? MasterAction::InheritAll : MasterAction::UseCurrent));
    Fl_Box hint(16, 82, 416, 62, T("Edit the master slide to update its shared background and objects. The master is initially hidden during slide shows."));
    hint.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    if (confirm_settings(dialog)) {
        if (editor.set_master(static_cast<MasterAction>(action.value()))) changed();
        else message(T(editor.error.c_str()));
    }
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}

void PptWindow::animation_dialog() {
    if (editor.selected.empty()) {
        message(T("请先选择要添加动画的对象"));
        return;
    }
    const Object *first = editor.deck.object(editor.current, editor.selected[0]);
    if (!first) return;
    Fl_Window dialog(480, 289, T("Object animation"));
    Fl_Choice effect(20, 34, 440, 30, T("Effect"));
    effect.align(FL_ALIGN_TOP_LEFT);
    effect.add(T("No animation"));
    effect.add(T("Appear"));
    effect.add(T("Fly in from the left"));
    effect.value(int(first->animation));
    Fl_Choice trigger(20, 94, 440, 30, T("Start"));
    trigger.align(FL_ALIGN_TOP_LEFT);
    trigger.add(T("On click"));
    trigger.add(T("With previous animation"));
    trigger.add(T("After previous animation"));
    trigger.value(int(first->timing.trigger));
    Fl_Value_Input delay(20, 152, 205, 30, T("Delay (milliseconds)"));
    Fl_Value_Input duration(247, 152, 213, 30, T("Fly-in duration (milliseconds)"));
    number(delay, first->timing.delay_ms, 0, MaxAnimationTime);
    number(duration, first->timing.duration_ms, 1, MaxAnimationTime);
    Fl_Box hint(20, 193, 440, 39, T("Change the playback sequence in Insert → Arrange → Animation order."));
    hint.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    if (confirm_settings(dialog)) {
        if (!valid(delay, 0, MaxAnimationTime) || !valid(duration, 1, MaxAnimationTime) ||
            floor(delay.value()) != delay.value() || floor(duration.value()) != duration.value()) {
            fl_alert("%s", T("Enter whole milliseconds. Delay ranges from 0 to 10000 and duration from 1 to 10000."));
        } else {
            AnimationTiming timing;
            timing.trigger = static_cast<AnimationTrigger>(trigger.value());
            timing.delay_ms = static_cast<uint16_t>(delay.value());
            timing.duration_ms = static_cast<uint16_t>(duration.value());
            if (editor.set_animation(static_cast<ObjectAnimation>(effect.value()), timing)) changed();
            else message(T(editor.error.c_str()));
        }
    }
    canvas->take_focus();
}

void PptWindow::animation_order_dialog() {
    const Slide &slide = editor.deck.slides[editor.current];
    size_t ordered[MaxObjectsPerSlide];
    const size_t count = slide.animation_indices(ordered);
    if (!count) {
        message(T("There are no animated objects on this slide"));
        return;
    }
    Fl_Window dialog(516, 358, T("Animation order"));
    Fl_Hold_Browser list(16, 16, 484, 226);
    list.format_char(0);
    Fl_Button earlier(16, 252, 132, 27, T("Move earlier"));
    Fl_Button later(158, 252, 132, 27, T("Move later"));
    struct Order {
        const Slide &slide;
        size_t *objects, count;
        Fl_Hold_Browser &list;
        Fl_Button &earlier;
        bool moved = false;
        void refresh(int selected) {
            list.clear();
            const char *types[] = {T("Text box"), T("Rectangle"), T("Ellipse"), T("Line"), T("Arrow"), T("Picture")};
            for (size_t i = 0; i < count; ++i) {
                const Object &object = slide.objects[objects[i]];
                char text[112];
                snprintf(text, sizeof(text), "%zu.  %s %u", i + 1, types[static_cast<unsigned>(object.kind)], object.id);
                list.add(text);
            }
            list.value(selected);
            if (!list.displayed(selected)) list.middleline(selected);
        }
    } order{slide, ordered, count, list, earlier};
    int selected = 1;
    if (!editor.selected.empty()) {
        for (size_t i = 0; i < count; ++i)
            if (slide.objects[ordered[i]].id == editor.selected[0]) selected = int(i + 1);
    }
    order.refresh(selected);
    auto move = [](Fl_Widget *button, void *context) {
        auto &o = *static_cast<Order *>(context);
        const int from = o.list.value();
        const int to = from + (button == &o.earlier ? -1 : 1);
        if (from < 1 || to < 1 || size_t(to) > o.count) return;
        std::swap(o.objects[from - 1], o.objects[to - 1]);
        o.moved = true;
        o.refresh(to);
    };
    earlier.callback(move, &order);
    later.callback(move, &order);
    if (confirm_settings(dialog) && order.moved) {
        Array<Object> replacements;
        if (!replacements.reserve(count)) {
            message(T("Not enough memory"));
            return;
        }
        for (size_t i = 0; i < count; ++i) {
            Object object = slide.objects[ordered[i]];
            object.timing.order = static_cast<uint16_t>(i + 1);
            replacements.push_reserved(static_cast<Object &&>(object));
        }
        if (editor.update_objects(replacements)) changed();
        else message(T(editor.error.c_str()));
    }
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}

bool PptWindow::choose_pdf_layout(PdfLayout &result) {
    Fl_Window dialog(420, 155, T("PDF export"));
    Fl_Choice layout(16, 41, 388, 30, T("Page layout"));
    layout.align(FL_ALIGN_TOP_LEFT);
    layout.add(T("One slide per page"));
    layout.add(T("Handout with two slides per page"));
    layout.add(T("Handout with four slides per page"));
    layout.value(0);
    if (!confirm_settings(dialog)) return false;
    const PdfLayout options[] = {PdfLayout::FullSlide, PdfLayout::TwoPerPage, PdfLayout::FourPerPage};
    result = options[layout.value()];
    return true;
}

void PptWindow::transition_dialog() {
    Fl_Window dialog(405, 145, T("Slide transition"));
    Fl_Choice effect(16, 18, 373, 30);
    effect.add(T("No transition"));
    effect.add(T("Wipe from the left"));
    effect.add(T("Push in from the right"));
    effect.value(int(editor.deck.slides[editor.current].transition));
    Fl_Check_Button all(16, 59, 373, 27, T("Apply this transition to all slides"));
    if (confirm_settings(dialog)) {
        if (editor.set_transition(static_cast<SlideTransition>(effect.value()), all.value())) changed();
        else message(T(editor.error.c_str()));
    }
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}
void PptWindow::object_dialog() {
    if (editor.selected.size() != 1) {
        message(T("Select one object to edit its position and size"));
        return;
    }
    const Object *original = editor.deck.object(editor.current, editor.selected[0]);
    if (!original)
        return;
    Object next = *original;
    Fl_Window dialog(470, 430, T("Position and size"));
    Fl_Value_Input X(22, 45, 198, 29, T("X position")), Y(250, 45, 198, 29, T("Y position"));
    Fl_Value_Input W(22, 112, 198, 29, T("Width")), H(250, 112, 198, 29, T("Height"));
    number(X, next.rect.x, 0, editor.deck.width);
    number(Y, next.rect.y, 0, editor.deck.height);
    number(W, next.rect.w, 4, editor.deck.width);
    number(H, next.rect.h, 4, editor.deck.height);
    Fl_Check_Button filled(22, 166, 198, 28, T("Fill object")),
        outlined(250, 166, 198, 28, T("Draw outline"));
    filled.value(next.style.filled);
    outlined.value(next.style.outlined);
    Fl_Value_Input line(22, 226, 198, 29, T("Line width (0–20)"));
    number(line, next.style.line_width, 0, 20);
    line.step(.5);
    Fl_Check_Button aspect(250, 226, 198, 29, T("Keep aspect ratio"));
    aspect.value(next.kind == Kind::Image);
    if (next.kind == Kind::Image) {
        filled.deactivate();
        outlined.deactivate();
        line.deactivate();
    }
    if (next.kind == Kind::Line || next.kind == Kind::Arrow)
        filled.deactivate();
    struct Ratio {
        Fl_Value_Input *w, *h;
        Fl_Check_Button *enabled;
        double ratio;
        bool updating = false;
    } ratio{&W, &H, &aspect, next.rect.w / next.rect.h, false};
    auto dimension = [](Fl_Widget *widget, void *c) {
        auto *r = static_cast<Ratio *>(c);
        if (r->updating || !r->enabled->value())
            return;
        r->updating = true;
        if (widget == r->w && isfinite(r->w->value()))
            r->h->value(r->w->value() / r->ratio);
        else if (widget == r->h && isfinite(r->h->value()))
            r->w->value(r->h->value() * r->ratio);
        r->updating = false;
    };
    W.callback(dimension, &ratio);
    H.callback(dimension, &ratio);
    W.when(FL_WHEN_CHANGED);
    H.when(FL_WHEN_CHANGED);
    Fl_Box hint(22, 280, 426, 54,
                next.kind == Kind::Text && text_overflows(next)
                    ? T("Text exceeds this box. Increase its height or reduce the font size.")
                    : T("Positions and sizes are measured in slide units.\nThe object must remain inside the "
                        "slide."));
    hint.labelsize(13);
    hint.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    int accepted = 0;
    Fl_Button cancel(250, 380, 92, 30, T("Cancel"));
    cancel.callback([](Fl_Widget *w, void *) { w->window()->hide(); });
    Fl_Return_Button apply(356, 380, 92, 30, T("Apply"));
    apply.callback(
        [](Fl_Widget *w, void *c) {
            *static_cast<int *>(c) = 1;
            w->window()->hide();
        },
        &accepted);
    dialog.end();
    for (;;) {
        accepted = 0;
        wait_dialog(dialog);
        if (!accepted)
            break;
        if (!valid(X, 0, editor.deck.width) || !valid(Y, 0, editor.deck.height) ||
            !valid(W, 4, editor.deck.width) || !valid(H, 4, editor.deck.height) || !valid(line, 0, 20) ||
            X.value() + W.value() > editor.deck.width + .01 ||
            Y.value() + H.value() > editor.deck.height + .01) {
            fl_alert("%s", T("Enter finite values that keep the object inside the slide"));
            continue;
        }
        next.rect = {float(X.value()), float(Y.value()), float(W.value()), float(H.value())};
        next.style.filled = filled.value();
        next.style.outlined = outlined.value();
        next.style.line_width = float(line.value());
        Array<Object> objects;
        if (!objects.push(next)) {
            fl_alert("%s", T("Not enough memory"));
            continue;
        }
        if (!editor.update_objects(objects)) {
            fl_alert("%s", T(editor.error.c_str()));
            continue;
        }
        changed();
        break;
    }
    canvas->take_focus();
}
void PptWindow::color_dialog(Command c) {
    const Object *first =
        editor.selected.empty() ? nullptr : editor.deck.object(editor.current, editor.selected[0]);
    if (c != Command::Background && !first) {
        message(T("Select an object first"));
        return;
    }
    uint32_t value = c == Command::Background  ? editor.deck.slides[editor.current].background
                     : c == Command::TextColor ? first->style.text
                     : c == Command::FillColor ? first->style.fill
                                               : first->style.stroke;
    double r = (value >> 16) / 255., g = ((value >> 8) & 255) / 255., b = (value & 255) / 255.;
    const char *label = c == Command::Background  ? T("Slide background")
                        : c == Command::TextColor ? T("Text color")
                        : c == Command::FillColor ? T("Fill color")
                                                  : T("Line color");
    if (!fl_color_chooser(label, r, g, b)) {
        canvas->take_focus();
        return;
    }
    value = uint32_t(r * 255 + .5) << 16 | uint32_t(g * 255 + .5) << 8 | uint32_t(b * 255 + .5);
    if (c == Command::Background) {
        if (!editor.set_background(value))
            message(T(editor.error.c_str()));
        else
            changed();
        canvas->take_focus();
        return;
    }
    Array<Object> objects;
    const Slide &slide = editor.deck.slides[editor.current];
    for (size_t i = 0; i < slide.objects.size(); ++i) {
        const Object &original = slide.objects[i];
        bool selected = false;
        for (size_t j = 0; j < editor.selected.size(); ++j)
            if (editor.selected[j] == original.id)
                selected = true;
        if (!selected || original.kind == Kind::Image)
            continue;
        Object o = original;
        if (c == Command::TextColor) {
            if (o.kind != Kind::Text)
                continue;
            o.style.text = value;
        } else if (c == Command::FillColor) {
            o.style.fill = value;
            o.style.filled = true;
        } else {
            o.style.stroke = value;
            o.style.outlined = true;
        }
        if (!objects.push(o)) {
            message(T("Not enough memory"));
            return;
        }
    }
    if (!editor.update_objects(objects))
        message(T(editor.error.c_str()));
    else
        changed();
    canvas->take_focus();
}
} // namespace rp
