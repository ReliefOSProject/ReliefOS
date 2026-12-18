#include "../../userland/apps/reliefexcel/document.h"
#include "../../userland/apps/reliefexcel/formula.h"
#include "../../userland/apps/reliefexcel/pivot_data.h"

#include <cassert>
#include <cstdio>

namespace {
const rx::Cell *result_cell(const rx::Array<rx::Cell> &cells, int row, int column) {
    for (size_t i = 0; i < cells.size(); ++i)
        if (cells[i].row == row && cells[i].col == column) return &cells[i];
    return nullptr;
}

void expect(const rx::Array<rx::Cell> &cells, int row, int column, const char *input) {
    const rx::Cell *cell = result_cell(cells, row, column);
    assert(cell && cell->input == input);
}

void grouped_aggregates(const char *directory) {
    rx::Editor editor;
    const uint32_t source_sheet = editor.book.active_id;
    auto set = [&](int row, int column, const char *input, bool literal = false) {
        assert(editor.book.set_input(source_sheet, row, column, input, literal));
    };
    set(0, 0, "Team");
    set(0, 1, "Period");
    set(0, 2, "Amount");
    set(1, 0, "East");
    set(1, 1, "Q1");
    set(1, 2, "=6*7");
    set(2, 0, "east");
    set(2, 1, "Q1");
    set(2, 2, "0");
    set(3, 0, "East");
    set(3, 1, "Q2");
    set(3, 2, "5", true);
    set(4, 0, "West");
    set(4, 1, "Q1");
    set(4, 2, "=1/0");
    set(5, 1, "Q2");
    set(5, 2, "-3");
    set(6, 3, "outside selection");
    set(rx::MaxRows - 1, 0, "West");
    set(rx::MaxRows - 1, 1, "Q1");
    set(rx::MaxRows - 1, 2, "1");

    rx::Array<rx::Cell> result;
    const rx::Range source{0, 0, rx::MaxRows - 1, 2};
    rx::PivotOptions options{0, 1, 2, rx::PivotOperation::Sum};
    const uint64_t original_revision = editor.book.revision;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::Ready);
    assert(editor.book.revision == original_revision);
    expect(result, 0, 1, "Q1");
    expect(result, 0, 2, "Q2");
    expect(result, 1, 0, "(blank)");
    assert(!result_cell(result, 1, 1));
    expect(result, 1, 2, "-3");
    expect(result, 2, 0, "East");
    expect(result, 2, 1, "42");
    expect(result, 2, 2, "0");
    expect(result, 3, 3, "1");
    expect(result, 4, 1, "43");
    expect(result, 4, 3, "40");
    assert(result[0].style.bold && result[0].literal);

    options.operation = rx::PivotOperation::Count;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::Ready);
    expect(result, 2, 3, "3");
    expect(result, 3, 3, "2");
    expect(result, 4, 3, "6");
    options.operation = rx::PivotOperation::Average;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::Ready);
    expect(result, 2, 1, "21");
    assert(!result_cell(result, 2, 2));
    expect(result, 4, 3, "10");
    options.operation = rx::PivotOperation::Minimum;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::Ready);
    expect(result, 4, 3, "-3");
    options.operation = rx::PivotOperation::Maximum;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::Ready);
    expect(result, 4, 3, "42");

    auto cancel = [](void *, unsigned done, unsigned total) { return done < total; };
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result, cancel) == rx::PivotStatus::Cancelled);
    expect(result, 4, 3, "42");
    options.column_column = 0;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::InvalidFields);
    expect(result, 4, 3, "42");

    options.column_column = -1;
    assert(rx::build_pivot(editor.book, source_sheet, source, options, result) == rx::PivotStatus::Ready);
    assert(!result_cell(result, 0, 2));
    expect(result, 0, 1, "Amount");
    expect(result, 4, 1, "42");

    assert(editor.add_sheet_with_cells("Pivot1", result));
    const uint32_t pivot_sheet = editor.book.active_id;
    assert(pivot_sheet != source_sheet && editor.book.sheets.size() == 2);
    assert(rx::evaluate(editor.book, pivot_sheet, 4, 1).number == 42);
    assert(editor.undo() && editor.book.sheets.size() == 1 && editor.book.active_id == source_sheet);
    assert(editor.redo() && editor.book.active_id == pivot_sheet);
    assert(!editor.add_sheet_with_cells("Pivot1", result));
    assert(editor.book.sheets.size() == 2);
    char path[1024];
    assert(std::snprintf(path, sizeof(path), "%s/pivot.rexl", directory) > 0);
    rx::Text error;
    rx::Workbook restored;
    assert(rx::save_workbook(path, editor.book, error));
    assert(rx::load_workbook(path, restored, error));
    assert(restored.active_id == pivot_sheet);
    assert(rx::evaluate(restored, pivot_sheet, 4, 1).number == 42);
    assert(restored.get(pivot_sheet, 4, 0)->style.bold);
}

