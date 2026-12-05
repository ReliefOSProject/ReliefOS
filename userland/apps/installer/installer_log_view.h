#ifndef RELIEFOS_INSTALLER_LOG_VIEW_H
#define RELIEFOS_INSTALLER_LOG_VIEW_H

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <libintl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "installer_log.h"

/* Modeless log view: the installer keeps pumping its worker while this window
 * is open. Only the child reader touches the log filesystem. */
class InstallerLogWindow : public Fl_Double_Window {
    installer_log_reader reader_{};
    Fl_Text_Buffer buffer_;
    Fl_Text_Display *display_;
    Fl_Check_Button *follow_;
    Fl_Button *refresh_, *close_;
    const char *path_;

    static void tick(void *opaque)
    {
        auto *view = static_cast<InstallerLogWindow *>(opaque);
        int result = installer_log_reader_step(&view->reader_);
        if (view->shown()) {
            if (result > 0) {
                char *previous = view->buffer_.text();
                bool changed = strcmp(previous, view->reader_.text) != 0;
                free(previous);
                if (changed) {
                    view->buffer_.text(view->reader_.text);
                    if (view->follow_->value()) {
                        view->display_->insert_position(view->buffer_.length());
                        view->display_->show_insert_position();
                    }
                }
            } else if (result < 0) view->show_error(result);
            if (view->follow_->value()) {
                result = installer_log_reader_start(&view->reader_, view->path_);
                if (result < 0) view->show_error(result);
            }
        }
        if (view->shown() || view->reader_.pid > 0) Fl::repeat_timeout(0.1, tick, view);
    }

    void show_error(int error)
    {
        char text[256];
        snprintf(text, sizeof(text), "%s: %s", gettext("Cannot read installer log"), strerror(-error));
        buffer_.text(text);
    }

    static void refresh(Fl_Widget *, void *opaque)
    {
        auto *view = static_cast<InstallerLogWindow *>(opaque);
        view->reader_.refreshed = 0;
        int result = installer_log_reader_start(&view->reader_, view->path_);
        if (result < 0) view->show_error(result);
    }

    static void close_view(Fl_Widget *, void *opaque)
    {
        static_cast<InstallerLogWindow *>(opaque)->hide();
    }

public:
    explicit InstallerLogWindow(const char *path = INSTALLER_LOG_PATH)
        : Fl_Double_Window(800, 460), path_(path)
    {
        installer_log_reader_init(&reader_);
        display_ = new Fl_Text_Display(16, 30, 768, 366, path_);
        display_->align(FL_ALIGN_TOP_LEFT);
        display_->buffer(&buffer_);
        display_->textfont(FL_COURIER);
        display_->textsize(14);
        follow_ = new Fl_Check_Button(16, 410, 290, 34);
        follow_->value(1);
        follow_->callback(refresh, this);
        refresh_ = new Fl_Button(544, 410, 112, 34);
        refresh_->callback(refresh, this);
        close_ = new Fl_Button(672, 410, 112, 34);
        close_->callback(close_view, this);
        callback(close_view, this);
        resizable(display_);
        size_range(560, 300);
        set_non_modal();
        end();
        buffer_.text(gettext("Reading installer log..."));
        int width = Fl::w() - 32, height = Fl::h() - 80;
        if (width < 560) width = 560;
        if (height < 300) height = 300;
        if (width > 800) width = 800;
        if (height > 460) height = 460;
        resize(x(), y(), width, height);
    }

    ~InstallerLogWindow() override
    {
        Fl::remove_timeout(tick, this);
        installer_log_reader_stop(&reader_);
        display_->buffer(nullptr);
    }

    void update_language()
    {
        copy_label(gettext("Installation log"));
        follow_->copy_label(gettext("Follow log"));
        refresh_->copy_label(gettext("Refresh"));
        close_->copy_label(gettext("Close"));
    }

    void show() override
    {
        update_language();
        Fl_Double_Window::show();
        Fl::remove_timeout(tick, this);
        refresh(nullptr, this);
        Fl::add_timeout(0.0, tick, this);
    }

    void hide() override
    {
        Fl_Double_Window::hide();
        installer_log_reader_stop(&reader_);
        Fl::remove_timeout(tick, this);
        if (reader_.pid > 0) Fl::add_timeout(0.1, tick, this);
    }

    int handle(int event) override
    {
        if (event == FL_SHORTCUT && (Fl::event_key() == FL_Escape || Fl::event_key() == FL_F + 4)) {
            hide();
            return 1;
        }
        return Fl_Double_Window::handle(event);
    }
};
#endif
