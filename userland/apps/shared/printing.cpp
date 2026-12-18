#include "printing.h"
#include "print_cups.h"
#include "print_render.h"

#include <cups/cups.h>
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Image.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Spinner.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <libintl.h>
#include <memory>
#include <thread>
#include <unistd.h>

#define T(text) gettext(text)

namespace office_print {
namespace {
constexpr double A4Width = 210.0 * 72.0 / 25.4;
constexpr double A4Height = 297.0 * 72.0 / 25.4;
constexpr double MinimumMargin = 18;

void add_choice(Fl_Choice &choice, const char *label) {
    // replace() sets a literal menu label, preserving '/' in queue names.
    choice.add(" ");
    choice.replace(choice.size() - 2, label);
}

void label_above(Fl_Widget &widget) { widget.align(FL_ALIGN_TOP_LEFT); }

const char *side_label(const std::string &value) {
    if (value == "one-sided") return T("One-sided");
    if (value == "two-sided-long-edge") return T("Two-sided, long edge");
    if (value == "two-sided-short-edge") return T("Two-sided, short edge");
    return value.c_str();
}

const char *color_label(const std::string &value) {
    if (value == "auto") return T("Automatic");
    if (value == "color") return T("Color");
    if (value == "monochrome" || value == "bi-level") return T("Monochrome");
    return value.c_str();
}

class Preview : public Fl_Widget {
    Document &document;
    Paper paper{};
    std::size_t page = 0;
    bool valid = false;
    bool dirty = true;
    std::vector<unsigned char> pixels;
    int image_width = 0, image_height = 0;
    std::string error;

    bool render() {
        const double scale = std::min(double(w() - 30) / paper.width, double(h() - 30) / paper.height);
        image_width = std::max(1, int(std::ceil(paper.width * scale)));
        image_height = std::max(1, int(std::ceil(paper.height * scale)));
        cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, image_width, image_height);
        cairo_t *context = cairo_create(surface);
        cairo_set_source_rgb(context, 1, 1, 1);
        cairo_paint(context);
        cairo_scale(context, scale, scale);
        error.clear();
        bool ok = document.draw_page(context, page, error) && cairo_status(context) == CAIRO_STATUS_SUCCESS;
        cairo_destroy(context);
        cairo_surface_flush(surface);
        ok = ok && cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS;
        if (ok) {
            pixels.resize(std::size_t(image_width) * image_height * 3);
            const unsigned char *source = cairo_image_surface_get_data(surface);
            const int stride = cairo_image_surface_get_stride(surface);
            for (int row = 0; row < image_height; ++row) {
                const auto *line = reinterpret_cast<const unsigned int *>(source + row * stride);
                for (int column = 0; column < image_width; ++column) {
                    unsigned char *target = pixels.data() + (std::size_t(row) * image_width + column) * 3;
                    target[0] = static_cast<unsigned char>(line[column] >> 16);
                    target[1] = static_cast<unsigned char>(line[column] >> 8);
                    target[2] = static_cast<unsigned char>(line[column]);
                }
            }
        } else {
            pixels.clear();
            if (error.empty()) error = T("Could not render the print preview.");
        }
        cairo_surface_destroy(surface);
        dirty = false;
        return ok;
    }

public:
    Preview(int x, int y, int width, int height, Document &source)
        : Fl_Widget(x, y, width, height), document(source) {}

    void set_page(const Paper &value, std::size_t index, bool available) {
        paper = value;
        page = index;
        valid = available;
        dirty = true;
        redraw();
    }

    void resize(int x, int y, int width, int height) override {
        Fl_Widget::resize(x, y, width, height);
        dirty = true;
    }

