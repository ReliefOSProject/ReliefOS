#include "print_render.h"
#include <cairo-pdf.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <limits>
#include <libintl.h>

#define T(text) gettext(text)

namespace office_print {
namespace {
void skip_spaces(const char *&text) {
    while (std::isspace(static_cast<unsigned char>(*text))) ++text;
}

bool page_number(const char *&text, std::size_t &number) {
    skip_spaces(text);
    number = 0;
    const char *start = text;
    while (*text >= '0' && *text <= '9') {
        const unsigned digit = unsigned(*text++ - '0');
        if (number > (std::numeric_limits<std::size_t>::max() - digit) / 10) return false;
        number = number * 10 + digit;
    }
    skip_spaces(text);
    return text != start && number > 0;
}

cairo_status_t write_pdf(void *closure, const unsigned char *data, unsigned length) {
    auto *file = static_cast<FILE *>(closure);
    while (length) {
        const std::size_t written = std::fwrite(data, 1, length, file);
        if (!written) return CAIRO_STATUS_WRITE_ERROR;
        data += written;
        length -= static_cast<unsigned>(written);
    }
    return CAIRO_STATUS_SUCCESS;
}
} // namespace

bool select_pages(const char *range, std::size_t count, std::vector<std::size_t> &pages, std::string &error) {
    error.clear();
    pages.clear();
    if (!count) {
        error = T("There are no pages to print.");
        return false;
    }
    const char *at = range ? range : "";
    skip_spaces(at);
    if (!*at) {
        pages.reserve(count);
        for (std::size_t page = 0; page < count; ++page) pages.push_back(page);
        return true;
    }
    std::vector<std::pair<std::size_t, std::size_t>> intervals;
    while (*at) {
        std::size_t first = 0, last = 0;
        if (!page_number(at, first)) break;
        last = first;
        if (*at == '-') {
            ++at;
            if (!page_number(at, last)) break;
        }
        if (first > last || last > count) break;
        intervals.emplace_back(first - 1, last - 1);
        if (!*at) {
            std::sort(intervals.begin(), intervals.end());
            for (const auto &interval : intervals) {
                const std::size_t start = pages.empty() ? interval.first : std::max(interval.first, pages.back() + 1);
                for (std::size_t page = start; page <= interval.second; ++page) pages.push_back(page);
            }
            return true;
        }
        if (*at != ',') break;
        ++at;
        skip_spaces(at);
        if (!*at) break;
    }
    error = T("Enter valid page numbers, such as 1,3-5, within the document.");
    return false;
}

bool render_pdf(FILE *file, Document &document, const Paper &paper, const std::vector<std::size_t> &pages,
                std::string &error, const std::function<bool(std::size_t, std::size_t)> &progress) {
    error.clear();
    if (!file || pages.empty() || !std::isfinite(paper.width) || !std::isfinite(paper.height) ||
        paper.width <= 0 || paper.height <= 0) {
        error = T("Invalid print document or paper size.");
        return false;
    }
    cairo_surface_t *surface = cairo_pdf_surface_create_for_stream(write_pdf, file, paper.width, paper.height);
    cairo_t *context = cairo_create(surface);
    bool ok = true;
    for (std::size_t index = 0; index < pages.size(); ++index) {
        if (progress && !progress(index, pages.size())) {
            error = T("Printing cancelled.");
            ok = false;
            break;
        }
        cairo_save(context);
        cairo_set_source_rgb(context, 1, 1, 1);
        cairo_paint(context);
        ok = document.draw_page(context, pages[index], error);
        cairo_restore(context);
        if (!ok) break;
        cairo_show_page(context);
        if (cairo_status(context) != CAIRO_STATUS_SUCCESS) { ok = false; break; }
    }
    const cairo_status_t drawing = cairo_status(context);
    cairo_destroy(context);
    cairo_surface_finish(surface);
    const cairo_status_t output = cairo_surface_status(surface);
    cairo_surface_destroy(surface);
    if (drawing != CAIRO_STATUS_SUCCESS || output != CAIRO_STATUS_SUCCESS || std::fflush(file)) ok = false;
    if (!ok && error.empty()) {
        error = T("Could not render the print document.");
        const cairo_status_t status = drawing != CAIRO_STATUS_SUCCESS ? drawing : output;
        if (status != CAIRO_STATUS_SUCCESS) error += std::string("\n") + cairo_status_to_string(status);
        else if (errno) error += std::string("\n") + std::strerror(errno);
    }
    return ok;
}
} // namespace office_print
