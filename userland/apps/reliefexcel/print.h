#ifndef RELIEFEXCEL_PRINT_H
#define RELIEFEXCEL_PRINT_H

#include "model.h"
#include "../shared/printing.h"

namespace rx {

class SheetPrintDocument : public office_print::Document {
public:
    enum Scope { CurrentSheet, Selection, EntireWorkbook };
    enum Option { FitWidth = 1, RepeatFirstRow = 2, Gridlines = 4, SheetName = 8 };

    SheetPrintDocument(Workbook &book, uint32_t sheet_id, Range selection)
        : book_(book), sheet_id_(sheet_id), selection_(selection) {}
    size_t paginate(const office_print::Paper &, unsigned, unsigned, std::string &) override;
    bool draw_page(cairo_t *, size_t, std::string &) override;

private:
    struct Band { size_t begin, end; };
    struct Slot { int index; int64_t start; };
    struct SheetPages {
        uint32_t id = 0;
        double scale = 0;
        Array<Slot> rows, columns;
    };
    struct Page {
        size_t sheet;
        Band rows, columns;
        bool repeat;
    };
    class PagePainter;

    static bool make_bands(const Array<Slot> &, double, int, Array<Band> &);
    bool add_sheet(Sheet &, Range, uint64_t &, std::string &);
    Workbook &book_;
    uint32_t sheet_id_;
    Range selection_;
    office_print::Paper paper_{};
    unsigned flags_ = 0;
    Array<SheetPages> sheets_;
    Array<Page> pages_;
};

} // namespace rx
#endif
