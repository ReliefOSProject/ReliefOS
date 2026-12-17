#include "userland/apps/reliefword/docx.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;

static void append(rw::Document &document, const char *text) {
    rw::Array<uint32_t> codepoints;
    rw::Text error;
    assert(rw::decode_utf8(text, strlen(text), codepoints, error));
    for (size_t i = 0; i < codepoints.size(); ++i) {
        assert(document.chars.push({codepoints[i], 0}));
        if (codepoints[i] == '\n') {
            rw::Paragraph next;
            next.start = document.chars.size();
            assert(document.paragraphs.push(static_cast<rw::Paragraph &&>(next)));
        }
    }
}

static bool same_text(const rw::Document &a, const rw::Document &b) {
    if (a.chars.size() != b.chars.size()) return false;
    for (size_t i = 0; i < a.chars.size(); ++i)
        if (a.chars[i].codepoint != b.chars[i].codepoint) return false;
    return true;
}

static void test_text_round_trip_and_xml_escaping() {
    rw::Document source;
    assert(source.init());
    assert(source.title.set("Office & Relief 中文"));
    assert(source.author.set("A < B"));
    source.page.page_numbers = false;
    assert(source.page.header.set("页眉 & header"));
    assert(source.page.footer.set("{page} footer"));
    append(source, "Hello & <world>\n\n中文🙂\tend ");

    Package package;
    rw::Text error;
    assert(rw::encode_docx(source, package, error));
    Bytes zip;
    char archive_error[256] = {};
    assert(package.write_memory(zip, archive_error, sizeof(archive_error)));
    Package reopened;
    assert(reopened.read_memory(zip.data, zip.size, archive_error, sizeof(archive_error)));

    rw::Document decoded;
    rw::Text warning;
    assert(rw::decode_docx(reopened, decoded, error, &warning));
    assert(!warning.empty());
    assert(same_text(source, decoded));
    assert(source.title == decoded.title);
    assert(source.author == decoded.author);
    assert(source.page.header == decoded.page.header);
    assert(source.page.footer == decoded.page.footer);
    assert(source.page.page_numbers == decoded.page.page_numbers);
}

static void test_supported_embedded_objects() {
    static const unsigned char png[] = {
        0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
        0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0x1f, 0x15, 0xc4, 0x89,
        0, 0, 0, 13, 'I', 'D', 'A', 'T', 8, 0xd7, 0x63, 0xf8, 0xcf, 0xc0,
        0, 0, 0, 3, 0, 1, 0, 0, 0, 0, 0, 0, 0, 'I', 'E', 'N', 'D',
        0xae, 0x42, 0x60, 0x82
    };
    rw::Document source;
    assert(source.init());
    append(source, "A");
    rw::Embedded image;
    image.kind = rw::EmbeddedKind::Image;
    image.width = 12;
    image.height = 12;
    assert(image.contents.set(reinterpret_cast<const char *>(png), sizeof(png)));
    image.offset = source.chars.size();
    assert(source.chars.push({rw::ObjectMarker, 0}));
    assert(source.embedded.push(static_cast<rw::Embedded &&>(image)));
    append(source, "B");

    rw::TableCells cells;
    assert(cells.open(2, 2));
    assert(cells.set(0, 0, "one", 3));
    assert(cells.set(0, 1, "two", 3));
    assert(cells.set(1, 0, "三", strlen("三")));
    assert(cells.set(1, 1, "four", 4));
    rw::Embedded table;
    assert(cells.encode(table));
    table.offset = source.chars.size();
    assert(source.chars.push({rw::ObjectMarker, 0}));
    assert(source.embedded.push(static_cast<rw::Embedded &&>(table)));
    rw::Text error;
    assert(source.validate(error));

    Package package;
    assert(rw::encode_docx(source, package, error));
    rw::Document decoded;
    rw::Text warning;
    assert(rw::decode_docx(package, decoded, error, &warning));
    assert(decoded.embedded.size() == 2);
    assert(decoded.embedded[0].kind == rw::EmbeddedKind::Image);
    assert(decoded.embedded[1].kind == rw::EmbeddedKind::Table);
    assert(decoded.embedded[0].width == 12 && decoded.embedded[0].height == 12);
    assert(decoded.embedded[1].width == 2 && decoded.embedded[1].height == 2);
    assert(decoded.chars.size() == source.chars.size() + 1);
    assert(decoded.chars[0].codepoint == 'A');
    assert(decoded.chars[1].codepoint == rw::ObjectMarker);
    assert(decoded.chars[2].codepoint == 'B');
    assert(decoded.chars[3].codepoint == '\n');
    assert(decoded.chars[4].codepoint == rw::ObjectMarker);
}

