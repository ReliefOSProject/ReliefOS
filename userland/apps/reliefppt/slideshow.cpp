#include "../fltk_support.h"
#include "canvas.h"
#include "render.h"
#include "window.h"
#include <FL/Fl_Text_Display.H>
#include <math.h>
#include <stdio.h>
#include <time.h>
namespace rp {
namespace {
enum class Screen { Slide, Black, White };
class SlideShow;
SlideShow *active_presenter = nullptr;

double monotonic_seconds() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return double(now.tv_sec) + double(now.tv_nsec) / 1e9;
}

class SlideShow : public Fl_Double_Window {
    class Audience : public Fl_Double_Window {
        SlideShow &show_;
        void draw() override { show_.draw_stage(0, 0, w(), h(), true); }
      public:
        explicit Audience(SlideShow &show) : Fl_Double_Window(960, 540, T("Slide show audience")), show_(show) {
            end();
            callback([](Fl_Widget *, void *context) { static_cast<SlideShow *>(context)->hide(); }, &show);
        }
    };
    const Deck &deck_;
    size_t index_, last_;
    bool rehearsal_;
    unsigned requested_ = 0;
    Screen screen_ = Screen::Slide;
    bool help_ = false, paused_ = false, display_changed_ = false;
    double deadline_ = 0, remaining_ = 0, started_ = 0;
    Audience *audience_ = nullptr;
    AnimationFrame frame_, outgoing_;
    AnimationPlan animation_;
    size_t group_ = 0;
    bool animating_ = false;
    size_t outgoing_index_ = SIZE_MAX;
    SlideTransition transition_ = SlideTransition::Disabled;
    double transition_started_ = 0, animation_started_ = 0;
    float motion_progress_ = 1;
    Fl_Text_Buffer notes_buffer_;
    Fl_Text_Display *notes_ = nullptr;
    Fl_Button *previous_ = nullptr, *next_ = nullptr, *pause_ = nullptr, *reset_ = nullptr;
    Fl_Box *elapsed_ = nullptr;

