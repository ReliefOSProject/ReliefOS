#ifndef RELIEFOS_OFFICE_PRINT_RENDER_H
#define RELIEFOS_OFFICE_PRINT_RENDER_H

#include "printing.h"
#include <cstdio>
#include <functional>

namespace office_print {

bool select_pages(const char *range, std::size_t count, std::vector<std::size_t> &pages, std::string &error);
bool render_pdf(FILE *, Document &, const Paper &, const std::vector<std::size_t> &pages,
                std::string &error, const std::function<bool(std::size_t, std::size_t)> &progress = {});

} // namespace office_print
#endif
