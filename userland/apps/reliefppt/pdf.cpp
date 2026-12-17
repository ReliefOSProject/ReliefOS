#include "render.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace rp {
namespace {
constexpr size_t MaxPdfBytes = 256u * 1024u * 1024u;
struct PdfBuffer {
    Array<char> bytes;
    bool append(const char *data, size_t length) {
        const size_t start = bytes.size();
        if (length > MaxPdfBytes - start || !bytes.resize(start + length)) return false;
        if (length) memcpy(bytes.data() + start, data, length);
        return true;
    }
    bool append(const char *data) { return append(data, strlen(data)); }
    bool format(const char *pattern, ...) __attribute__((format(printf, 2, 3))) {
        char chunk[256];
        va_list args;
        va_start(args, pattern);
        const int length = vsnprintf(chunk, sizeof(chunk), pattern, args);
        va_end(args);
        return length >= 0 && size_t(length) < sizeof(chunk) && append(chunk, size_t(length));
    }
};

struct PdfFile : PdfBuffer {
    size_t offsets[3 + MaxSlides * 3]{};
    bool object(size_t id) {
        offsets[id] = bytes.size();
        return format("%zu 0 obj\n", id);
    }
};

uint32_t big_endian(const char *data) {
    const auto *bytes = reinterpret_cast<const unsigned char *>(data);
    return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
}

bool extract_idat(const Text &png, uint32_t &width, uint32_t &height, PdfBuffer &compressed) {
    const char *bytes = png.c_str();
    const size_t size = png.size();
    if (size < 33 || memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) || big_endian(bytes + 8) != 13 ||
        memcmp(bytes + 12, "IHDR", 4) || bytes[24] != 8 || bytes[25] != 2 ||
        bytes[26] != 0 || bytes[27] != 0 || bytes[28] != 0) return false;
    width = big_endian(bytes + 16);
    height = big_endian(bytes + 20);
    for (size_t at = 33; size - at >= 12;) {
        const size_t length = big_endian(bytes + at);
        if (length > size - at - 12) return false;
        const char *type = bytes + at + 4;
        if (!memcmp(type, "IEND", 4)) return length == 0 && width && height && !compressed.bytes.empty();
        if (!memcmp(type, "IDAT", 4) && !compressed.append(bytes + at + 8, length)) return false;
        at += length + 12;
    }
    return false;
}

bool image_object(PdfFile &pdf, size_t id, const Text &png) {
    uint32_t width, height;
    PdfBuffer compressed;
    return extract_idat(png, width, height, compressed) && pdf.object(id) &&
        pdf.format("<< /Type /XObject /Subtype /Image /Width %u /Height %u /ColorSpace /DeviceRGB "
                   "/BitsPerComponent 8 /Filter /FlateDecode /DecodeParms << /Predictor 15 /Colors 3 "
                   "/BitsPerComponent 8 /Columns %u >> /Length %zu >>\nstream\n",
                   width, height, width, compressed.bytes.size()) &&
        pdf.append(compressed.bytes.data(), compressed.bytes.size()) && pdf.append("\nendstream\nendobj\n");
}

