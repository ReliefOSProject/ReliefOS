#include "xlsx.h"
#include "document.h"
#include "formula.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;

static constexpr const char *Ns = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";

static void add(Package &package, const char *name, const char *xml) {
    char error[256]{};
    assert(package.add(name, xml, strlen(xml), error, sizeof(error)));
}

static void add(Package &package, const char *name, const Bytes &xml) {
    char error[256]{};
    assert(package.add(name, xml.data, xml.size, error, sizeof(error)));
}

static void reopen(const Package &source, Package &destination) {
    Bytes zip;
    char error[256]{};
    assert(source.write_memory(zip, error, sizeof(error)));
    assert(destination.read_memory(zip.data, zip.size, error, sizeof(error)));
}

static void fixture(Package &package, const char *sheet_body,
                    const char *styles = nullptr, const char *strings = nullptr,
                    const char *workbook_property = "", const char *sheet_relationship = nullptr) {
    add(package, "[Content_Types].xml",
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/parts/book.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "</Types>");
    add(package, "_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"office\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"parts/book.xml\"/>"
        "</Relationships>");
    Bytes workbook;
    assert(workbook.text("<workbook xmlns=\"") && workbook.text(Ns) &&
        workbook.text("\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">") &&
        workbook.text(workbook_property) &&
        workbook.text("<sheets><sheet name=\"数据\" sheetId=\"77\" r:id=\"grid\"/></sheets></workbook>"));
    add(package, "parts/book.xml", workbook);
    Bytes relationships;
    assert(relationships.text("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"));
    assert(relationships.text(sheet_relationship ? sheet_relationship :
        "<Relationship Id=\"grid\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"../sheets/grid.xml\"/>"));
    if (styles) {
        assert(relationships.text("<Relationship Id=\"style\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"../style/styles.xml\"/>"));
        add(package, "style/styles.xml", styles);
    }
    if (strings) {
        assert(relationships.text("<Relationship Id=\"strings\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"../strings.xml\"/>"));
        add(package, "strings.xml", strings);
    }
    assert(relationships.text("</Relationships>"));
    add(package, "parts/_rels/book.xml.rels", relationships);
    Bytes sheet;
    assert(sheet.text("<worksheet xmlns=\"") && sheet.text(Ns) && sheet.text("\">") &&
        sheet.text(sheet_body) && sheet.text("</worksheet>"));
    add(package, "sheets/grid.xml", sheet);
}

static void check_input(const rx::Workbook &book, size_t sheet, int row, int column,
                        const char *input, bool literal) {
    const rx::Cell *cell = book.sheets[sheet].get(row, column);
    if (!cell || !(cell->input == input) || cell->literal != literal)
        fprintf(stderr, "cell mismatch sheet=%zu row=%d col=%d wanted=[%s] literal=%d got=[%s] literal=%d\n",
            sheet, row, column, input, literal, cell ? cell->input.c_str() : "(missing)", cell ? cell->literal : -1);
    assert(cell && cell->input == input && cell->literal == literal);
}

static void roundtrip() {
    rx::Workbook source;
    assert(source.init());
    rx::Sheet &first = source.sheets[0];
    assert(first.name.set("中文 & 数据"));
    assert(first.set_input(0, 0, " 前后空格 <&> \"' 😀\n第二行 ", true));
    assert(first.set_input(0, 1, "=SUM(A2:A3)", false));
    assert(first.set_input(0, 2, "=not a formula", true));
    assert(first.set_input(1, 0, "12.5"));
    assert(first.set_input(2, 0, "3.5"));
    assert(first.set_input(2, 1, "TRUE"));
    assert(first.set_input(2, 2, "FALSE"));
    assert(first.set_input(3, 0, "00123", true));
    assert(first.set_input(3, 1, "_x0041_ _x005F_x0041_ 😀", true));
    const char control_text[] = "control \001 \013 end";
    assert(first.set_input(3, 2, control_text, true));
    assert(first.set_input(rx::MaxRows - 1, rx::MaxCols - 1, "edge", true));
    rx::Style style;
    style.foreground = 0x123456;
    style.background = 0xabcdef;
    style.bold = style.italic = style.wrap = 1;
    style.borders = 15;
    style.size = 23;
    style.alignment = rx::Alignment::Right;
    style.format = rx::NumberFormat::Currency;
    assert(first.set_style(0, 0, style));
    for (unsigned format = 0; format < 6; ++format) {
        rx::Style variant;
        variant.format = static_cast<rx::NumberFormat>(format);
        assert(first.set_style(4, static_cast<int>(format), variant));
    }
    assert(first.merges.push({8, 2, 9, 5}));
    assert(first.column_widths.resize(6));
    first.column_widths[0] = 1;
    first.column_widths[1] = 11;
    first.column_widths[2] = 12;
    first.column_widths[3] = 142;
    first.column_widths[4] = 4096;
    assert(first.row_heights.resize(100));
    first.row_heights[0] = 23;
    first.row_heights[99] = 4096;
    first.freeze_row = first.freeze_column = true;
    first.gridlines = false;
    first.zoom = 125;
    rx::Sheet second;
    second.id = source.next_id++;
    assert(second.name.set("Other"));
    assert(second.set_input(0, 0, "='中文 & 数据'!A2*2"));
    assert(source.sheets.push(static_cast<rx::Sheet &&>(second)));
    source.active_id = source.sheets[1].id;

    rx::Text error;
    Package encoded, reopened;
    if (!rx::encode_xlsx(source, encoded, error)) {
        fprintf(stderr, "encode failed: %s\n", error.c_str());
        abort();
    }
    reopen(encoded, reopened);
    rx::Workbook result;
    assert(result.init());
    if (!rx::decode_xlsx(reopened, result, error)) {
        fprintf(stderr, "roundtrip failed: %s\n", error.c_str());
        abort();
    }
    assert(result.sheets.size() == 2 && result.active_id == result.sheets[1].id);
    assert(result.sheets[0].name == "中文 & 数据");
    check_input(result, 0, 0, 0, " 前后空格 <&> \"' 😀\n第二行 ", true);
    check_input(result, 0, 0, 1, "=SUM(A2:A3)", false);
    check_input(result, 0, 0, 2, "=not a formula", true);
    check_input(result, 0, 3, 0, "00123", true);
    check_input(result, 0, 3, 1, "_x0041_ _x005F_x0041_ 😀", true);
    check_input(result, 0, 3, 2, control_text, true);
    check_input(result, 0, 2, 1, "TRUE", false);
    check_input(result, 0, 2, 2, "FALSE", false);
    check_input(result, 0, rx::MaxRows - 1, rx::MaxCols - 1, "edge", true);
    assert(result.sheets[0].get(0, 0)->style == style);
    for (unsigned format = 1; format < 6; ++format)
        assert(result.sheets[0].get(4, static_cast<int>(format))->style.format == static_cast<rx::NumberFormat>(format));
    assert(result.sheets[0].get(0, 1)->result.kind == rx::ValueKind::Number);
    assert(result.sheets[0].get(0, 1)->result.number == 16);
    assert(result.sheets[1].get(0, 0)->result.number == 25);
    assert(result.sheets[0].merges.size() == 1 && result.sheets[0].merges[0] == source.sheets[0].merges[0]);
    for (size_t i = 0; i < 5; ++i)
        assert(result.sheets[0].column_widths[i] == source.sheets[0].column_widths[i]);
    assert(result.sheets[0].row_heights[0] == 23 && result.sheets[0].row_heights[99] == 4096);
    assert(result.sheets[0].freeze_row && result.sheets[0].freeze_column && !result.sheets[0].gridlines);
    assert(result.sheets[0].zoom == 125);
}

static void import_fixture() {
    const char *styles =
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<fonts><font><b val=\"0\"/><i val=\"false\"/><sz val=\"12.5\"/><color rgb=\"FF112233\"/></font></fonts>"
        "<fills><fill><patternFill patternType=\"none\"/></fill></fills><borders><border/></borders>"
        "<cellXfs><xf fontId=\"0\" fillId=\"0\" borderId=\"0\" numFmtId=\"0\"/></cellXfs></styleSheet>";
    const char *strings =
        "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<si><r><t xml:space=\"preserve\"> 富 </t></r><r><t>文本😀</t></r><rPh><t>ignore</t></rPh></si><si><t/></si></sst>";
    Package source, reopened;
    fixture(source,
        "<cols><col min=\"5\" max=\"5\" width=\"20\"/><col min=\"1\" max=\"1\" width=\"10\"/></cols>"
        "<sheetData><row r=\"1\" ht=\"18\"><c r=\"A1\"><v>2</v></c><c r=\"B1\"><v>4</v></c>"
        "<c r=\"C1\"><f t=\"shared\" si=\"8\"/></c><c r=\"D1\" t=\"s\"><v>0</v></c>"
        "<c r=\"E1\" t=\"s\"><v>1</v></c><c r=\"F1\" t=\"inlineStr\"><is><t/></is></c></row>"
        "<row r=\"2\"><c r=\"A2\"><v>3</v></c><c r=\"C2\"><f t=\"shared\" si=\"8\" ref=\"C1:C3\">A2+$B$1</f><v>7</v></c>"
        "<c r=\"D2\" t=\"d\"><v>2024-02-29T12:30:15.5Z</v></c>"
        "<c r=\"E2\" t=\"d\"><v>2024-03-01T01:00:00+02:00</v></c>"
        "<c r=\"F2\"><f>D2</f></c><c r=\"G2\"><f>E2</f></c></row>"
        "<row r=\"3\"><c r=\"A3\"><v>5</v></c><c r=\"C3\"><f t=\"shared\" si=\"8\"/></c></row>"
        "<row r=\"4\"><c r=\"A4\" t=\"inlineStr\"><is><t>_x0041_ _x005F_x0041_ _xD83D__xDE00_ _x0001_</t></is></c>"
        "<c r=\"B4\" t=\"inlineStr\"><is><t>_x005F_x005F_x0041_ _x005F_xD800_ _x005F__x0041_</t></is></c></row></sheetData>", styles, strings);
    reopen(source, reopened);
    rx::Workbook result;
    rx::Text error;
    assert(rx::decode_xlsx(reopened, result, error));
    check_input(result, 0, 0, 2, "=A1+$B$1", false);
    check_input(result, 0, 1, 2, "=A2+$B$1", false);
    check_input(result, 0, 2, 2, "=A3+$B$1", false);
    assert(result.sheets[0].get(0, 2)->result.number == 6);
    assert(result.sheets[0].get(2, 2)->result.number == 9);
    check_input(result, 0, 0, 3, " 富 文本😀", true);
    assert(result.sheets[0].get(0, 4)->input.empty());
    assert(result.sheets[0].get(0, 5)->input.empty());
    assert(result.sheets[0].get(0, 0)->style.size == 13);
    assert(result.sheets[0].get(0, 0)->style.foreground == 0x112233);
    assert(!result.sheets[0].get(0, 0)->style.bold && !result.sheets[0].get(0, 0)->style.italic);
    const char decoded_escapes[] = "A _x0041_ 😀 \001";
    check_input(result, 0, 3, 0, decoded_escapes, true);
    check_input(result, 0, 3, 1, "_x005F_x0041_ _xD800_ _A", true);
    assert(result.sheets[0].column_widths.size() == 5 && result.sheets[0].column_widths[4] == 145);
    assert(result.sheets[0].row_heights[0] == 24);
    assert(fabs(result.sheets[0].get(1, 5)->result.number -
        (rx::date_serial(2024, 2, 29) + (12 * 3600 + 30 * 60 + 15.5) / 86400.0)) < 1e-8);
    assert(fabs(result.sheets[0].get(1, 6)->result.number -
        (rx::date_serial(2024, 2, 29) + 23.0 / 24)) < 1e-8);
}

static void reject(const Package &source) {
    Package reopened;
    reopen(source, reopened);
    rx::Workbook result;
    assert(result.init());
    const uint32_t previous_id = result.active_id;
    assert(result.sheets[0].set_input(3, 4, "keep", true));
    rx::Text error;
    assert(!rx::decode_xlsx(reopened, result, error));
    assert(!error.empty());
    assert(result.sheets.size() == 1 && result.active_id == previous_id);
    check_input(result, 0, 3, 4, "keep", true);
}

static void invalid_inputs() {
    const char *invalid[] = {
        "<sheetData><row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"A1\"><v>2</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"B1\"><v>1</v></c><c r=\"A1\"><v>2</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A2\"><v>1</v></c></row></sheetData>",
        "<sheetData><row r=\"1048577\"><c r=\"A1048577\"><v>1</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"XFE1\"><v>1</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" s=\"1\"><v>1</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"b\"><v>2</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"d\"><v>2023-02-29</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"d\"><v>2024-02-29bad</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"d\"><v>2024-02-29T25:00:00Z</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"evil\"><v>12</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\"><v>NaN</v></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\"><f t=\"shared\" si=\"1\"/></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\"><f t=\"array\">SUM(A2:A3)</f></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>_xD800_</t></is></c></row></sheetData>",
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>_x0000_</t></is></c></row></sheetData>",
        "<sheetData/><mergeCells><mergeCell ref=\"A1:B2\"/><mergeCell ref=\"B2:C3\"/></mergeCells>",
        "<sheetData><row r=\"1\" ht=\"NaN\"/></sheetData>",
        "<cols><col min=\"1\" max=\"1\" width=\"9999\"/></cols><sheetData/>",
        "<sheetData>"
    };
    for (const char *body : invalid) {
        Package package;
        fixture(package, body);
        reject(package);
    }
    Package date_system;
    fixture(date_system, "<sheetData/>", nullptr, nullptr, "<workbookPr date1904=\"1\"/>");
    reject(date_system);
    const char *relations[] = {
        "<Relationship Id=\"grid\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"https://example.com/sheet.xml\" TargetMode=\"External\"/>",
        "<Relationship Id=\"grid\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"../../sheets/grid.xml\"/>",
        "<Relationship Id=\"grid\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"missing.xml\"/>",
        "<Relationship Id=\"wrong\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"../sheets/grid.xml\"/>"
    };
    for (const char *relationship : relations) {
        Package package;
        fixture(package, "<sheetData/>", nullptr, nullptr, "", relationship);
        reject(package);
    }
    Bytes long_body;
    assert(long_body.text("<sheetData><row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>"));
    for (size_t i = 0; i <= rx::MaxTextBytes; ++i) assert(long_body.character('x'));
    assert(long_body.text("</t></is></c></row></sheetData>") && long_body.character('\0'));
    Package excessive_text;
    fixture(excessive_text, reinterpret_cast<const char *>(long_body.data));
    reject(excessive_text);
}

static int convert(const char *input, const char *output) {
    rx::Workbook book;
    rx::Text error;
    if (!rx::load_workbook(input, book, error)) {
        fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!rx::save_workbook(output, book, error)) {
        fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--roundtrip")) return convert(argv[2], argv[3]);
    roundtrip();
    import_fixture();
    invalid_inputs();
    puts("reliefexcel XLSX tests passed");
    return 0;
}
