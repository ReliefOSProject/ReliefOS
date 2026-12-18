#include "print.h"
#include "formula.h"

#include <algorithm>
#include <cmath>
#include <libintl.h>
#include <pango/pangocairo.h>

#define T(text) gettext(text)

namespace rx {
namespace {

constexpr size_t MaxPrintPages = 1000;
constexpr double ScreenPoint = 72.0 / 96.0;
constexpr double SheetNameHeight = 22;

bool fail(std::string &error, const char *message) {
    error = message;
    return false;
}

bool valid_paper(const office_print::Paper &paper) {
    return std::isfinite(paper.width) && std::isfinite(paper.height) &&
        paper.left >= 0 && paper.right >= 0 && paper.top >= 0 && paper.bottom >= 0 &&
        paper.width - paper.left - paper.right >= 18 &&
        paper.height - paper.top - paper.bottom >= 18;
}

Range used_area(const Sheet &sheet) {
    Range area{MaxRows, MaxCols, -1, -1};
    auto include = [&area](Range range) {
        area.r1 = std::min(area.r1, range.r1);
        area.r2 = std::max(area.r2, range.r2);
        area.c1 = std::min(area.c1, range.c1);
        area.c2 = std::max(area.c2, range.c2);
    };
    for (size_t i = 0; i < sheet.cells.size(); ++i) {
        const Cell &cell = sheet.cells[i];
        include({cell.row, cell.col, cell.row, cell.col});
    }
    for (size_t i = 0; i < sheet.merges.size(); ++i) include(sheet.merges[i]);
    return area;
}

int print_extent(const Array<int> &sizes, int index, int standard) {
    return size_t(index) < sizes.size() && sizes[index] > 0 ? sizes[index] : standard;
}

void color(cairo_t *target, uint32_t rgb) {
    cairo_set_source_rgb(target, ((rgb >> 16) & 255) / 255.0,
                         ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
}

} // namespace

bool SheetPrintDocument::make_bands(const Array<Slot> &slots, double available, int repeat,
                                   Array<Band> &bands) {
    const size_t last = slots.size() - 1;
    for (size_t begin = 0; begin < last;) {
        const double limit = available - (begin ? repeat : 0) + 1e-6;
        size_t end = begin + 1;
        while (end < last && slots[end + 1].start - slots[begin].start <= limit) ++end;
        if (bands.size() == MaxPrintPages || !bands.push({begin, end})) return false;
        begin = end;
    }
    return true;
}

bool SheetPrintDocument::add_sheet(Sheet &sheet, Range area, uint64_t &used_cells, std::string &error) {
    SheetPages layout;
    layout.id = sheet.id;
    int64_t height = 0, width = 0;
    int tallest = 0, widest = 0;
    const Band filter_rows{
        size_t(sheet.filter_enabled && sheet.filter_range.valid() ? sheet.filter_range.r1 : 0),
        size_t(sheet.filter_enabled && sheet.filter_range.valid() ? sheet.filter_range.r2 + 1 : 0)
    };
    if ((!filter_rows.end || sheet.filters.empty()) && area.area() > MaxDenseRange - used_cells)
        return fail(error, T("The print area is too large. Select a smaller cell range."));
    for (int row = area.r1; row <= area.r2; ++row) {
        if (!sheet.filters.empty() && size_t(row) >= filter_rows.begin && size_t(row) < filter_rows.end &&
            !(sheet.filter_header && row == sheet.filter_range.r1)) {
            const Cell *candidate = sheet.get(row, sheet.filters[0].column);
            if (!candidate || candidate->input.empty()) continue;
            for (size_t term = 0; term < sheet.filters.size(); ++term)
                evaluate(book_, sheet.id, row, sheet.filters[term].column);
            if (!sheet.row_visible(row)) continue;
        }
        const int extent = print_extent(sheet.row_heights, row, 26);
        tallest = std::max(tallest, extent);
        if (!layout.rows.push({row, height}))
            return fail(error, T("Not enough memory to paginate the worksheet"));
        height += extent;
    }
    if (layout.rows.empty()) return true;
    const uint64_t cells = uint64_t(layout.rows.size()) * (area.c2 - area.c1 + 1);
    if (cells > MaxDenseRange - used_cells)
        return fail(error, T("The print area is too large. Select a smaller cell range."));
    used_cells += cells;
    for (int col = area.c1; col <= area.c2; ++col) {
        const int extent = print_extent(sheet.column_widths, col, 104);
        widest = std::max(widest, extent);
        if (!layout.columns.push({col, width}))
            return fail(error, T("Not enough memory to paginate the worksheet"));
        width += extent;
    }
    if (!layout.rows.push({area.r2 + 1, height}) || !layout.columns.push({area.c2 + 1, width}))
        return fail(error, T("Not enough memory to paginate the worksheet"));

    const int repeat = (flags_ & RepeatFirstRow) && layout.rows.size() > 2 ? layout.rows[1].start : 0;
    const double page_width = paper_.width - paper_.left - paper_.right;
    const double page_height = paper_.height - paper_.top - paper_.bottom -
        ((flags_ & SheetName) ? SheetNameHeight : 0);
    if (page_height < 18) return fail(error, T("There is too little room between the paper margins"));
    layout.scale = std::min({ScreenPoint, page_width / ((flags_ & FitWidth) ? width : widest),
                             page_height / (tallest + repeat)});
    if (layout.scale < 0.05)
        return fail(error, T("The print area does not fit this paper size"));

    Array<Band> columns, rows;
    if (!make_bands(layout.columns, page_width / layout.scale, 0, columns) ||
        !make_bands(layout.rows, page_height / layout.scale, repeat, rows) ||
        columns.size() * rows.size() > MaxPrintPages - pages_.size())
        return fail(error, T("The workbook would exceed 1,000 pages. Select a smaller print range."));
    const size_t sheet_index = sheets_.size();
    if (!sheets_.push(static_cast<SheetPages &&>(layout)))
        return fail(error, T("Not enough memory to paginate the worksheet"));
    for (size_t row = 0; row < rows.size(); ++row)
        for (size_t col = 0; col < columns.size(); ++col)
            if (!pages_.push({sheet_index, rows[row], columns[col], repeat && row != 0}))
                return fail(error, T("Not enough memory to paginate the worksheet"));
    return true;
}

size_t SheetPrintDocument::paginate(const office_print::Paper &paper, unsigned scope, unsigned flags,
                                   std::string &error) {
    pages_.clear();
    sheets_.clear();
    error.clear();
    if (!valid_paper(paper)) {
        fail(error, T("There is too little room between the paper margins"));
        return 0;
    }
    paper_ = paper;
    flags_ = flags;
    uint64_t used_cells = 0;
    for (size_t i = 0; i < book_.sheets.size(); ++i) {
        Sheet &sheet = book_.sheets[i];
        if (scope != EntireWorkbook && sheet.id != sheet_id_) continue;
        const Range area = scope == Selection ? selection_ : used_area(sheet);
        if (area.valid() && !add_sheet(sheet, area, used_cells, error)) {
            pages_.clear();
            sheets_.clear();
            return 0;
        }
    }
    if (pages_.empty()) fail(error, T("There are no visible cells in the print area"));
    return pages_.size();
}

class SheetPrintDocument::PagePainter {
    struct Fragment {
        const Range *merge;
        Band rows, columns;
    };
    cairo_t *target_;
    PangoLayout *layout_;
    PangoFontDescription *font_;
    Workbook &book_;
    const Sheet &sheet_;
    const SheetPages &slots_;
    bool gridlines_;

