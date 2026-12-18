#ifndef RELIEFPPT_PRINT_H
#define RELIEFPPT_PRINT_H
#include "../shared/printing.h"
#include "model.h"
#include <pango/pangocairo.h>

namespace rp {
enum PrintLayout : unsigned { PrintSlides, PrintNotes, PrintTwoUp, PrintFourUp, PrintSixUp };
constexpr unsigned PrintHiddenSlides = 1;

class PrintDocument : public office_print::Document {
    struct Page {
        size_t first_slide, slide_count, first_line = 0, line_count = 0;
        bool continuation = false;
    };
    struct NoteLine {
        PangoLayoutLine *line;
        int top, bottom, baseline;
    };
    const Deck &deck_;
    office_print::Paper paper_{};
    PrintLayout layout_ = PrintSlides;
    Array<size_t> slides_;
    Array<Page> pages_;
    Array<NoteLine> note_lines_;
    PangoContext *context_ = nullptr;
    PangoLayout *notes_ = nullptr;
    size_t notes_slide_ = SIZE_MAX;

    double content_width() const { return paper_.width - paper_.left - paper_.right; }
    double content_height() const { return paper_.height - paper_.top - paper_.bottom; }
    double notes_start(bool continuation) const;
    bool load_notes(size_t slide);
    bool paginate_notes(size_t slide_index);
    bool draw_slide_in(cairo_t *, size_t slide, double x, double y, double w, double h,
                       std::string &error);
    bool draw_notes(cairo_t *, const Page &, std::string &error);
    void label(cairo_t *, const char *, double x, double y);
public:
    explicit PrintDocument(const Deck &deck) : deck_(deck) {}
    ~PrintDocument() override;
    PrintDocument(const PrintDocument &) = delete;
    PrintDocument &operator=(const PrintDocument &) = delete;
    size_t paginate(const office_print::Paper &, unsigned layout, unsigned flags,
                    std::string &error) override;
    bool draw_page(cairo_t *, size_t page, std::string &error) override;
};
} // namespace rp
#endif