void typed_grouping() {
    rx::Workbook book;
    assert(book.init());
    const uint32_t sheet = book.active_id;
    assert(book.set_input(sheet, 0, 0, "Key"));
    assert(book.set_input(sheet, 0, 1, "Value"));
    assert(book.set_input(sheet, 1, 0, "007", true));
    assert(book.set_input(sheet, 2, 0, "7"));
    assert(book.set_input(sheet, 3, 0, "=TRUE"));
    assert(book.set_input(sheet, 4, 0, "=\"=1+1\""));
    assert(book.set_input(sheet, 1, 1, "1"));
    assert(book.set_input(sheet, 2, 1, "2"));
    assert(book.set_input(sheet, 3, 1, "3"));
    assert(book.set_input(sheet, 4, 1, "4"));
    assert(book.set_input(sheet, 5, 0, "=\"\""));
    assert(book.set_input(sheet, 5, 1, "5"));
    rx::Array<rx::Cell> result;
    assert(rx::build_pivot(book, sheet, {0, 0, 5, 1}, {0, -1, 1}, result) == rx::PivotStatus::Ready);
    expect(result, 1, 0, "(blank)");
    expect(result, 2, 0, "7");
    expect(result, 3, 0, "007");
    expect(result, 4, 0, "=1+1");
    assert(result_cell(result, 4, 0)->literal);
    expect(result, 5, 0, "TRUE");
    expect(result, 6, 1, "15");
}

void numeric_limits() {
    rx::Editor editor;
    const uint32_t sheet = editor.book.active_id;
    assert(editor.book.set_input(sheet, 0, 0, "Key"));
    assert(editor.book.set_input(sheet, 0, 1, "Value"));
    assert(editor.book.set_input(sheet, 1, 0, "Small"));
    assert(editor.book.set_input(sheet, 1, 1, "=1e-300*1e-12"));
    assert(editor.book.set_input(sheet, 2, 0, "Big"));
    assert(editor.book.set_input(sheet, 2, 1, "1e308"));
    assert(editor.book.set_input(sheet, 3, 0, "Big"));
    assert(editor.book.set_input(sheet, 3, 1, "1e308"));
    rx::Value small = rx::evaluate(editor.book, sheet, 1, 1);
    assert(small.kind == rx::ValueKind::Number && small.number > 0);
    rx::Array<rx::Cell> result;
    assert(rx::build_pivot(editor.book, sheet, {0, 0, 3, 1}, {0, -1, 1}, result) == rx::PivotStatus::Ready);
    assert(editor.add_sheet_with_cells("Pivot1", result));
    const uint32_t summary = editor.book.active_id;
    assert(rx::evaluate(editor.book, summary, 1, 1).text == "#NUM!");
    assert(rx::evaluate(editor.book, summary, 2, 1).number == small.number);
}

