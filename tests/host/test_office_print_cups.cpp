#include "print_cups.h"
#include "print_render.h"

#include <cups/cups.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace office_print;

class TestDocument : public Document {
public:
    std::size_t paginate(const Paper &, unsigned, unsigned, std::string &) override { return 2; }
    bool draw_page(cairo_t *context, std::size_t page, std::string &) override {
        cairo_set_source_rgb(context, .1, .2, .8);
        cairo_rectangle(context, 30, 40, 50 + page, 60);
        cairo_fill(context);
        return true;
    }
};

int main(int argc, char **argv) {
    if (argc == 2 && std::string(argv[1]) == "--offline") {
        std::string error;
        assert(find_printers(error).empty() && !error.empty());
        PrinterOptions options;
        assert(!get_printer_options({}, options, error) && !error.empty());
        Destination printer;
        assert(!add_ipp_printer("ipp://localhost/ipp/print", printer, error) && !error.empty());
        std::puts("Office unavailable CUPS service errors passed");
        return 0;
    }

    Destination printer;
    std::string error;
    for (const char *uri : {"", "http://printer/ipp/print", "file:///tmp/test", "ipp:///ipp/print",
                           "ipp://user:password@printer/ipp/print", "ipp://printer/ipp/print#fragment",
                           "ipp://printer/ipp/ print", "ipp://printer:70000/ipp/print"}) {
        assert(!add_ipp_printer(uri, printer, error) && !error.empty());
    }
    assert(!queue_pdf(printer, "Test", {}, nullptr, error) && !error.empty());
    const char *uri = std::getenv("OFFICE_PRINT_TEST_URI");
    if (!uri || !*uri) {
        std::puts("Office CUPS address validation passed");
        return 0;
    }
    // This opt-in path sends a job to an explicitly configured IPP emulator.
    assert(add_ipp_printer(uri, printer, error) && error.empty());
    // A fixture can preconfigure a named queue for the emulator and set a paper default.
    if (const char *name = std::getenv("OFFICE_PRINT_TEST_QUEUE")) assert(printer.name == name);
    Destination repeated;
    assert(add_ipp_printer(uri, repeated, error) && repeated.name == printer.name);
    const auto printers = find_printers(error);
    assert(error.empty());
    assert(std::count_if(printers.begin(), printers.end(), [&](const Destination &entry) {
        return entry.name == printer.name && entry.instance.empty();
    }) == 1);
    if (argc == 2 && std::string(argv[1]) == "--discovery-only") {
        std::puts("Office configured CUPS queues remained available without DNS-SD");
        return 0;
    }
    PrinterOptions capabilities;
    assert(get_printer_options(printer, capabilities, error) && error.empty());
    if (const char *media = std::getenv("OFFICE_PRINT_TEST_DEFAULT_MEDIA"))
        assert(capabilities.default_media == media);
    const auto paper = std::find_if(capabilities.media.begin(), capabilities.media.end(), [](const PaperSize &size) {
        return size.name == "iso_a4_210x297mm";
    });
    assert(paper != capabilities.media.end() && capabilities.max_copies >= 2);
    assert(std::find(capabilities.sides.begin(), capabilities.sides.end(), "two-sided-long-edge") !=
           capabilities.sides.end());
    TestDocument document;
    FILE *file = std::tmpfile();
    assert(file && render_pdf(file, document, paper->paper, {0, 1}, error));
    const JobOptions settings{paper->name, "two-sided-long-edge", "color", 2};
    const int job = queue_pdf(printer, "Office printing regression", settings, file, error);
    assert(std::fclose(file) == 0);
    if (!job) std::fprintf(stderr, "%s\n", error.c_str());
    assert(job > 0 && error.empty());
    int count = 0;
    cups_job_t *jobs = nullptr;
    count = cupsGetJobs(&jobs, printer.name.c_str(), 1, CUPS_WHICHJOBS_ALL);
    assert(count > 0 && jobs);
    assert(std::any_of(jobs, jobs + count, [job](const cups_job_t &entry) { return entry.id == job; }));
    cupsFreeJobs(count, jobs);

    // IPP Everywhere emulators offer a CUPS database key for borderless photo paper.
    const auto photo = std::find_if(capabilities.media.begin(), capabilities.media.end(), [](const PaperSize &size) {
        return size.name.find("na_index-4x6_4x6in") == 0 && size.name.find("borderless") != std::string::npos;
    });
    if (photo != capabilities.media.end()) {
        file = std::tmpfile();
        assert(file && render_pdf(file, document, photo->paper, {0}, error));
        const int photo_job = queue_pdf(printer, "Office borderless printing regression",
                                        {photo->name, "one-sided", "color", 1}, file, error);
        assert(std::fclose(file) == 0 && photo_job > 0 && error.empty());
        const std::string queue_uri = "ipp://localhost/printers/" + printer.name;
        ipp_t *request = ippNewRequest(IPP_OP_GET_JOB_ATTRIBUTES);
        assert(request);
        ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr, queue_uri.c_str());
        ippAddInteger(request, IPP_TAG_OPERATION, IPP_TAG_INTEGER, "job-id", photo_job);
        ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", nullptr, cupsUser());
        std::unique_ptr<ipp_t, decltype(&ippDelete)> response(cupsDoRequest(CUPS_HTTP_DEFAULT, request, "/"), ippDelete);
        assert(response && ippGetStatusCode(response.get()) < IPP_STATUS_ERROR_BAD_REQUEST);
        auto *media = ippFindAttribute(response.get(), "media", IPP_TAG_KEYWORD);
        assert(media && std::string(ippGetString(media, 0, nullptr)) == "na_index-4x6_4x6in");
    }

    // Reading a directory fails after Create-Job, exercising partial-job cleanup.
    FILE *unreadable = std::fopen(".", "rb");
    assert(unreadable);
    assert(!queue_pdf(printer, "Office interrupted upload regression", settings, unreadable, error));
    assert(!error.empty() && std::ferror(unreadable));
    assert(std::fclose(unreadable) == 0);
    jobs = nullptr;
    count = cupsGetJobs(&jobs, printer.name.c_str(), 1, CUPS_WHICHJOBS_ALL);
    assert(count > 0 && jobs);
    assert(std::any_of(jobs, jobs + count, [](const cups_job_t &entry) {
        return std::string(entry.title) == "Office interrupted upload regression" &&
               entry.state == IPP_JSTATE_CANCELED;
    }));
    cupsFreeJobs(count, jobs);
    std::printf("Office CUPS discovery, capabilities and PDF submission passed, job %d\n", job);
}
