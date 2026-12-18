#ifndef RELIEFOS_OFFICE_PRINTING_H
#define RELIEFOS_OFFICE_PRINTING_H

#include <cairo.h>
#include <cstddef>
#include <string>
#include <vector>

class Fl_Window;

namespace office_print {

struct PrinterMargins {
    double left = 0, top = 0, right = 0, bottom = 0;
};

// Paper dimensions, document margins and hardware margins in PostScript points.
struct Paper {
    double width, height, left, top, right, bottom;
    PrinterMargins printer_margins{};
};

class Document {
public:
    virtual ~Document() = default;
    virtual std::size_t paginate(const Paper &, unsigned layout, unsigned flags, std::string &error) = 0;
    // Preview and print use the same pages, with the origin at the top left.
    virtual bool draw_page(cairo_t *, std::size_t page, std::string &error) = 0;
};

struct Choices {
    std::vector<const char *> layouts;
    unsigned default_layout = 0;
    std::vector<const char *> toggles;
    unsigned default_flags = 0;
    bool landscape = false;
    Paper initial_paper{};
};

void show_dialog(Fl_Window *parent, const char *title, Document &, const Choices &choices = {});

} // namespace office_print

#endif
