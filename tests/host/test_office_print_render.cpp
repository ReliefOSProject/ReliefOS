#include "print_render.h"

#include <cassert>
#include <cstdio>
#include <limits>
#include <string>

using namespace office_print;

class TestDocument : public Document {
public:
    std::vector<std::size_t> drawn;
    bool fail = false;

    std::size_t paginate(const Paper &, unsigned, unsigned, std::string &) override { return 5; }
    bool draw_page(cairo_t *context, std::size_t page, std::string &error) override {
        drawn.push_back(page);
        if (fail) { error = "Test drawing failure"; return false; }
        cairo_set_source_rgb(context, .1, .2, .8);
        cairo_rectangle(context, 30, 40, 50 + page, 60);
        cairo_fill(context);
        return true;
    }
};

int main(int argc, char **argv) {
    assert(argc == 2);
    std::vector<std::size_t> pages;
    std::string error;
    assert(select_pages(nullptr, 3, pages, error) && pages == std::vector<std::size_t>({0, 1, 2}));
    assert(select_pages(" \t ", 2, pages, error) && pages == std::vector<std::size_t>({0, 1}));
    assert(select_pages("5, 1,3-5,2,2", 5, pages, error));
    assert(pages == std::vector<std::size_t>({0, 1, 2, 3, 4}));
    assert(select_pages(" 2 - 3 , 5 ", 5, pages, error));
    assert(pages == std::vector<std::size_t>({1, 2, 4}));
    for (const char *range : {"0", "6", "3-2", "1-6", "1,", ",1", "1,,2", "1 2", "-2",
                             "+1", "1-", "1.0", "all", "9999999999999999999999999999999999"}) {
        assert(!select_pages(range, 5, pages, error) && pages.empty() && !error.empty());
    }
    assert(!select_pages("", 0, pages, error));

    const Paper paper{360, 500, 18, 18, 18, 18};
    TestDocument document;
    FILE *file = std::fopen(argv[1], "w+b");
    assert(file);
    assert(render_pdf(file, document, paper, {1, 4}, error));
    assert(document.drawn == std::vector<std::size_t>({1, 4}) && error.empty());
    assert(std::fseek(file, 0, SEEK_SET) == 0);
    char signature[6]{};
    assert(std::fread(signature, 1, 5, file) == 5 && std::string(signature) == "%PDF-");
    assert(std::fclose(file) == 0);

    file = std::tmpfile();
    assert(file);
    document.drawn.clear();
    assert(!render_pdf(file, document, paper, {0, 1, 2}, error,
                       [](std::size_t page, std::size_t) { return page < 1; }));
    assert(document.drawn == std::vector<std::size_t>({0}) && !error.empty());
    document.fail = true;
    assert(!render_pdf(file, document, paper, {1}, error) && error == "Test drawing failure");
    assert(!render_pdf(file, document, paper, {}, error));
    assert(!render_pdf(nullptr, document, paper, {0}, error));
    assert(!render_pdf(file, document, {0, 500, 0, 0, 0, 0}, {0}, error));
    assert(!render_pdf(file, document,
                       {std::numeric_limits<double>::infinity(), 500, 0, 0, 0, 0}, {0}, error));
    assert(std::fclose(file) == 0);
    file = std::fopen("/dev/full", "wb");
    assert(file);
    document.fail = false;
    assert(!render_pdf(file, document, paper, {0}, error) && !error.empty());
    std::fclose(file);
    std::puts("Office page ranges, PDF output, cancellation and write failures passed");
}