    void draw() override {
        fl_push_clip(x(), y(), w(), h());
        fl_color(fl_rgb_color(180, 180, 180));
        fl_rectf(x(), y(), w(), h());
        if (valid && dirty) render();
        if (valid && !pixels.empty()) {
            const int left = x() + (w() - image_width) / 2;
            const int top = y() + (h() - image_height) / 2;
            fl_color(FL_DARK3);
            fl_rectf(left + 3, top + 3, image_width, image_height);
            Fl_RGB_Image image(pixels.data(), image_width, image_height, 3);
            image.draw(left, top);
        } else {
            fl_color(FL_FOREGROUND_COLOR);
            fl_font(FL_HELVETICA, 14);
            fl_draw(valid ? error.c_str() : T("No pages to preview"), x() + 20, y() + 20,
                    w() - 40, h() - 40, FL_ALIGN_CENTER | FL_ALIGN_WRAP);
        }
        fl_pop_clip();
    }
};

class PrintDialog : public Fl_Double_Window {
    Document &document;
    const Choices &settings;
    std::string job_title;
    std::vector<Destination> destinations;
    PrinterOptions capabilities;
    std::vector<PaperSize> papers;
    Paper current_paper{};
    std::size_t page_count = 0, preview_page = 0;
    bool ready = false, busy = false, rendering = false, cancelled = false;
    Fl_Choice printer{20, 40, 280, 28, T("Printer")};
    Fl_Button refresh{310, 40, 80, 28, T("Refresh")};
    Fl_Input address{20, 98, 280, 28, T("IPP printer address")};
    Fl_Button add{310, 98, 80, 28, T("Add")};
    Fl_Choice media{20, 156, 175, 28, T("Paper")};
    Fl_Choice orientation{210, 156, 180, 28, T("Orientation")};
    Fl_Choice duplex{20, 214, 175, 28, T("Sides")};
    Fl_Choice color{210, 214, 180, 28, T("Color")};
    Fl_Spinner copies{20, 272, 90, 28, T("Copies")};
    Fl_Input range{130, 272, 260, 28, T("Pages (blank for all)")};
    Fl_Choice layout{20, 330, 370, 28, T("Print layout")};
    std::vector<Fl_Check_Button *> toggles;
    Preview preview;
    Fl_Button previous{420, 558, 70, 28, T("Previous")};
    Fl_Box page_label{500, 558, 300, 28};
    Fl_Button next{810, 558, 70, 28, T("Next")};
    Fl_Box status{20, 598, 680, 36};
    Fl_Button cancel{710, 602, 80, 30, T("Cancel")};
    Fl_Button print{800, 602, 80, 30, T("Print")};

    void say(const std::string &message) {
        status.copy_label(message.c_str());
        status.redraw();
    }

    void enable_controls(bool enabled) {
        for (Fl_Widget *widget : std::initializer_list<Fl_Widget *>{&printer, &refresh, &address, &add, &media,
                                  &orientation, &duplex, &color, &copies, &range, &layout}) {
            if (enabled) widget->activate();
            else widget->deactivate();
        }
        for (Fl_Widget *widget : toggles) {
            if (enabled) widget->activate();
            else widget->deactivate();
        }
        if (enabled && settings.layouts.empty()) layout.deactivate();
        if (enabled && ready && page_count) print.activate();
        else print.deactivate();
    }

    void work(const char *message, const std::function<void()> &operation) {
        busy = true;
        enable_controls(false);
        cancel.deactivate();
        say(message);
        Fl::flush();
        std::atomic<bool> done{false};
        std::thread worker([&] {
            operation();
            done.store(true, std::memory_order_release);
        });
        while (!done.load(std::memory_order_acquire)) Fl::wait(.03);
        worker.join();
        busy = false;
        cancel.activate();
        enable_controls(true);
    }

