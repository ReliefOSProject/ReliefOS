#ifndef RELIEFOS_OFFICE_PRINT_CUPS_H
#define RELIEFOS_OFFICE_PRINT_CUPS_H

#include "printing.h"
#include <cstdio>

namespace office_print {

struct Destination {
    std::string name, instance, label, device_uri;
    bool is_default = false;
};

struct PaperSize {
    std::string name, label;
    Paper paper;
};

struct PrinterOptions {
    std::vector<PaperSize> media;
    std::vector<std::string> sides, colors;
    std::string default_media, default_sides, default_color;
    int min_copies = 1, max_copies = 1, default_copies = 1;
};

struct JobOptions {
    std::string media, sides, color;
    int copies = 1;
};

std::vector<Destination> find_printers(std::string &error);
bool add_ipp_printer(const std::string &uri, Destination &, std::string &error);
bool get_printer_options(const Destination &, PrinterOptions &, std::string &error);
int queue_pdf(const Destination &, const char *title, const JobOptions &, FILE *pdf, std::string &error);

} // namespace office_print

#endif