static void test_failed_import_is_transactional_and_review_export_is_explicit() {
    rw::Document output;
    assert(output.init());
    append(output, "preserve this");
    Package empty;
    rw::Text error;
    assert(!rw::decode_docx(empty, output, error));
    assert(output.chars.size() == strlen("preserve this"));
    assert(output.chars[0].codepoint == 'p');

    rw::Document reviewed;
    assert(reviewed.init());
    reviewed.track_changes = true;
    Package rejected;
    assert(!rw::encode_docx(reviewed, rejected, error));
    assert(rejected.count() == 0);
}

static void test_default_page_numbers_and_styles() {
    rw::Document source;
    assert(source.init());
    source.paragraphs[0].style.heading = 1;
    rw::TextStyle styled = source.styles[0];
    styled.bold = 1;
    styled.underline = 1;
    styled.foreground = 0x123456;
    assert(source.styles.push(styled));
    assert(source.chars.push({'H', 1}));
    assert(source.chars.push({'i', 1}));
    rw::Text error;
    assert(source.validate(error));

    Package package;
    assert(rw::encode_docx(source, package, error));
    rw::Document decoded;
    assert(rw::decode_docx(package, decoded, error));
    assert(decoded.page.page_numbers);
    assert(decoded.paragraphs[0].style.heading == 1);
    assert(decoded.chars.size() == 2);
    assert(decoded.styles[decoded.chars[0].style].bold);
    assert(decoded.styles[decoded.chars[0].style].underline);
    assert(decoded.styles[decoded.chars[0].style].foreground == 0x123456);
}

static int round_trip_file(const char *input, const char *output) {
    Package package;
    char detail[256] = {};
    if (!package.read_path(input, reliefos::ooxml::MaxPackageFileBytes,
                           detail, sizeof(detail))) {
        fprintf(stderr, "Could not read DOCX: %s\n", detail);
        return 1;
    }
    rw::Document document;
    rw::Text error, warning;
    if (!rw::decode_docx(package, document, error, &warning)) {
        fprintf(stderr, "Could not decode DOCX: %s\n", error.c_str());
        return 1;
    }
    Package encoded;
    if (!rw::encode_docx(document, encoded, error)) {
        fprintf(stderr, "Could not encode DOCX: %s\n", error.c_str());
        return 1;
    }
    Bytes zip;
    if (!encoded.write_memory(zip, detail, sizeof(detail))) {
        fprintf(stderr, "Could not write DOCX: %s\n", detail);
        return 1;
    }
    FILE *file = fopen(output, "wb");
    if (!file) return 1;
    bool written = fwrite(zip.data, 1, zip.size, file) == zip.size;
    bool closed = fclose(file) == 0;
    if (!written || !closed) return 1;
    fprintf(stderr, "%s\n", warning.c_str());
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--roundtrip"))
        return round_trip_file(argv[2], argv[3]);
    if (argc > 2 || (argc == 2 && !strcmp(argv[1], "--roundtrip"))) {
        fprintf(stderr, "Usage: %s [--roundtrip input.docx output.docx]\n", argv[0]);
        return 2;
    }
    test_text_round_trip_and_xml_escaping();
    test_supported_embedded_objects();
    test_failed_import_is_transactional_and_review_export_is_explicit();
    test_default_page_numbers_and_styles();
    puts("ReliefWord DOCX tests passed");
    return 0;
}