    static void refresh_cb(Fl_Widget *, void *data) { static_cast<PrintDialog *>(data)->discover(); }
    static void printer_cb(Fl_Widget *, void *data) { static_cast<PrintDialog *>(data)->load_printer(); }
    static void add_cb(Fl_Widget *, void *data) { static_cast<PrintDialog *>(data)->add_address(); }
    static void reflow_cb(Fl_Widget *, void *data) { static_cast<PrintDialog *>(data)->reflow(); }
    static void print_cb(Fl_Widget *, void *data) { static_cast<PrintDialog *>(data)->submit(); }
    static void close_cb(Fl_Widget *, void *data) {
        auto &dialog = *static_cast<PrintDialog *>(data);
        if (dialog.rendering) dialog.cancelled = true;
        else if (!dialog.busy) dialog.hide();
    }
    static void page_cb(Fl_Widget *widget, void *data) {
        auto &dialog = *static_cast<PrintDialog *>(data);
        if (dialog.busy || !dialog.page_count) return;
        if (widget == &dialog.previous && dialog.preview_page) --dialog.preview_page;
        if (widget == &dialog.next && dialog.preview_page + 1 < dialog.page_count) ++dialog.preview_page;
        dialog.update_preview();
    }

    void default_papers() {
        papers = {{"iso_a4_210x297mm", "A4", {A4Width, A4Height, 18, 18, 18, 18}},
                  {"na_letter_8.5x11in", "Letter", {612, 792, 18, 18, 18, 18}}};
        const Paper &initial = settings.initial_paper;
        if (initial.width > 0 && initial.height > 0) {
            papers.insert(papers.begin(), {"", T("Document paper size"), initial});
        }
    }

    void fill_media() {
        media.clear();
        int selected = 0;
        const Paper &initial = settings.initial_paper;
        bool matched = false;
        for (std::size_t index = 0; index < papers.size(); ++index) {
            add_choice(media, papers[index].label.c_str());
            const Paper &paper = papers[index].paper;
            const bool same_size = std::fabs(std::min(paper.width, paper.height) - std::min(initial.width, initial.height)) < 1 &&
                                   std::fabs(std::max(paper.width, paper.height) - std::max(initial.width, initial.height)) < 1;
            if (same_size) { selected = int(index); matched = true; }
            else if (!matched && papers[index].name == capabilities.default_media) selected = int(index);
        }
        media.value(selected);
    }

    void fill_keywords(Fl_Choice &choice, const std::vector<std::string> &values, const std::string &preferred,
                       const char *(*label)(const std::string &)) {
        choice.clear();
        int selected = 0;
        if (values.empty()) add_choice(choice, T("Printer default"));
        for (std::size_t index = 0; index < values.size(); ++index) {
            add_choice(choice, label(values[index]));
            if (values[index] == preferred) selected = int(index);
        }
        choice.value(selected);
    }

    void discover() {
        const std::string selected = printer.value() >= 0 && std::size_t(printer.value()) < destinations.size() ?
                                     destinations[printer.value()].name : "";
        std::string error;
        work(T("Finding printers..."), [&] { destinations = find_printers(error); });
        printer.clear();
        int index = 0;
        for (std::size_t i = 0; i < destinations.size(); ++i) {
            add_choice(printer, destinations[i].label.c_str());
            if (destinations[i].name == selected) index = int(i);
        }
        printer.value(destinations.empty() ? -1 : index);
        if (!destinations.empty()) load_printer();
        else {
            ready = false;
            capabilities = {};
            default_papers();
            fill_media();
            fill_keywords(duplex, {}, "", side_label);
            fill_keywords(color, {}, "", color_label);
            copies.range(1, 1);
            copies.value(1);
            reflow();
            say(error.empty() ? T("No printers found. Enter an IPP address or configure a CUPS printer.") : error);
        }
    }

    void load_printer() {
        const int index = printer.value();
        if (index < 0 || std::size_t(index) >= destinations.size()) return;
        ready = false;
        std::string error;
        PrinterOptions result;
        work(T("Reading printer capabilities..."), [&] {
            ready = get_printer_options(destinations[index], result, error);
        });
        capabilities = std::move(result);
        papers = capabilities.media;
        if (papers.empty()) {
            ready = false;
            default_papers();
            if (error.empty()) error = T("The printer did not report any supported paper sizes.");
        }
        fill_media();
        fill_keywords(duplex, capabilities.sides, capabilities.default_sides, side_label);
        fill_keywords(color, capabilities.colors, capabilities.default_color, color_label);
        copies.range(capabilities.min_copies, capabilities.max_copies);
        copies.value(capabilities.default_copies);
        reflow();
        if (!error.empty()) say(error);
    }

