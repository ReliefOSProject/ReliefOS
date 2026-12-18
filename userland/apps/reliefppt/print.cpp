#include "print.h"
#include "../fltk_support.h"
#include "render.h"
#include <FL/Fl_RGB_Image.H>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

namespace rp {
namespace {
constexpr double Gap = 16, LabelHeight = 16;
constexpr size_t MaxPrintPages = 4096;

void set_font(PangoLayout *layout, double size) {
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, "Liberation Sans,Noto Sans CJK SC,sans-serif");
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
}

bool valid_paper(const office_print::Paper &paper) {
    return std::isfinite(paper.width) && std::isfinite(paper.height) &&
        paper.left >= 0 && paper.top >= 0 && paper.right >= 0 && paper.bottom >= 0 &&
        paper.width - paper.left - paper.right >= 90 && paper.height - paper.top - paper.bottom >= 90 &&
        paper.width <= 4000 && paper.height <= 4000;
}
} // namespace

PrintDocument::~PrintDocument() {
    if (notes_) g_object_unref(notes_);
    if (context_) g_object_unref(context_);
}

double PrintDocument::notes_start(bool continuation) const {
    return paper_.top + LabelHeight + (continuation ? 0 : content_height() * .40 + Gap);
}

bool PrintDocument::load_notes(size_t slide) {
    if (notes_slide_ == slide) return true;
    notes_slide_ = SIZE_MAX;
    note_lines_.clear();
    const Text &text = deck_.slides[slide].notes;
    if (!text.empty()) {
        if (!notes_) notes_ = pango_layout_new(context_);
        set_font(notes_, 11);
        pango_layout_set_width(notes_, int(content_width() * PANGO_SCALE));
        pango_layout_set_wrap(notes_, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_spacing(notes_, 2 * PANGO_SCALE);
        pango_layout_set_text(notes_, text.c_str(), int(text.size()));
        PangoLayoutIter *it = pango_layout_get_iter(notes_);
        bool ok;
        do {
            NoteLine line{pango_layout_iter_get_line_readonly(it), 0, 0,
                          pango_layout_iter_get_baseline(it)};
            pango_layout_iter_get_line_yrange(it, &line.top, &line.bottom);
            ok = note_lines_.push(line);
        } while (ok && pango_layout_iter_next_line(it));
        pango_layout_iter_free(it);
        if (!ok) return false;
    }
    notes_slide_ = slide;
    return true;
}

bool PrintDocument::paginate_notes(size_t slide_index) {
    if (!load_notes(slides_[slide_index])) return false;
    size_t first = 0;
    bool continuation = false;
    do {
        const int available = int((paper_.height - paper_.bottom - notes_start(continuation)) * PANGO_SCALE);
        size_t end = first;
        while (end < note_lines_.size() && note_lines_[end].bottom - note_lines_[first].top <= available)
            ++end;
        if ((continuation && end == first) || pages_.size() >= MaxPrintPages ||
            !pages_.push({slide_index, 1, first, end - first, continuation}))
            return false;
        first = end;
        continuation = true;
    } while (first < note_lines_.size());
    return true;
}

size_t PrintDocument::paginate(const office_print::Paper &paper, unsigned layout, unsigned flags,
                              std::string &error) {
    error.clear();
    pages_.clear();
    slides_.clear();
    notes_slide_ = SIZE_MAX;
    if (layout > PrintSixUp || !valid_paper(paper)) {
        error = T("The selected paper has too little printable space");
        return 0;
    }
    Text validation;
    if (!deck_.validate(validation)) {
        error = T(validation.c_str());
        return 0;
    }
    paper_ = paper;
    layout_ = static_cast<PrintLayout>(layout);
    if (!context_) {
        context_ = pango_font_map_create_context(pango_cairo_font_map_get_default());
        pango_cairo_context_set_resolution(context_, 72);
    }
    bool ok = slides_.reserve(deck_.slides.size());
    for (size_t i = 0; ok && i < deck_.slides.size(); ++i) {
        if (!deck_.slides[i].hidden || (flags & PrintHiddenSlides))
            ok = slides_.push(i);
    }
    if (ok && slides_.empty()) {
        error = T("There are no visible slides");
        return 0;
    }
    const unsigned per_page[] = {1, 1, 2, 4, 6};
    const size_t step = per_page[layout_];
    for (size_t i = 0; ok && i < slides_.size(); i += step) {
        ok = layout_ == PrintNotes ? paginate_notes(i)
                                    : pages_.push({i, std::min(step, slides_.size() - i)});
    }
    if (!ok) {
        pages_.clear();
        error = T("Could not lay out the presentation for printing");
    }
    return pages_.size();
}

bool PrintDocument::draw_slide_in(cairo_t *cr, size_t slide, double x, double y,
                                  double width, double height, std::string &error) {
    const double scale = std::min(width / deck_.width, height / deck_.height);
    const double fitted_width = deck_.width * scale, fitted_height = deck_.height * scale;
    x += (width - fitted_width) / 2;
    y += (height - fitted_height) / 2;
    // The FLTK renderer supplies 144 DPI slide artwork to both preview and print.
    const float raster_scale = static_cast<float>(
        std::clamp(2 * scale, 1.0 / std::min(deck_.width, deck_.height),
                   4000.0 / std::max(deck_.width, deck_.height)));
    Text problem;
    std::unique_ptr<Fl_RGB_Image> image(render_slide_image(deck_, slide, raster_scale, problem));
    if (!image || image->d() < 3) {
        error = T(problem.empty() ? "Could not render the slide image" : problem.c_str());
        return false;
    }
    const int w = image->w(), h = image->h(), channels = image->d();
    const int source_stride = image->ld() ? image->ld() : w * channels;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        error = T("Not enough memory to draw the image");
        return false;
    }
    unsigned char *pixels = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    for (int row = 0; row < h; ++row) {
        const unsigned char *source = image->array + size_t(row) * source_stride;
        auto *target = reinterpret_cast<uint32_t *>(pixels + size_t(row) * stride);
        for (int column = 0; column < w; ++column, source += channels)
            target[column] = uint32_t(source[0]) << 16 | uint32_t(source[1]) << 8 | source[2];
    }
    cairo_surface_mark_dirty(surface);
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, fitted_width / w, fitted_height / h);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_surface_destroy(surface);
    return true;
}