void pivot_respects_native_text_limit() {
    rx::Editor editor;
    const uint32_t sheet = editor.book.active_id;
    char bytes[rx::MaxTextBytes + 1];
    memset(bytes, 'x', sizeof(bytes) - 1);
    bytes[sizeof(bytes) - 1] = 0;
    assert(editor.book.set_input(sheet, 0, 0, "Key"));
    assert(editor.book.set_input(sheet, 0, 1, "Value"));
    assert(editor.book.set_input(sheet, 1, 0, bytes, true));
    assert(editor.book.set_input(sheet, 1, 1, "1"));
    rx::Sheet &source_sheet = *editor.book.sheet(sheet);
    rx::Cell padding;
    padding.col = 2;
    padding.literal = true;
    padding.input = source_sheet.get(1, 0)->input;
    for (padding.row = 2; padding.row < 4096; ++padding.row)
        assert(source_sheet.cells.push(padding));
    rx::Text error;
    assert(rx::validate_workbook_for_save(editor.book, error));

    rx::Array<rx::Cell> result;
    assert(rx::build_pivot(editor.book, sheet, {0, 0, 1, 1}, {0, -1, 1}, result) == rx::PivotStatus::Ready);
    const uint64_t revision = editor.book.revision;
    assert(!editor.add_sheet_with_cells("Pivot1", result));
    assert(editor.error == "Workbook text exceeds the resource limit");
    assert(editor.book.sheets.size() == 1 && editor.book.revision == revision && !editor.can_undo());
}
void refreshable_summary(const char *directory) {
    rx::Editor editor;
    const uint32_t source = editor.book.active_id;
    auto set = [&](int row, int column, const char *value) {
        assert(editor.set_cell(source, row, column, value));
    };
    set(0, 0, "Team");
    set(0, 1, "Amount");
    set(1, 0, "East");
    set(1, 1, "2");
    set(2, 0, "West");
    set(2, 1, "=2+3");
    rx::PivotDefinition definition;
    definition.source_sheet = source;
    definition.source = {0, 0, 4, 1};
    definition.row_field = 0;
    definition.value_field = 1;
    assert(editor.update_pivot(0, definition, "Summary"));
    const uint32_t summary = editor.book.active_id;
    auto current = [&]() { return editor.book.sheet(summary)->pivot; };
    auto input = [&](int row, int column) {
        const rx::Cell *cell = editor.book.get(summary, row, column);
        assert(cell);
        return cell->input;
    };
    assert((current().output == rx::Range{0, 0, 3, 1}));
    assert(input(3, 1) == "7");
    assert(editor.undo() && !editor.book.sheet(summary));
    assert(editor.redo() && current().source == definition.source);

    // Growth cannot consume worksheet edits outside the previous output.
    assert(editor.set_cell(summary, 4, 0, "protect"));
    assert(editor.set_cell(summary, 2, 4, "annotation"));
    set(3, 0, "North");
    set(3, 1, "10");
    uint64_t revision = editor.book.revision;
    assert(!editor.update_pivot(summary, current()));
    assert(editor.error == "The pivot summary would overwrite other cells");
    assert(editor.book.revision == revision && input(4, 0) == "protect" && input(3, 1) == "7");
    assert(editor.set_cell(summary, 4, 0, ""));
    assert(editor.update_pivot(summary, current()));
    assert(input(4, 1) == "17" && input(2, 4) == "annotation");
    assert(editor.undo() && input(3, 1) == "7");
    assert(editor.redo() && input(4, 1) == "17");
    assert(editor.set_cell(summary, 0, 3, "=A1"));

    // A cancelled rebuild and a cyclic source are both rejected atomically.
    editor.progress = [](void *, unsigned done, unsigned total) { return done < total; };
    revision = editor.book.revision;
    assert(!editor.update_pivot(summary, current()));
    assert(editor.book.revision == revision && input(4, 1) == "17");
    editor.progress = nullptr;
    rx::PivotDefinition cyclic = current();
    cyclic.source_sheet = summary;
    assert(!editor.update_pivot(summary, cyclic));
    assert(editor.book.revision == revision);

    // Structural edits track the definition and its output anchor.
    assert(editor.rename_sheet(source, "Renamed source"));
    assert(editor.insert_axis(source, true, 0, 1));
    assert(editor.insert_axis(source, false, 1, 1));
    assert((current().source == rx::Range{1, 0, 5, 2}));
    assert(current().value_field == 2);
    assert(editor.insert_axis(summary, true, 0, 1));
    assert(current().output.r1 == 1);
    assert(editor.set_filter(source, current().source, 0, "East", 1));
    definition = current();
    definition.visible_only = true;
    assert(editor.update_pivot(summary, definition));
    assert((current().output == rx::Range{1, 0, 3, 1}));
    assert(input(2, 0) == "East" && input(3, 1) == "2");
    assert(!editor.book.get(summary, 4, 0));
    assert(input(3, 4) == "annotation");
    assert(input(1, 3) == "=A2");

    char path[1024];
    assert(std::snprintf(path, sizeof(path), "%s/refreshable.rexl", directory) > 0);
    rx::Text error;
    assert(rx::save_workbook(path, editor.book, error));
    FILE *file = fopen(path, "rb");
    unsigned char header[8];
    assert(file && fread(header, 1, sizeof(header), file) == sizeof(header) && fclose(file) == 0);
    assert(header[4] == 4 && header[5] == 0);
    rx::Workbook reopened;
    assert(rx::load_workbook(path, reopened, error));
    assert(reopened.sheet(summary)->pivot.visible_only);
    assert(reopened.sheet(summary)->pivot.source_sheet == source);
    assert(reopened.sheet(summary)->pivot.output == current().output);
    assert(editor.replace_book(static_cast<rx::Workbook &&>(reopened)));
    assert(editor.set_cell(source, 2, 2, "7"));
    assert(editor.update_pivot(summary, current()));
    assert(input(3, 1) == "7");
    assert(editor.set_filter(source, current().source, 0, "Missing", 1));
    assert(editor.update_pivot(summary, current()));
    assert(input(2, 1) == "0" && !editor.book.get(summary, 3, 1));
    assert(editor.undo() && input(3, 1) == "7");

    assert(editor.delete_axis(source, false, 2, 1));
    assert(current().broken && input(3, 1) == "7");
    assert(!editor.update_pivot(summary, current()));
    assert(editor.undo() && !current().broken);
    assert(editor.delete_sheet(source));
    assert(current().broken && !editor.update_pivot(summary, current()));
    assert(rx::save_workbook(path, editor.book, error));
    assert(rx::load_workbook(path, reopened, error));
    assert(reopened.sheet(summary)->pivot.broken && reopened.get(summary, 3, 1)->input == "7");

    assert(editor.add_sheet("Replacement"));
    const uint32_t replacement = editor.book.active_id;
    assert(editor.set_cell(replacement, 0, 0, "Type"));
    assert(editor.set_cell(replacement, 0, 1, "Qty"));
    assert(editor.set_cell(replacement, 1, 0, "New"));
    assert(editor.set_cell(replacement, 1, 1, "3"));
    definition = current();
    definition.source_sheet = replacement;
    definition.source = {0, 0, 1, 1};
    definition.row_field = 0;
    definition.value_field = 1;
    definition.broken = false;
    definition.visible_only = false;
    assert(editor.update_pivot(summary, definition));
    assert(input(2, 0) == "New" && input(3, 1) == "3" && input(3, 4) == "annotation");
}
void generated_cells_preserve_user_edits(const char *directory) {
    rx::Editor editor;
    const uint32_t source = editor.book.active_id;
    auto set = [&](int row, int column, const char *value) {
        assert(editor.set_cell(source, row, column, value));
    };
    set(0, 0, "Team");
    set(0, 1, "Quarter");
    set(0, 2, "Amount");
    set(1, 0, "East");
    set(1, 1, "Q2");
    set(1, 2, "6");
    set(2, 0, "West");
    set(2, 1, "Q1");
    set(2, 2, "4");

    rx::PivotDefinition definition;
    definition.source_sheet = source;
    definition.source = {0, 0, 4, 2};
    definition.row_field = 0;
    definition.column_field = 1;
    definition.value_field = 2;
    assert(editor.update_pivot(0, definition, "Summary"));
    const uint32_t summary = editor.book.active_id;
    auto current = [&]() { return editor.book.sheet(summary)->pivot; };
    auto refresh = [&]() { return editor.update_pivot(summary, current()); };
    auto cell = [&](int row, int col) { return editor.book.get(summary, row, col); };
    const uint64_t initial_revision = editor.book.revision;
    assert(refresh() && editor.book.revision == initial_revision);
    assert(editor.undo() && !editor.book.sheet(summary));
    assert(editor.redo());
    assert(!cell(1, 1)); // Missing East/Q1 combination inside the report rectangle.
    assert(editor.set_cell(summary, 1, 1, "East note"));
    set(1, 2, "7");
    assert(refresh());
    assert(cell(1, 1)->input == "East note" && cell(1, 2)->input == "7");

    set(3, 0, "East");
    set(3, 1, "Q1");
    set(3, 2, "2");
    const uint64_t before_conflict = editor.book.revision;
    assert(!refresh() && editor.book.revision == before_conflict);
    assert(editor.error == "The pivot summary would overwrite other cells");
    assert(cell(1, 1)->input == "East note" && cell(3, 3)->input == "11");
    assert(editor.undo() && editor.undo() && editor.undo());

    assert(editor.insert_axis(summary, true, 2, 1));
    assert(editor.set_cell(summary, 2, 2, "Inserted row note"));
    assert(refresh());
    assert(cell(1, 1)->input == "East note" && cell(2, 2)->input == "Inserted row note");

    rx::Style style;
    style.italic = 1;
    assert(editor.patch_style(summary, {1, 0, 1, 0}, style, 16));
    assert(!refresh() && cell(1, 0)->style.italic);
    assert(editor.error == "Restore edited summary cells before refreshing the pivot table");
    assert(editor.undo() && !cell(1, 0)->style.italic);

    assert(editor.set_cell(summary, 8, 1, "Outside note"));
    char path[1024];
    assert(std::snprintf(path, sizeof(path), "%s/pivot-ownership.rexl", directory) > 0);
    rx::Text error;
    assert(rx::save_workbook(path, editor.book, error));
    FILE *file = fopen(path, "r+b");
    assert(file);
    // The last sheet's V4 metadata ends with two labels and its ownership array.
    // Expand only the serialized report bottom row to include the unrelated B9 note.
    const size_t ownership_bytes = editor.book.sheet(summary)->pivot_cells.size() * 16;
    const long from_end = static_cast<long>(34 + current().total_label.size() + current().blank_label.size() +
        ownership_bytes);
    const unsigned char larger_row[] = {8, 0, 0, 0};
    assert(fseek(file, -from_end, SEEK_END) == 0);
    assert(fwrite(larger_row, 1, sizeof(larger_row), file) == sizeof(larger_row) && fclose(file) == 0);
    rx::Workbook restored;
    assert(rx::load_workbook(path, restored, error));
    assert(restored.sheet(summary)->pivot.output.r2 == 8);
    assert(editor.replace_book(static_cast<rx::Workbook &&>(restored)));
    assert(refresh());
    assert(current().output.r2 == 3);
    assert(cell(8, 1)->input == "Outside note");
    assert(cell(1, 1)->input == "East note" && cell(2, 2)->input == "Inserted row note");

    assert(rx::save_workbook(path, editor.book, error));
    file = fopen(path, "r+b");
    const unsigned char invalid_owner_row[] = {0xff, 0xff, 0xff, 0x7f};
    assert(file && fseek(file, -static_cast<long>(ownership_bytes), SEEK_END) == 0);
    assert(fwrite(invalid_owner_row, 1, sizeof(invalid_owner_row), file) == sizeof(invalid_owner_row));
    assert(fclose(file) == 0);
    assert(!rx::load_workbook(path, restored, error));

    assert(editor.set_cell(summary, 1, 2, "Manual edit"));
    assert(rx::save_workbook(path, editor.book, error));
    assert(rx::load_workbook(path, restored, error));
    assert(editor.replace_book(static_cast<rx::Workbook &&>(restored)));
    const uint64_t edited_revision = editor.book.revision;
    assert(!refresh() && editor.book.revision == edited_revision);
    assert(cell(1, 2)->input == "Manual edit");
    assert(editor.set_cell(summary, 1, 2, ""));
    assert(!refresh() && !cell(1, 2)); // A manually cleared generated cell remains cleared.
}
}

int main(int argc, char **argv) {
    assert(argc == 2);
    grouped_aggregates(argv[1]);
    typed_grouping();
    numeric_limits();
    pivot_respects_native_text_limit();
    refreshable_summary(argv[1]);
    generated_cells_preserve_user_edits(argv[1]);
    return 0;
}