    void add_address() {
        const std::string uri = address.value();
        Destination dest;
        std::string error;
        bool ok = false;
        work(T("Connecting to the IPP printer..."), [&] { ok = add_ipp_printer(uri, dest, error); });
        if (!ok) { say(error); return; }
        auto entry = std::find_if(destinations.begin(), destinations.end(), [&dest](const Destination &value) {
            return value.name == dest.name && value.instance == dest.instance;
        });
        if (entry == destinations.end()) {
            destinations.push_back(std::move(dest));
            add_choice(printer, destinations.back().label.c_str());
            printer.value(int(destinations.size() - 1));
        } else printer.value(int(entry - destinations.begin()));
        load_printer();
    }

    void update_preview() {
        if (page_count) preview_page = std::min(preview_page, page_count - 1);
        else preview_page = 0;
        preview.set_page(current_paper, preview_page, page_count != 0);
        char text[128];
        std::snprintf(text, sizeof(text), T("Page %zu of %zu"), page_count ? preview_page + 1 : 0, page_count);
        page_label.copy_label(text);
        if (preview_page) previous.activate(); else previous.deactivate();
        if (preview_page + 1 < page_count) next.activate(); else next.deactivate();
    }

    void reflow() {
        if (media.value() < 0 || std::size_t(media.value()) >= papers.size()) return;
        current_paper = papers[media.value()].paper;
        if (orientation.value() == 1 && current_paper.width < current_paper.height) {
            const Paper original = current_paper;
            current_paper = {original.height, original.width, original.bottom, original.left,
                             original.top, original.right};
        } else if (orientation.value() == 0 && current_paper.width > current_paper.height) {
            const Paper original = current_paper;
            current_paper = {original.height, original.width, original.top, original.right,
                             original.bottom, original.left};
        }
        if (ready) current_paper.printer_margins = {current_paper.left, current_paper.top,
                                                   current_paper.right, current_paper.bottom};
        const Paper &minimum = settings.initial_paper;
        current_paper.left = std::max(current_paper.left, minimum.width > 0 ? minimum.left : MinimumMargin);
        current_paper.top = std::max(current_paper.top, minimum.width > 0 ? minimum.top : MinimumMargin);
        current_paper.right = std::max(current_paper.right, minimum.width > 0 ? minimum.right : MinimumMargin);
        current_paper.bottom = std::max(current_paper.bottom, minimum.width > 0 ? minimum.bottom : MinimumMargin);
        unsigned flags = 0;
        for (std::size_t i = 0; i < toggles.size(); ++i) if (toggles[i]->value()) flags |= 1u << i;
        std::string error;
        page_count = document.paginate(current_paper, std::max(0, layout.value()), flags, error);
        update_preview();
        if (ready && page_count) print.activate(); else print.deactivate();
        say(error.empty() ? (ready ? T("Ready to print") : T("Choose a printer to print.")) : error);
    }