    static void advance_timeout(void *context) {
        auto *show = static_cast<SlideShow *>(context);
        show->deadline_ = 0;
        show->next_slide();
    }
    static void clock_timeout(void *context) {
        auto *show = static_cast<SlideShow *>(context);
        show->update_clock();
        Fl::repeat_timeout(1, clock_timeout, show);
    }
    static int screen_changed(int event) {
        if (event == FL_SCREEN_CONFIGURATION_CHANGED && active_presenter) {
            active_presenter->display_changed_ = true;
            active_presenter->audience_->hide();
            active_presenter->hide();
        }
        return 0;
    }
    static void frame_timeout(void *context) {
        auto *show = static_cast<SlideShow *>(context);
        const double now = monotonic_seconds();
        if (show->transition_ != SlideTransition::Disabled) {
            show->motion_progress_ = float(fmin(1, (now - show->transition_started_) / 0.5));
            if (show->motion_progress_ >= 1) show->transition_ = SlideTransition::Disabled;
        }
        if (show->animating_) {
            const uint32_t length = show->animation_.groups[show->group_].total_ms;
            const uint32_t elapsed = uint32_t(fmin(length, (now - show->animation_started_) * 1000));
            show->animation_.frame(show->group_, elapsed, show->frame_.progress);
            show->animating_ = elapsed < length;
        }
        if (show->animating_ || show->transition_ != SlideTransition::Disabled)
            Fl::repeat_timeout(1.0 / 30.0, frame_timeout, show);
        show->redraw_stage();
    }
    void redraw_stage() {
        redraw();
        if (audience_) audience_->redraw();
    }
    void finish_motion() {
        Fl::remove_timeout(frame_timeout, this);
        transition_ = SlideTransition::Disabled;
        motion_progress_ = 1;
        animating_ = false;
        animation_.frame(group_, UINT32_MAX, frame_.progress);
    }
    void schedule_frames() {
        if ((animating_ || transition_ != SlideTransition::Disabled) && !Fl::has_timeout(frame_timeout, this))
            Fl::add_timeout(1.0 / 30.0, frame_timeout, this);
    }
    void start_group() {
        animation_.frame(group_, 0, frame_.progress);
        animation_started_ = monotonic_seconds();
        animating_ = animation_.groups[group_].total_ms > 0;
        schedule_frames();
    }
    void load_animation(bool show_all) {
        group_ = 0;
        if (index_ >= deck_.slides.size()) {
            animation_.count = 0;
            animation_.group_count = 1;
            animation_.groups[0] = {};
            return;
        }
        animation_.build(deck_.slides[index_]);
        if (show_all) {
            group_ = animation_.group_count - 1;
            animation_.frame(group_, UINT32_MAX, frame_.progress);
        } else start_group();
    }
    bool timed() const {
        return index_ < deck_.slides.size() && deck_.slides[index_].advance_seconds != 0;
    }
    void sync_timer() {
        if (deadline_) {
            Fl::remove_timeout(advance_timeout, this);
            remaining_ = fmax(0, deadline_ - monotonic_seconds());
            deadline_ = 0;
        }
        if (timed() && !help_ && !paused_ && !requested_ && screen_ == Screen::Slide) {
            deadline_ = monotonic_seconds() + remaining_;
            Fl::add_timeout(remaining_, advance_timeout, this);
        }
    }
    void reset_slide_timer() {
        Fl::remove_timeout(advance_timeout, this);
        deadline_ = 0;
        remaining_ = timed() ? deck_.slides[index_].advance_seconds : 0;
        sync_timer();
    }
    void toggle_pause() {
        paused_ = !paused_;
        if (pause_) pause_->label(paused_ ? T("Resume timing") : T("Pause timing"));
        sync_timer();
        redraw();
    }
    void update_clock() {
        const unsigned elapsed = static_cast<unsigned>(fmax(0, monotonic_seconds() - started_));
        char label[120];
        snprintf(label, sizeof(label), T("Elapsed %02u:%02u:%02u"),
                 elapsed / 3600, (elapsed / 60) % 60, elapsed % 60);
        elapsed_->copy_label(label);
    }
    void update_notes() {
        if (!notes_) return;
        const char *text = index_ < deck_.slides.size() ? deck_.slides[index_].notes.c_str() : "";
        notes_buffer_.text(*text ? text : T("No speaker notes for this slide"));
        notes_->scroll(0, 0);
    }
    int sidebar_x() const { return w() * 2 / 3; }
    int notes_top() const { return h() / 3 + 75; }
    void layout_rehearsal() {
        const int bottom = h() - 46;
        previous_->resize(16, bottom, 109, 30);
        next_->resize(131, bottom, 103, 30);
        pause_->resize(240, bottom, 125, 30);
        reset_->resize(371, bottom, 110, 30);
        elapsed_->resize(sidebar_x(), bottom, w() - sidebar_x() - 16, 30);
        notes_->resize(sidebar_x(), notes_top(), w() - sidebar_x() - 16, bottom - notes_top() - 12);
    }
    void paint_slide(size_t index, int x, int y, float scale, const AnimationFrame *animation = nullptr) {
        Text error;
        if (!draw_slide(deck_, index, x, y, scale, nullptr, &error, animation)) {
            fl_color(FL_RED);
            fl_font(FL_HELVETICA, 16);
            fl_draw(T(error.c_str()), x + 12, y + 22);
        }
    }
    void draw_slide_box(size_t index, int x, int y, int width, int height) {
        const float scale = float(fmin(width / deck_.width, height / deck_.height));
        const int X = x + int((width - deck_.width * scale) / 2), Y = y + int((height - deck_.height * scale) / 2);
        paint_slide(index, X, Y, scale);
    }
    void draw_stage(int x, int y, int width, int height, bool audience = false) {
        fl_color(screen_ == Screen::White ? FL_WHITE : FL_BLACK);
        fl_rectf(x, y, width, height);
        if (screen_ != Screen::Slide) return;
        if (index_ >= deck_.slides.size()) {
            fl_color(FL_WHITE);
            fl_font(FL_HELVETICA, 20);
            fl_draw(audience ? T("End of presentation") : T("End of presentation\nPress Esc to return, or Left to go back"),
                    x + 20, y, width - 40, height, FL_ALIGN_CENTER);
            return;
        }
        const float scale = float(fmin(width / deck_.width, height / deck_.height));
        const int W = int(round(deck_.width * scale)), H = int(round(deck_.height * scale));
        const int X = x + (width - W) / 2, Y = y + (height - H) / 2;
        if (transition_ == SlideTransition::Disabled) {
            paint_slide(index_, X, Y, scale, &frame_);
            return;
        }
        const int covered = int(round(W * motion_progress_));
        if (transition_ == SlideTransition::Wipe) {
            paint_slide(outgoing_index_, X, Y, scale, &outgoing_);
            if (!covered) return;
            fl_push_clip(X, Y, covered, H);
            paint_slide(index_, X, Y, scale, &frame_);
        } else {
            fl_push_clip(X, Y, W, H);
            paint_slide(outgoing_index_, X - covered, Y, scale, &outgoing_);
            paint_slide(index_, X + W - covered, Y, scale, &frame_);
        }
        fl_pop_clip();
    }
    void draw_status(const char *label, int y) {
        fl_font(FL_HELVETICA, 15);
        fl_color(FL_BLACK);
        fl_rectf(10, y - 21, int(ceil(fl_width(label))) + 16, 30);
        fl_color(FL_WHITE);
        fl_draw(label, 18, y);
    }
    void draw() override {
        if (rehearsal_ && !help_ && damage() == FL_DAMAGE_CHILD) {
            draw_children();
            return;
        }
        fl_color(rehearsal_ ? fl_rgb_color(36, 43, 51) : (screen_ == Screen::White ? FL_WHITE : FL_BLACK));
        fl_rectf(0, 0, w(), h());
        if (help_) {
            fl_color(fl_rgb_color(38, 46, 58));
            fl_rectf(w() / 8, h() / 8, w() * 3 / 4, h() * 3 / 4);
            fl_color(FL_WHITE);
            fl_font(FL_HELVETICA, 20);
            fl_draw(T("Slide show shortcuts\n\n"
                      "Arrows or Page Up / Down: change slides\n"
                      "Home / End: first or last visible slide\n"
                      "Slide number then Enter: jump to a slide\n"
                      "B / W: black or white screen\n"
                      "P: pause or resume automatic advance\n"
                      "F1: hide this help   Esc: return to editing"),
                    w() / 8, h() / 8, w() * 3 / 4, h() * 3 / 4, FL_ALIGN_CENTER);
            return;
        }
        const int stage_x = rehearsal_ ? 16 : 0, stage_y = rehearsal_ ? 39 : 0;
        const int stage_width = rehearsal_ ? sidebar_x() - 32 : w();
        const int stage_height = rehearsal_ ? h() - 98 : h();
        draw_stage(stage_x, stage_y, stage_width, stage_height);
        if (rehearsal_) {
            fl_color(FL_WHITE);
            fl_font(FL_HELVETICA_BOLD, 15);
            char label[120];
            if (index_ < deck_.slides.size()) {
                snprintf(label, sizeof(label), T("Current slide %zu"), index_ + 1);
                fl_draw(label, stage_x, 25);
            }
            const size_t next = deck_.next_in_show(index_);
            if (next < deck_.slides.size()) {
                snprintf(label, sizeof(label), T("Next slide %zu"), next + 1);
                fl_draw(label, sidebar_x(), 25);
                draw_slide_box(next, sidebar_x(), 36, w() - sidebar_x() - 16, h() / 3);
            } else {
                fl_draw(T("No next slide"), sidebar_x(), 25);
            }
            fl_color(FL_WHITE);
            fl_font(FL_HELVETICA_BOLD, 15);
            fl_draw(T("Speaker notes"), sidebar_x(), notes_top() - 10);
            draw_children();
        }
        if (requested_) {
            char label[120];
            snprintf(label, sizeof(label), T("Go to slide %u"), requested_);
            draw_status(label, stage_y + stage_height - 19);
        } else if (!rehearsal_ && paused_ && timed() && screen_ == Screen::Slide) {
            draw_status(T("Automatic advance paused"), h() - 19);
        }
    }
    void go(size_t index, bool show_all_animations = false) {
        const bool was_slide = screen_ == Screen::Slide;
        finish_motion();
        screen_ = Screen::Slide;
        requested_ = 0;
        outgoing_index_ = index_;
        outgoing_ = frame_;
        index_ = index;
        frame_ = {};
        if (index < deck_.slides.size()) {
            last_ = index;
            if (was_slide && outgoing_index_ < deck_.slides.size() && outgoing_index_ != index) {
                transition_ = deck_.slides[index].transition;
                transition_started_ = monotonic_seconds();
                motion_progress_ = 0;
            }
        }
        load_animation(show_all_animations);
        schedule_frames();
        reset_slide_timer();
        update_notes();
        redraw_stage();
    }
    void next_slide() { go(deck_.next_in_show(index_)); }
    void next() {
        if (screen_ != Screen::Slide || index_ >= deck_.slides.size() || group_ + 1 >= animation_.group_count) {
            next_slide();
            return;
        }
        finish_motion();
        ++group_;
        start_group();
        redraw_stage();
    }
    void previous() {
        if (screen_ == Screen::Slide && group_) {
            finish_motion();
            --group_;
            animation_.frame(group_, UINT32_MAX, frame_.progress);
            redraw_stage();
            return;
        }
        const size_t previous = deck_.previous_in_show(index_);
        if (previous != index_ || screen_ != Screen::Slide) go(previous, true);
    }
    void show_screen(Screen screen) {
        finish_motion();
        screen_ = screen_ == screen ? Screen::Slide : screen;
        requested_ = 0;
        sync_timer();
        redraw_stage();
    }

