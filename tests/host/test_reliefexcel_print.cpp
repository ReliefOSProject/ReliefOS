#include "print.h"
#include <cassert>
#include <cairo-pdf.h>

using namespace rx;

int main(int argc, char **argv) {
    assert(argc == 2);
    Editor editor;
    const uint32_t ledger = editor.book.active_id;
    assert(editor.rename_sheet(ledger, "Ledger"));
    const char *entries[] = {"Column A", "Column B", "Column C"};
    for (int col = 0; col < 3; ++col) assert(editor.set_cell(ledger, 0, col, entries[col]));
    for (int row = 1; row < 7; ++row) {
        assert(editor.set_cell(ledger, row, 0, row == 2 ? "Deleted" : "Keep"));
        assert(editor.set_cell(ledger, row, 1, "=2+5"));
        assert(editor.set_cell(ledger, row, 2, "Print café"));
    }
    assert(editor.merge(ledger, {6, 1, 6, 2}, false, true));
    assert(editor.add_sheet("Summary"));
    const uint32_t summary = editor.book.find_sheet("Summary");
    assert(editor.set_cell(summary, 32, 26, "Summary contents"));
    assert(editor.add_sheet("Blank"));

    const office_print::Paper paper{250, 110, 25, 10, 25, 10};
    SheetPrintDocument document(editor.book, ledger, {1, 1, 4, 1});
    std::string error;
    assert(document.paginate(paper, SheetPrintDocument::CurrentSheet, 0, error) == 4 && error.empty());
    assert(document.paginate(paper, SheetPrintDocument::Selection, 0, error) == 1 && error.empty());
    assert(document.paginate(paper, SheetPrintDocument::EntireWorkbook, 0, error) == 5 && error.empty());
    const unsigned options = SheetPrintDocument::FitWidth | SheetPrintDocument::RepeatFirstRow |
        SheetPrintDocument::Gridlines;
    assert(document.paginate(paper, SheetPrintDocument::CurrentSheet, options, error) == 2);
    assert(editor.set_filter(ledger, {0, 0, 6, 2}, 0, "Keep", 1));
    assert(document.paginate(paper, SheetPrintDocument::CurrentSheet, options, error) == 2);

    const std::string path = std::string(argv[1]) + "/printed-sheet.pdf";
    cairo_surface_t *pdf = cairo_pdf_surface_create(path.c_str(), paper.width, paper.height);
    cairo_t *context = cairo_create(pdf);
    for (size_t i = 0; i < 2; ++i) {
        assert(document.draw_page(context, i, error));
        cairo_show_page(context);
    }
    assert(!document.draw_page(context, 2, error) && !error.empty());
    cairo_destroy(context);
    cairo_surface_finish(pdf);
    assert(cairo_surface_status(pdf) == CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(pdf);

    // A projected row below the first one appears in the same place when drawn onto a preview.
    cairo_surface_t *preview = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 250, 110);
    context = cairo_create(preview);
    cairo_set_source_rgb(context, 1, 1, 1);
    cairo_paint(context);
    assert(document.draw_page(context, 1, error) && error.empty());
    cairo_surface_flush(preview);
    const auto *pixel = reinterpret_cast<const uint32_t *>(cairo_image_surface_get_data(preview));
    assert(pixel[0] == 0xffffffffu);
    bool has_ink = false;
    for (int x = 26; x < 225; ++x)
        for (int y = 11; y < 98; ++y)
            has_ink |= pixel[y * (cairo_image_surface_get_stride(preview) / 4) + x] != 0xffffffffu;
    assert(has_ink);
    cairo_destroy(context);
    cairo_surface_destroy(preview);

    const office_print::Paper invalid{250, 110, 250, 10, 25, 10};
    assert(!document.paginate(invalid, SheetPrintDocument::CurrentSheet, 0, error) && !error.empty());
    SheetPrintDocument huge(editor.book, ledger, {0, 0, MaxRows - 1, MaxCols - 1});
    assert(!huge.paginate(paper, SheetPrintDocument::Selection, options, error) && !error.empty());
}