    static size_t lower_slot(const Array<Slot> &slots, Band band, int index) {
        return size_t(std::lower_bound(slots.data() + band.begin, slots.data() + band.end, index,
            [](const Slot &slot, int value) { return slot.index < value; }) - slots.data());
    }

    void draw_text(const char *utf8, const Style &style, bool numeric, double x, double y,
                   double width, double height) {
        if (width <= 8 || height <= 2) return;
        pango_font_description_set_absolute_size(font_, style.size * PANGO_SCALE);
        pango_font_description_set_weight(font_, style.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        pango_font_description_set_style(font_, style.italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
        pango_layout_set_font_description(layout_, font_);
        pango_layout_set_text(layout_, utf8, -1);
        pango_layout_set_single_paragraph_mode(layout_, !style.wrap);
        const bool right = style.alignment == Alignment::Right ||
            (style.alignment == Alignment::Auto && numeric);
        const bool center = style.alignment == Alignment::Center;
        // Resolve alignment in cell coordinates while preserving the text's direction.
        pango_layout_set_auto_dir(layout_, FALSE);
        pango_layout_set_alignment(layout_, right ? PANGO_ALIGN_RIGHT :
            (center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT));
        const double available = width - 8;
        const int wrap_width = int(std::min(available * PANGO_SCALE, double(INT_MAX)));
        pango_layout_set_width(layout_, style.wrap ? wrap_width : -1);
        int text_width = 0, text_height = 0;
        pango_layout_get_size(layout_, &text_width, &text_height);
        double adjust = 0;
        if (!style.wrap && (right || center)) {
            adjust = available - text_width / double(PANGO_SCALE);
            if (center) adjust /= 2;
        }
        cairo_save(target_);
        cairo_rectangle(target_, x + 4, y + 1, available, height - 2);
        cairo_clip(target_);
        cairo_move_to(target_, x + 4 + adjust,
            y + std::max(1.0, (height - text_height / double(PANGO_SCALE)) / 2));
        color(target_, style.foreground);
        pango_cairo_show_layout(target_, layout_);
        cairo_restore(target_);
    }

    void draw_cell(int row, int col, bool draw_value, double x, double y, double w, double h) {
        const Cell *cell = sheet_.get(row, col);
        const Style style = cell ? cell->style : Style{};
        Value value;
        const bool entered = cell && !cell->input.empty();
        if (entered) value = evaluate(book_, sheet_.id, row, col);
        uint32_t fill = style.background;
        sheet_.conditional_fill(row, col, value, fill);
        if (fill != 0xffffff) {
            color(target_, fill);
            cairo_rectangle(target_, x, y, w, h);
            cairo_fill(target_);
        }
        if (gridlines_) {
            color(target_, 0xd5d9d5);
            cairo_set_line_width(target_, 0.6);
            cairo_rectangle(target_, x, y, w, h);
            cairo_stroke(target_);
        }
        if (draw_value && entered) {
            const Text text = format_value(value, style);
            draw_text(text.c_str(), style, value.kind == ValueKind::Number, x, y, w, h);
        }
        if (!style.borders) return;
        cairo_set_line_width(target_, 1.1);
        color(target_, style.foreground);
        auto edge = [this](double x1, double y1, double x2, double y2) {
            cairo_move_to(target_, x1, y1);
            cairo_line_to(target_, x2, y2);
        };
        if (style.borders & 1) edge(x, y, x + w, y);
        if (style.borders & 2) edge(x + w, y, x + w, y + h);
        if (style.borders & 4) edge(x, y + h, x + w, y + h);
        if (style.borders & 8) edge(x, y, x, y + h);
        cairo_stroke(target_);
    }

public:
    PagePainter(cairo_t *target, Workbook &book, const Sheet &sheet, const SheetPages &slots, bool lines)
        : target_(target), layout_(pango_cairo_create_layout(target)),
          font_(pango_font_description_new()), book_(book), sheet_(sheet), slots_(slots), gridlines_(lines) {
        pango_font_description_set_family(font_, "Sans");
        pango_layout_set_wrap(layout_, PANGO_WRAP_WORD_CHAR);
    }
    ~PagePainter() {
        pango_font_description_free(font_);
        g_object_unref(layout_);
    }

    void sheet_name(double width) {
        Style heading;
        heading.bold = 1;
        heading.size = 12;
        draw_text(sheet_.name.c_str(), heading, false, -4, 0, width + 4, SheetNameHeight - 4);
    }

    bool draw_band(Band rows, Band columns, int offset, std::string &error) {
        pango_cairo_update_layout(target_, layout_);
        const size_t column_count = columns.end - columns.begin;
        Array<size_t> coverage;
        Array<Fragment> fragments;
        if (!sheet_.merges.empty()) {
            if (!coverage.resize((rows.end - rows.begin) * column_count))
                return fail(error, T("Not enough memory to draw the worksheet"));
            for (size_t i = 0; i < sheet_.merges.size(); ++i) {
                const Range &m = sheet_.merges[i];
                const Band rr{lower_slot(slots_.rows, rows, m.r1),
                              lower_slot(slots_.rows, rows, m.r2 + 1)};
                const Band cc{lower_slot(slots_.columns, columns, m.c1),
                              lower_slot(slots_.columns, columns, m.c2 + 1)};
                if (rr.begin == rr.end || cc.begin == cc.end) continue;
                if (!fragments.push({&m, rr, cc}))
                    return fail(error, T("Not enough memory to draw the worksheet"));
                for (size_t ri = rr.begin; ri < rr.end; ++ri)
                    for (size_t ci = cc.begin; ci < cc.end; ++ci)
                        coverage[(ri - rows.begin) * column_count + ci - columns.begin] = fragments.size();
            }
        }

        const int64_t top = slots_.rows[rows.begin].start, left = slots_.columns[columns.begin].start;
        for (size_t ri = rows.begin; ri < rows.end; ++ri) {
            const Slot row = slots_.rows[ri];
            const double y = row.start - top + offset;
            for (size_t ci = columns.begin; ci < columns.end; ++ci) {
                const Slot col = slots_.columns[ci];
                const double x = col.start - left;
                const size_t covered = coverage.empty() ? 0 :
                    coverage[(ri - rows.begin) * column_count + ci - columns.begin];
                if (!covered) {
                    draw_cell(row.index, col.index, true, x, y, slots_.columns[ci + 1].start - col.start,
                              slots_.rows[ri + 1].start - row.start);
                    continue;
                }
                const Fragment &fragment = fragments[covered - 1];
                if (ri != fragment.rows.begin || ci != fragment.columns.begin) continue;
                const Range &m = *fragment.merge;
                draw_cell(m.r1, m.c1, row.index == m.r1 && col.index == m.c1, x, y,
                          slots_.columns[fragment.columns.end].start - col.start,
                          slots_.rows[fragment.rows.end].start - row.start);
            }
        }
        return true;
    }
};

bool SheetPrintDocument::draw_page(cairo_t *target, size_t index, std::string &error) {
    error.clear();
    if (!target || index >= pages_.size()) return fail(error, T("Print page is out of range"));
    const Page &page = pages_[index];
    const SheetPages &layout = sheets_[page.sheet];
    const Sheet *sheet = book_.sheet(layout.id);
    if (!sheet) return fail(error, T("Worksheet no longer exists"));

    const double width = paper_.width - paper_.left - paper_.right;
    const double height = paper_.height - paper_.top - paper_.bottom;
    cairo_save(target);
    cairo_translate(target, paper_.left, paper_.top);
    cairo_rectangle(target, 0, 0, width, height);
    cairo_clip(target);
    PagePainter painter(target, book_, *sheet, layout, flags_ & Gridlines);
    if (flags_ & SheetName) {
        painter.sheet_name(width);
        cairo_translate(target, 0, SheetNameHeight);
    }
    cairo_scale(target, layout.scale, layout.scale);
    const int heading = page.repeat ? layout.rows[1].start : 0;
    bool ok = (!page.repeat || painter.draw_band({0, 1}, page.columns, 0, error)) &&
        painter.draw_band(page.rows, page.columns, heading, error);
    cairo_restore(target);
    if (!ok) return false;
    return cairo_status(target) == CAIRO_STATUS_SUCCESS ||
        fail(error, T("Could not draw the worksheet print page"));
}

} // namespace rx