void PrintDocument::label(cairo_t *cr, const char *text, double x, double y) {
    PangoLayout *caption = pango_layout_new(context_);
    set_font(caption, 10);
    pango_layout_set_text(caption, text, -1);
    cairo_set_source_rgb(cr, .15, .15, .15);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, caption);
    g_object_unref(caption);
}

bool PrintDocument::draw_notes(cairo_t *cr, const Page &page, std::string &error) {
    const size_t slide = slides_[page.first_slide];
    char caption[128];
    std::snprintf(caption, sizeof(caption), page.continuation ? T("Slide %zu (continued)") : T("Slide %zu"),
                  slide + 1);
    label(cr, caption, paper_.left, paper_.top);
    if (!page.continuation &&
        !draw_slide_in(cr, slide, paper_.left, paper_.top + LabelHeight, content_width(),
                       content_height() * .40, error))
        return false;
    if (!page.line_count) return true;
    if (!load_notes(slide) || page.first_line > note_lines_.size() ||
        page.line_count > note_lines_.size() - page.first_line) {
        error = T("Could not lay out the presentation for printing");
        return false;
    }
    const double top = notes_start(page.continuation);
    const double height = paper_.height - paper_.bottom - top;
    const int origin = note_lines_[page.first_line].top;
    cairo_save(cr);
    cairo_rectangle(cr, paper_.left, top, content_width(), height);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, .08, .08, .08);
    for (size_t i = page.first_line; i < page.first_line + page.line_count; ++i) {
        const NoteLine &line = note_lines_[i];
        PangoRectangle logical{};
        pango_layout_line_get_extents(line.line, nullptr, &logical);
        const bool rtl = pango_layout_line_get_resolved_direction(line.line) == PANGO_DIRECTION_RTL;
        const double x = rtl ? content_width() - double(logical.width) / PANGO_SCALE : 0;
        cairo_move_to(cr, paper_.left + x, top + double(line.baseline - origin) / PANGO_SCALE);
        pango_cairo_show_layout_line(cr, line.line);
    }
    cairo_restore(cr);
    return true;
}

bool PrintDocument::draw_page(cairo_t *cr, size_t index, std::string &error) {
    error.clear();
    if (index >= pages_.size()) {
        error = T("The requested print page is outside the presentation");
        return false;
    }
    const Page &page = pages_[index];
    bool ok = true;
    if (layout_ == PrintNotes) {
        ok = draw_notes(cr, page, error);
    } else if (layout_ == PrintSlides) {
        ok = draw_slide_in(cr, slides_[page.first_slide], paper_.left, paper_.top,
                           content_width(), content_height(), error);
    } else {
        const bool landscape = content_width() >= content_height();
        const unsigned columns = layout_ == PrintTwoUp ? (landscape ? 2 : 1)
            : layout_ == PrintSixUp && landscape ? 3 : 2;
        const unsigned rows = layout_ == PrintTwoUp ? (landscape ? 1 : 2)
            : layout_ == PrintSixUp && !landscape ? 3 : 2;
        const double w = (content_width() - (columns - 1) * Gap) / columns;
        const double h = (content_height() - (rows - 1) * Gap) / rows;
        for (size_t i = 0; ok && i < page.slide_count; ++i) {
            const size_t slide = slides_[page.first_slide + i];
            const double x = paper_.left + (i % columns) * (w + Gap);
            const double y = paper_.top + (i / columns) * (h + Gap);
            ok = draw_slide_in(cr, slide, x, y, w, h - LabelHeight, error);
            char number[20];
            std::snprintf(number, sizeof(number), "%zu", slide + 1);
            label(cr, number, x, y + h - LabelHeight);
        }
    }
    if (ok && cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
        error = T("Could not render the print page");
        ok = false;
    }
    return ok;
}
} // namespace rp