    void submit() {
        if (!ready || busy || !page_count || printer.value() < 0) return;
        std::string error;
        std::vector<std::size_t> pages;
        if (!select_pages(range.value(), page_count, pages, error)) { say(error); range.take_focus(); return; }
        char temporary[1024];
        const int fd = cupsTempFd(temporary, sizeof(temporary));
        if (fd < 0) { say(T("Could not create the temporary print document.")); return; }
        // POSIX unlink keeps the open file private and guarantees cleanup on exit.
        if (::unlink(temporary)) {
            ::close(fd);
            say(T("Could not secure the temporary print document."));
            return;
        }
        std::unique_ptr<FILE, decltype(&std::fclose)> file(::fdopen(fd, "w+b"), std::fclose);
        if (!file) { ::close(fd); say(T("Could not open the temporary print document.")); return; }
        cancelled = false;
        busy = rendering = true;
        // A draw callback may use FLTK fonts and images, so rendering remains on
        // the UI thread. Page boundaries pump events and support cancellation.
        enable_controls(false);
        const bool rendered = render_pdf(file.get(), document, current_paper, pages, error,
            [&](std::size_t index, std::size_t total) {
                char text[128];
                std::snprintf(text, sizeof(text), T("Preparing page %zu of %zu..."), index + 1, total);
                say(text);
                Fl::check();
                return !cancelled;
            });
        busy = rendering = false;
        enable_controls(true);
        if (!rendered) { say(error); return; }
        JobOptions job;
        job.media = papers[media.value()].name;
        job.copies = int(copies.value());
        if (duplex.value() >= 0 && std::size_t(duplex.value()) < capabilities.sides.size())
            job.sides = capabilities.sides[duplex.value()];
        if (color.value() >= 0 && std::size_t(color.value()) < capabilities.colors.size())
            job.color = capabilities.colors[color.value()];
        int id = 0;
        work(T("Submitting the document to CUPS..."), [&] {
            id = queue_pdf(destinations[printer.value()], job_title.c_str(), job, file.get(), error);
        });
        if (!id) { say(error); return; }
        fl_message(T("Print job %d was submitted to CUPS."), id);
        hide();
    }

public:
    PrintDialog(Document &source, const char *title, const Choices &options)
        : Fl_Double_Window(900, 650, T("Print")), document(source), settings(options),
          job_title(title && *title ? title : T("Untitled")), preview(420, 20, 460, 520, source) {
        // Member widgets attach to this window during construction.
        for (Fl_Widget *widget : std::initializer_list<Fl_Widget *>{&printer, &address, &media, &orientation,
                                  &duplex, &color, &copies, &range, &layout}) label_above(*widget);
        add_choice(orientation, T("Portrait"));
        add_choice(orientation, T("Landscape"));
        orientation.value(options.landscape || options.initial_paper.width > options.initial_paper.height ? 1 : 0);
        copies.type(FL_INT_INPUT);
        copies.step(1);
        copies.range(1, 1);
        copies.value(1);
        range.tooltip(T("Leave blank for all pages, or enter 1,3-5."));
        address.tooltip("ipp://printer.local/ipp/print");
        for (const char *entry : options.layouts) add_choice(layout, entry);
        if (options.layouts.empty()) add_choice(layout, T("Document"));
        layout.value(int(options.default_layout < options.layouts.size() ? options.default_layout : 0));
        const std::size_t count = std::min<std::size_t>(options.toggles.size(), 6);
        for (std::size_t i = 0; i < count; ++i) {
            auto *toggle = new Fl_Check_Button(20, 378 + int(i) * 28, 370, 26, options.toggles[i]);
            toggle->value((options.default_flags & (1u << i)) != 0);
            toggle->callback(reflow_cb, this);
            toggles.push_back(toggle);
        }
        status.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        status.labelsize(13);
        status.copy_label(T("Finding printers..."));
        printer.callback(printer_cb, this);
        refresh.callback(refresh_cb, this);
        add.callback(add_cb, this);
        for (Fl_Widget *widget : std::initializer_list<Fl_Widget *>{&media, &orientation, &layout}) widget->callback(reflow_cb, this);
        cancel.callback(close_cb, this);
        callback(close_cb, this);
        print.callback(print_cb, this);
        previous.callback(page_cb, this);
        next.callback(page_cb, this);
        end();
        set_modal();
        print.deactivate();
    }

    void run(Fl_Window *parent) {
        if (parent) position(std::max(0, parent->x() + (parent->w() - w()) / 2),
                             std::max(0, parent->y() + (parent->h() - h()) / 2));
        show();
        Fl::flush();
        discover();
        while (shown()) Fl::wait();
    }
};
} // namespace

void show_dialog(Fl_Window *parent, const char *title, Document &document, const Choices &choices) {
    PrintDialog dialog(document, title, choices);
    dialog.run(parent);
}
} // namespace office_print