  public:
    SlideShow(const Deck &deck, size_t start, bool rehearsal, bool presenter)
        : Fl_Double_Window(rehearsal ? 1024 : 960, rehearsal ? 660 : 540,
                           presenter ? T("Presenter view") : rehearsal ? T("Rehearse slide show") : "ReliefPPT"),
          deck_(deck), index_(start), last_(start), rehearsal_(rehearsal) {
        if (rehearsal_) {
            previous_ = new Fl_Button(0, 0, 1, 1, T("Previous slide"));
            previous_->callback([](Fl_Widget *, void *context) { static_cast<SlideShow *>(context)->previous(); }, this);
            next_ = new Fl_Button(0, 0, 1, 1, T("Next slide"));
            next_->callback([](Fl_Widget *, void *context) { static_cast<SlideShow *>(context)->next(); }, this);
            pause_ = new Fl_Button(0, 0, 1, 1, T("Pause timing"));
            pause_->callback([](Fl_Widget *, void *context) { static_cast<SlideShow *>(context)->toggle_pause(); }, this);
            reset_ = new Fl_Button(0, 0, 1, 1, T("Reset timer"));
            reset_->callback([](Fl_Widget *, void *context) {
                auto *show = static_cast<SlideShow *>(context);
                show->started_ = monotonic_seconds();
                show->update_clock();
            }, this);
            elapsed_ = new Fl_Box(0, 0, 1, 1);
            elapsed_->labelcolor(FL_WHITE);
            elapsed_->align(FL_ALIGN_INSIDE | FL_ALIGN_RIGHT);
            notes_ = new Fl_Text_Display(0, 0, 1, 1);
            notes_->buffer(notes_buffer_);
            notes_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
            notes_->textfont(FL_HELVETICA);
            notes_->textsize(15);
            size_range(720, 440);
            resizable(this);
            layout_rehearsal();
            update_notes();
        }
        end();
        callback([](Fl_Widget *widget, void *) { widget->hide(); });
    }
    ~SlideShow() override {
        Fl::remove_timeout(advance_timeout, this);
        Fl::remove_timeout(clock_timeout, this);
        finish_motion();
        if (active_presenter == this) {
            Fl::remove_handler(screen_changed);
            active_presenter = nullptr;
        }
        delete audience_;
        if (notes_) notes_->buffer(nullptr);
    }
    void start_audience(int monitor) {
        audience_ = new Audience(*this);
        int X, Y, W, H;
        Fl::screen_xywh(X, Y, W, H, monitor);
        audience_->resize(X, Y, W, H);
        audience_->fullscreen_screens(monitor, monitor, monitor, monitor);
        audience_->fullscreen();
        audience_->show();
        active_presenter = this;
        Fl::add_handler(screen_changed);
    }
    void start_timers() {
        load_animation(false);
        reset_slide_timer();
        if (rehearsal_) {
            started_ = monotonic_seconds();
            update_clock();
            Fl::add_timeout(1, clock_timeout, this);
        }
    }
    void resize(int x, int y, int width, int height) override {
        Fl_Double_Window::resize(x, y, width, height);
        if (notes_) layout_rehearsal();
    }
    size_t last_index() const { return last_; }
    bool display_changed() const { return display_changed_; }
    int handle(int e) override {
        if (e == FL_KEYDOWN || e == FL_SHORTCUT) {
            int key = Fl::event_key();
            if (key >= FL_KP + '0' && key <= FL_KP + '9') key -= FL_KP;
            if (key == FL_F + 1) {
                help_ = !help_;
                requested_ = 0;
                sync_timer();
                redraw();
                return 1;
            }
            if (help_) {
                if (key == FL_Escape) {
                    help_ = false;
                    sync_timer();
                    redraw();
                }
                return 1;
            }
            if (key >= '0' && key <= '9' && !Fl::event_state(FL_CTRL | FL_ALT)) {
                if (requested_ < 100) requested_ = requested_ * 10 + unsigned(key - '0');
                sync_timer();
                redraw();
                return 1;
            }
            switch (key) {
            case FL_Escape:
                hide();
                return 1;
            case FL_Right:
            case FL_Down:
            case FL_Page_Down:
            case ' ':
                next();
                return 1;
            case FL_Enter:
            case FL_KP_Enter:
                if (!requested_) next();
                else go(requested_ <= deck_.slides.size() ? requested_ - 1 : index_);
                return 1;
            case FL_BackSpace:
                if (requested_) {
                    requested_ /= 10;
                    sync_timer();
                    redraw();
                } else previous();
                return 1;
            case FL_Left:
            case FL_Up:
            case FL_Page_Up:
                previous();
                return 1;
            case FL_Home:
                go(deck_.visible_from(0));
                return 1;
            case FL_End:
                go(deck_.visible_before(deck_.slides.size()));
                return 1;
            case 'b':
            case 'B':
                show_screen(Screen::Black);
                return 1;
            case 'w':
            case 'W':
                show_screen(Screen::White);
                return 1;
            case 'p':
            case 'P':
                toggle_pause();
                return 1;
            default:
                return 1;
            }
        }
        if (e == FL_PUSH && help_) {
            help_ = false;
            sync_timer();
            redraw();
            return 1;
        }
        if (e == FL_PUSH && !rehearsal_) {
            if (Fl::event_button() == FL_RIGHT_MOUSE) previous();
            else next();
            return 1;
        }
        if (e == FL_FOCUS || e == FL_UNFOCUS) return 1;
        return Fl_Double_Window::handle(e);
    }
};

int audience_monitor(int presenter) {
    int X, Y, W, H;
    Fl::screen_xywh(X, Y, W, H, presenter);
    for (int monitor = 0; monitor < Fl::screen_count(); ++monitor) {
        if (monitor == presenter) continue;
        int x, y, w, h;
        Fl::screen_xywh(x, y, w, h, monitor);
        if (x + w <= X || X + W <= x || y + h <= Y || Y + H <= y) return monitor;
    }
    return -1;
}
} // namespace
void PptWindow::slideshow(bool from_current, bool rehearse, bool presenter) {
    if (!commit_inputs())
        return;
    const size_t start = editor.deck.visible_from(from_current ? editor.current : 0);
    if (start >= editor.deck.slides.size()) {
        message(T("There are no visible slides from this position"));
        return;
    }
    const int local_monitor = Fl::screen_num(x(), y(), w(), h());
    const int audience = presenter ? audience_monitor(local_monitor) : -1;
    if (presenter && audience < 0) {
        message(T("Presenter view needs two extended displays. Use Rehearse slide show on one display."));
        return;
    }
    busy_ = true;
    SlideShow show(editor.deck, start, rehearse, presenter);
    if (rehearse) {
        int X, Y, W, H;
        Fl::screen_work_area(X, Y, W, H, local_monitor);
        const int width = int(fmin(show.w(), fmin(W, fmax(720, W - 32))));
        const int height = int(fmin(show.h(), fmin(H, fmax(440, H - 64))));
        if (presenter) show.size_range(int(fmin(width, 720)), int(fmin(height, 440)), W, H);
        show.resize(X + (W - width) / 2, Y + (H - height) / 2, width, height);
        reliefos_fltk::style(&show);
    }
    if (presenter) show.start_audience(audience);
    show.set_modal();
    show.show();
    if (!rehearse) show.fullscreen();
    show.take_focus();
    show.start_timers();
    while (show.shown())
        Fl::wait();
    editor.current = show.last_index();
    editor.clear_selection();
    notes_page_ = SIZE_MAX;
    busy_ = false;
    changed();
    if (show.display_changed()) message(T("Presenter view ended because the display configuration changed."));
    if (sorter_) thumbs->take_focus();
    else canvas->take_focus();
}
} // namespace rp