bool page_object(PdfFile &pdf, size_t id, size_t first_image, const size_t *slides, unsigned count,
                 unsigned per_page, int slide_width, int slide_height) {
    const bool handout = per_page > 1;
    const int width = handout ? 595 : slide_width, height = handout ? 842 : slide_height;
    if (!pdf.object(id) || !pdf.format("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] "
                                      "/Contents %zu 0 R /Resources << /XObject << ", width, height, id + 1))
        return false;
    for (unsigned i = 0; i < count; ++i)
        if (!pdf.format("/I%u %zu 0 R ", i, first_image + i)) return false;
    if (!pdf.append(">> ")) return false;
    if (handout && !pdf.append("/Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> "))
        return false;
    if (!pdf.append(">> >>\nendobj\n")) return false;

    PdfBuffer stream;
    for (unsigned i = 0; i < count; ++i) {
        int x = 0, y = 0, w = width, h = height;
        if (handout) {
            const int margin = 32, gap = 22, columns = per_page == 4 ? 2 : 1;
            const int cell_width = (width - 2 * margin - (columns - 1) * gap) / columns;
            const int cell_height = (height - 2 * margin - gap) / 2;
            const float scale = fmin(float(cell_width) / slide_width, float(cell_height - 22) / slide_height);
            w = int(round(slide_width * scale));
            h = int(round(slide_height * scale));
            x = margin + (int(i) % columns) * (cell_width + gap) + (cell_width - w) / 2;
            y = height - margin - (int(i) / columns) * (cell_height + gap) - cell_height + 18;
            y += (cell_height - 22 - h) / 2;
        }
        if (!stream.format("q %d 0 0 %d %d %d cm /I%u Do Q\n", w, h, x, y, i)) return false;
        if (handout && !stream.format("BT /F1 10 Tf %d %d Td (%zu) Tj ET\n", x, y - 13, slides[i] + 1))
            return false;
    }
    return pdf.object(id + 1) && pdf.format("<< /Length %zu >>\nstream\n", stream.bytes.size()) &&
        pdf.append(stream.bytes.data(), stream.bytes.size()) && pdf.append("endstream\nendobj\n");
}
} // namespace

bool render_pdf(const Deck &deck, PdfLayout layout, Text &output, Text &error,
                ExportProgress progress, void *context) {
    if (!deck.validate(error)) return false;
    const unsigned per_page = unsigned(layout);
    if (per_page != 1 && per_page != 2 && per_page != 4) return false;
    size_t visible[MaxSlides];
    unsigned count = 0;
    for (size_t i = deck.visible_from(0); i < deck.slides.size(); i = deck.visible_from(i + 1))
        visible[count++] = i;
    if (!count) {
        error.set("There are no visible slides");
        return false;
    }

    const unsigned page_count = (count + per_page - 1) / per_page;
    const size_t first_image = 3 + page_count * 2, objects_end = first_image + count;
    PdfFile pdf;
    bool ok = pdf.append("%PDF-1.4\n%\xe2\xe3\xcf\xd3\n") && pdf.object(1) &&
        pdf.append("<< /Type /Catalog /Pages 2 0 R >>\nendobj\n") && pdf.object(2) &&
        pdf.format("<< /Type /Pages /Count %u /Kids [", page_count);
    for (unsigned page = 0; ok && page < page_count; ++page)
        ok = pdf.format("%u 0 R ", 3 + page * 2);
    ok = ok && pdf.append("] >>\nendobj\n");
    const int width = int(round(deck.width)), height = int(round(deck.height));
    for (unsigned page = 0; ok && page < page_count; ++page) {
        const unsigned slide = page * per_page;
        const unsigned remaining = count - slide;
        ok = page_object(pdf, 3 + page * 2, first_image + slide, visible + slide,
                         remaining < per_page ? remaining : per_page, per_page, width, height);
    }
    for (unsigned i = 0; ok && i < count; ++i) {
        if (progress && !progress(context, i, count)) {
            error.set("Export cancelled");
            return false;
        }
        Text png;
        ok = render_png(deck, visible[i], png, error, true) && image_object(pdf, first_image + i, png);
    }
    const size_t xref = pdf.bytes.size();
    ok = ok && pdf.format("xref\n0 %zu\n0000000000 65535 f \n", objects_end);
    for (size_t id = 1; ok && id < objects_end; ++id)
        ok = pdf.format("%010zu 00000 n \n", pdf.offsets[id]);
    ok = ok && pdf.format("trailer\n<< /Size %zu /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", objects_end, xref);
    if (!ok || !output.set(pdf.bytes.data(), pdf.bytes.size())) {
        if (error.empty()) error.set("Could not build the PDF within the export size limit");
        return false;
    }
    return true;
}
} // namespace rp
