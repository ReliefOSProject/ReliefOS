#include "formula.h"
#include "pivot_data.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_utf8_and_addresses() {
    assert(rx::valid_utf8("记账", strlen("记账")));
    const char overlong[] = {char(0xc0), char(0xaf)};
    const char surrogate[] = {char(0xed), char(0xa0), char(0x80)};
    const char truncated[] = {char(0xe4), char(0xb8)};
    assert(!rx::valid_utf8(overlong, sizeof(overlong)));
    assert(!rx::valid_utf8(surrogate, sizeof(surrogate)));
    assert(!rx::valid_utf8(truncated, sizeof(truncated)));
    assert(rx::valid_sheet_name("2026年预算"));
    assert(!rx::valid_sheet_name("bad/name"));

    int row = -1, col = -1;
    assert(rx::parse_address("AA10", row, col));
    assert(row == 9 && col == 26);
    assert(!rx::parse_address("A0", row, col));
    assert(!rx::parse_address("XFE1", row, col));
    rx::Range range;
    assert(rx::parse_cell_range(" $IV$10000 : b$2\t", range));
    assert(range.r1 == 1 && range.c1 == 1 && range.r2 == 9999 && range.c2 == 255);
    assert(rx::parse_cell_range("B2", range));
    assert(range.contains(1, 1) && range.r1 == range.r2 && range.c1 == range.c2);
    assert(!rx::parse_cell_range("B2:B", range));
    assert(!rx::parse_cell_range("B2:B3:D4", range));
    assert(rx::parse_cell_range("C3:XFD1048576", range));
    assert(range.r2 == rx::MaxRows - 1 && range.c2 == rx::MaxCols - 1);
    assert(!rx::parse_cell_range("C3:C1048577", range));
    assert(!rx::parse_cell_range("Sheet1!C3", range));
    assert(!rx::parse_cell_range(":", range));
}

static bool cancel_progress(void *, unsigned, unsigned);

static void test_sparse_model_clone_and_formatting() {
    rx::Workbook source;
    assert(source.init());
    const uint32_t id = source.active_id;
    assert(source.set_input(id, 4, 2, "12.5"));
    rx::Style style;
    style.bold = 1;
    style.background = 0xffe080;
    style.format = rx::NumberFormat::Currency;
    assert(source.sheet(id)->set_style(4, 2, style));
    assert(source.cell_count() == 1);
    assert(source.sheet(id)->used_rows() == 5);
    assert(source.sheet(id)->used_columns() == 3);

    rx::Workbook copy;
    assert(copy.clone_from(source));
    assert(copy.get(id, 4, 2)->style == style);
    assert(copy.get(id, 4, 2)->input == "12.5");
    assert(source.set_input(id, 4, 2, "changed"));
    assert(copy.get(id, 4, 2)->input == "12.5");
    assert(copy.set_input(id, 4, 2, ""));
    assert(copy.get(id, 4, 2)->input.empty());
    assert(copy.get(id, 4, 2)->style == style);

    rx::Text rendered = rx::format_value(rx::Value::string("中文"));
    assert(rendered == "中文");
    rendered = rx::format_value(rx::Value::numeric(12.5), style);
    assert(rendered == "¥12.50");
}

static void test_set_cell_history_and_rejection_are_atomic() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "原始"));
    assert(editor.book.get(id, 0, 0)->input == "原始");
    assert(editor.can_undo());
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0) == nullptr);
    assert(editor.can_redo());
    assert(editor.redo());
    assert(editor.book.get(id, 0, 0)->input == "原始");
    const uint64_t stable_revision = editor.book.revision;

    char oversized[rx::MaxTextBytes + 2];
    memset(oversized, 'x', sizeof(oversized));
    oversized[sizeof(oversized) - 1] = 0;
    const char malformed[] = {char(0xf0), char(0x80), char(0x80), char(0x80), 0};
    assert(!editor.set_cell(id, 1, 0, oversized));
    assert(!editor.set_cell(id, 1, 0, malformed));
    assert(!editor.set_cell(id, rx::MaxRows, 0, "outside"));
    assert(editor.book.revision == stable_revision);
    assert(editor.book.get(id, 1, 0) == nullptr);
    assert(editor.book.get(id, 0, 0)->input == "原始");
}

static void test_copy_paste_fill_and_clear_restore_style() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    rx::Style style;
    style.italic = 1;
    assert(editor.set_cell(id, 0, 0, "=$B$1+B1"));
    assert(editor.book.sheet(id)->set_style(0, 0, style));
    rx::Clipboard clipboard;
    assert(editor.copy_range(id, {0, 0, 0, 0}, clipboard));
    assert(editor.paste(id, 1, 0, clipboard));
    assert(editor.book.get(id, 1, 0)->input == "=$B$1+B2");
    assert(editor.book.get(id, 1, 0)->style == style);

    assert(editor.fill(id, {0, 0, 0, 0}, {0, 0, 3, 0}));
    assert(editor.book.get(id, 3, 0)->input == "=$B$1+B4");
    assert(editor.book.get(id, 3, 0)->style == style);
    assert(editor.clear_range(id, {0, 0, 3, 0}));
    assert(editor.book.get(id, 0, 0)->input.empty());
    assert(editor.book.get(id, 0, 0)->style == style);
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->input == "=$B$1+B1");
    assert(editor.book.get(id, 0, 0)->style == style);
    assert(editor.redo());
    assert(editor.book.get(id, 0, 0)->input.empty());
    assert(editor.style_range(id, {0, 0, 3, 0}, rx::Style{}));
    assert(editor.book.get(id, 0, 0) == nullptr);
}

static void test_cut_paste_preserves_moved_formula_references() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "=B1+$C$1"));
    rx::Clipboard clipboard;
    assert(editor.copy_range(id, {0, 0, 0, 0}, clipboard, true));
    assert(editor.paste(id, 1, 0, clipboard));
    assert(editor.book.get(id, 0, 0) == nullptr);
    assert(editor.book.get(id, 1, 0)->input == "=B1+$C$1");
    assert(!clipboard.cut);
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->input == "=B1+$C$1");
    assert(editor.book.get(id, 1, 0) == nullptr);
    assert(editor.redo());
    assert(editor.book.get(id, 1, 0)->input == "=B1+$C$1");
}

static void test_cut_paste_between_sheets_is_undoable() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t source = editor.book.active_id;
    assert(editor.add_sheet("Target"));
    const uint32_t target = editor.book.active_id;
    assert(editor.set_cell(source, 0, 0, "=B1+'Sheet1'!C$2"));

    rx::Clipboard clipboard;
    assert(editor.copy_range(source, {0, 0, 0, 0}, clipboard, true));
    assert(editor.paste(target, 2, 3, clipboard));
    assert(editor.book.get(source, 0, 0) == nullptr);
    assert(editor.book.get(target, 2, 3)->input == "='Sheet1'!B1+'Sheet1'!C$2");
    assert(!clipboard.cut);
    assert(editor.undo());
    assert(editor.book.get(source, 0, 0)->input == "=B1+'Sheet1'!C$2");
    assert(editor.book.get(target, 2, 3) == nullptr);
    assert(editor.redo());
    assert(editor.book.get(target, 2, 3)->input == "='Sheet1'!B1+'Sheet1'!C$2");
}

static void test_cut_retargets_same_sheet_dependents_and_moved_formulas() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "7"));
    assert(editor.set_cell(id, 0, 1, "=A1"));
    assert(editor.set_cell(id, 0, 2, "=\"A1\"&A1"));
    rx::Clipboard clipboard;
    assert(editor.copy_range(id, {0, 0, 0, 1}, clipboard, true));
    assert(editor.paste(id, 1, 0, clipboard));
    assert(editor.book.get(id, 1, 1)->input == "=A2");
    assert(editor.book.get(id, 0, 2)->input == "=\"A1\"&A2");
    assert(editor.undo());
    assert(editor.book.get(id, 0, 1)->input == "=A1");
    assert(editor.book.get(id, 0, 2)->input == "=\"A1\"&A1");
    assert(editor.book.get(id, 1, 0) == nullptr);
}

static void test_overlapping_cut_retargets_formulas_and_undo_redo() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "1"));
    assert(editor.set_cell(id, 1, 0, "=A1"));
    assert(editor.set_cell(id, 0, 2, "=SUM(A1:A2)"));

    rx::Clipboard clipboard;
    assert(editor.copy_range(id, {0, 0, 1, 0}, clipboard, true));
    assert(editor.paste(id, 1, 0, clipboard));
    assert(editor.book.get(id, 0, 0) == nullptr);
    assert(editor.book.get(id, 1, 0)->input == "1");
    assert(editor.book.get(id, 2, 0)->input == "=A2");
    assert(editor.book.get(id, 0, 2)->input == "=SUM(A2:A3)");
    assert(rx::evaluate(editor.book, id, 0, 2).number == 2.0);

    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->input == "1");
    assert(editor.book.get(id, 1, 0)->input == "=A1");
    assert(editor.book.get(id, 2, 0) == nullptr);
    assert(editor.book.get(id, 0, 2)->input == "=SUM(A1:A2)");
    assert(editor.redo());
    assert(editor.book.get(id, 0, 0) == nullptr);
    assert(editor.book.get(id, 1, 0)->input == "1");
    assert(editor.book.get(id, 2, 0)->input == "=A2");
    assert(editor.book.get(id, 0, 2)->input == "=SUM(A2:A3)");
}

static void test_cut_retargets_cross_sheet_references_and_preserves_moved_context() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t source = editor.book.active_id;
    assert(editor.add_sheet("Target"));
    const uint32_t target = editor.book.active_id;
    assert(editor.add_sheet("Observer"));
    const uint32_t observer = editor.book.active_id;
    assert(editor.set_cell(source, 0, 0, "=Z100"));
    assert(editor.set_cell(source, 0, 2, "=A1"));
    assert(editor.set_cell(source, 1, 0, "1"));
    assert(editor.set_cell(source, 2, 0, "2"));
    assert(editor.set_cell(target, 1, 1, "='Sheet1'!A1"));
    assert(editor.set_cell(observer, 0, 0, "='Sheet1'!A1&\" Sheet1!A1\""));

    rx::Clipboard clipboard;
    assert(editor.copy_range(source, {0, 0, 0, 0}, clipboard, true));
    assert(editor.paste(target, 3, 3, clipboard));
    assert(editor.book.get(target, 3, 3)->input == "='Sheet1'!Z100");
    assert(editor.book.get(source, 0, 2)->input == "='Target'!D4");
    assert(editor.book.get(target, 1, 1)->input == "='Target'!D4");
    assert(editor.book.get(observer, 0, 0)->input == "='Target'!D4&\" Sheet1!A1\"");
    assert(editor.undo());
    assert(editor.book.get(source, 0, 0)->input == "=Z100");
    assert(editor.book.get(observer, 0, 0)->input == "='Sheet1'!A1&\" Sheet1!A1\"");

    assert(editor.set_cell(source, 2, 2, "=SUM(A1:A2)"));
    assert(editor.copy_range(source, {0, 0, 1, 0}, clipboard, true));
    assert(editor.paste(target, 5, 0, clipboard));
    assert(editor.book.get(source, 2, 2)->input == "=SUM('Target'!A6:'Target'!A7)");
}

static void test_cut_rejects_partial_dependent_range_overlap_atomically() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "1"));
    assert(editor.set_cell(id, 1, 0, "2"));
    assert(editor.set_cell(id, 0, 2, "=SUM(A1:A3)"));
    rx::Clipboard clipboard;
    assert(editor.copy_range(id, {0, 0, 1, 0}, clipboard, true));
    const uint64_t revision = editor.book.revision;
    assert(!editor.paste(id, 0, 1, clipboard));
    assert(editor.book.revision == revision);
    assert(editor.book.get(id, 0, 0)->input == "1");
    assert(editor.book.get(id, 1, 0)->input == "2");
    assert(editor.book.get(id, 0, 2)->input == "=SUM(A1:A3)");
    assert(editor.book.get(id, 0, 1) == nullptr);
    assert(clipboard.cut);
    assert(editor.error == "剪切范围与公式引用范围部分重叠，操作未执行");
}

static void test_cancelled_cut_does_not_change_book_or_clipboard() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t source = editor.book.active_id;
    assert(editor.add_sheet("Target"));
    const uint32_t target = editor.book.active_id;
    assert(editor.set_cell(source, 0, 0, "5"));
    assert(editor.set_cell(source, 0, 1, "=A1"));
    rx::Clipboard clipboard;
    assert(editor.copy_range(source, {0, 0, 0, 0}, clipboard, true));
    const uint64_t revision = editor.book.revision;
    editor.progress = cancel_progress;
    assert(!editor.paste(target, 2, 2, clipboard));
    assert(editor.book.revision == revision);
    assert(editor.book.get(source, 0, 0)->input == "5");
    assert(editor.book.get(source, 0, 1)->input == "=A1");
    assert(editor.book.get(target, 2, 2) == nullptr);
    assert(clipboard.cut);
}

static void test_structural_edits_rewrite_references_and_undo() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 1, 0, "kept"));
    assert(editor.set_cell(id, 0, 2, "=$A$2+A2"));
    assert(editor.insert_axis(id, true, 1, 1));
    assert(editor.book.get(id, 2, 0)->input == "kept");
    assert(editor.book.get(id, 0, 2)->input == "=$A$3+A3");
    assert(editor.delete_axis(id, true, 2, 1));
    assert(strstr(editor.book.get(id, 0, 2)->input.c_str(), "#REF!") != nullptr);
    assert(editor.undo());
    assert(editor.book.get(id, 2, 0)->input == "kept");
    assert(editor.book.get(id, 0, 2)->input == "=$A$3+A3");
}

static void test_merge_guards_and_discard() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "keep"));
    assert(editor.set_cell(id, 0, 1, "must-confirm"));
    assert(!editor.merge(id, {0, 0, 0, 1}, false, false));
    assert(editor.book.get(id, 0, 1)->input == "must-confirm");
    assert(editor.merge(id, {0, 0, 0, 1}, false, true));
    assert(editor.book.get(id, 0, 0)->input == "keep");
    assert(editor.book.get(id, 0, 1) == nullptr);
    assert(!editor.insert_axis(id, false, 1, 1));
    assert(editor.merge(id, {0, 0, 0, 1}, true));
    assert(editor.book.sheet(id)->merges.empty());
}

static bool cancel_progress(void *, unsigned, unsigned) { return false; }

static void test_sort_filter_replace_and_sheet_history() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "商品"));
    assert(editor.set_cell(id, 0, 1, "数量"));
    assert(editor.set_cell(id, 1, 0, "梨"));
    assert(editor.set_cell(id, 1, 1, "3"));
    assert(editor.set_cell(id, 2, 0, "苹果"));
    assert(editor.set_cell(id, 2, 1, "1"));
    assert(editor.sort(id, {0, 0, 2, 1}, 1, false, true));
    assert(editor.book.get(id, 1, 0)->input == "苹果");
    assert(editor.book.get(id, 1, 1)->input == "1");

    assert(editor.set_filter(id, {0, 0, 2, 1}, 0, "梨", 1, true));
    assert(!editor.book.sheet(id)->row_visible(1));
    assert(editor.book.sheet(id)->row_visible(2));
    assert(editor.clear_filter(id));
    assert(editor.book.sheet(id)->row_visible(1));

    unsigned replaced = 0;
    assert(editor.set_cell(id, 3, 0, "梨梨"));
    assert(editor.replace_all(id, "梨", "桃", true, &replaced));
    assert(replaced == 3);
    assert(editor.book.get(id, 3, 0)->input == "桃桃");
    assert(editor.book.get(id, 2, 0)->input == "桃");
    assert(editor.undo());
    assert(editor.book.get(id, 3, 0)->input == "梨梨");
    assert(editor.book.get(id, 2, 0)->input == "梨");

    assert(editor.add_sheet("第二季度"));
    const uint32_t added = editor.book.active_id;
    assert(editor.rename_sheet(added, "季度二"));
    assert(editor.book.sheet(added)->name == "季度二");
    assert(editor.move_sheet(added, -1));
    assert(editor.book.sheets[0].id == added);
    assert(editor.delete_sheet(added));
    assert(editor.book.sheets.size() == 1);
}

static void test_sort_does_not_move_cells_outside_selected_columns() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "商品"));
    assert(editor.set_cell(id, 0, 1, "数量"));
    assert(editor.set_cell(id, 1, 0, "梨"));
    assert(editor.set_cell(id, 1, 1, "3"));
    assert(editor.set_cell(id, 1, 2, "=$D$1"));
    assert(editor.set_cell(id, 2, 0, "苹果"));
    assert(editor.set_cell(id, 2, 1, "1"));
    assert(editor.set_cell(id, 2, 2, "=$D$2"));

    assert(editor.sort(id, {0, 0, 2, 1}, 1, false, true));
    assert(editor.book.get(id, 1, 0)->input == "苹果");
    assert(editor.book.get(id, 2, 0)->input == "梨");
    assert(editor.book.get(id, 1, 2)->input == "=$D$1");
    assert(editor.book.get(id, 2, 2)->input == "=$D$2");
}

static void test_bulk_paste_merges_sparse_cells_and_undoes() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    constexpr int count = 1200;
    for (int i = 0; i < count; ++i) {
        char keep[32], source[32];
        snprintf(keep, sizeof(keep), "keep-%d", i);
        snprintf(source, sizeof(source), "paste-%d", i);
        assert(editor.set_cell(id, 4000 + i, 0, keep));
        assert(editor.set_cell(id, 6000 + i, 0, source));
    }

    rx::Clipboard clipboard;
    assert(editor.copy_range(id, {6000, 0, 6000 + count - 1, 0}, clipboard));
    assert(editor.paste(id, 0, 0, clipboard));
    assert(editor.book.get(id, 0, 0)->input == "paste-0");
    assert(editor.book.get(id, count - 1, 0)->input == "paste-1199");
    assert(editor.book.get(id, 4000, 0)->input == "keep-0");
    assert(editor.book.get(id, 4000 + count - 1, 0)->input == "keep-1199");
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0) == nullptr);
    assert(editor.book.get(id, 4000, 0)->input == "keep-0");
}

static void test_cancelled_sort_does_not_change_cells() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "z"));
    assert(editor.set_cell(id, 1, 0, "a"));
    const uint64_t revision = editor.book.revision;
    editor.progress = cancel_progress;
    assert(!editor.sort(id, {0, 0, 1, 0}, 0, false, false));
    assert(editor.book.revision == revision);
    assert(editor.book.get(id, 0, 0)->input == "z");
    assert(editor.book.get(id, 1, 0)->input == "a");
}

static void test_view_and_resize_changes_are_undoable() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.resize_axis(id, true, 2, 2, 40));
    assert(editor.book.sheet(id)->row_heights.size() == 4);
    assert(editor.book.sheet(id)->row_heights[2] == 40);
    assert(editor.undo());
    assert(editor.book.sheet(id)->row_heights.empty());
    assert(editor.redo());
    assert(editor.book.sheet(id)->row_heights[3] == 40);

    assert(editor.resize_axis(id, false, 1, 1, 140));
    assert(editor.book.sheet(id)->column_widths[1] == 140);
    assert(editor.set_view(id, true, true, false, 125));
    assert(editor.book.sheet(id)->freeze_row);
    assert(editor.book.sheet(id)->freeze_column);
    assert(!editor.book.sheet(id)->gridlines);
    assert(editor.book.sheet(id)->zoom == 125);
    assert(editor.undo());
    assert(!editor.book.sheet(id)->freeze_row);
    assert(editor.book.sheet(id)->gridlines);
    assert(editor.book.sheet(id)->zoom == 100);
}

static void test_patch_style_changes_only_masked_properties_and_undoes_once() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    rx::Style first;
    first.foreground = 0x123456;
    first.background = 0xffe0a0;
    first.size = 18;
    first.italic = 1;
    first.format = rx::NumberFormat::Percent;
    rx::Style second;
    second.foreground = 0x654321;
    second.alignment = rx::Alignment::Right;
    second.wrap = 1;
    assert(editor.book.sheet(id)->set_style(0, 0, first));
    assert(editor.book.sheet(id)->set_style(0, 1, second));
    const rx::Style original_first = first;
    const rx::Style original_second = second;

    rx::Style patch;
    patch.bold = 1;
    patch.foreground = 0xff0000;
    patch.size = 16;
    patch.format = rx::NumberFormat::Number;
    assert(editor.patch_style(id, {0, 0, 0, 1}, patch, 1 | 4 | 8 | 256));
    first.bold = 1;
    first.foreground = 0xff0000;
    first.size = 16;
    first.format = rx::NumberFormat::Number;
    second.bold = 1;
    second.foreground = 0xff0000;
    second.size = 16;
    second.format = rx::NumberFormat::Number;
    assert(editor.book.get(id, 0, 0)->style == first);
    assert(editor.book.get(id, 0, 1)->style == second);
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->style == original_first);
    assert(editor.book.get(id, 0, 1)->style == original_second);
}

static void test_clear_modes_and_duplicate_sheet()
{
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    const char *name = "一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十一";
    assert(rx::valid_sheet_name(name));
    assert(editor.rename_sheet(id, name));
    assert(editor.set_cell(id, 0, 0, "4"));
    assert(editor.set_cell(id, 0, 1, "=A1*2"));
    rx::Style color;
    color.background = 0xe8e0b2;
    assert(editor.style_range(id, {0, 0, 0, 2}, color));
    assert(editor.style_range(id, {0, 0, 0, 2}, rx::Style{}));
    assert(editor.book.get(id, 0, 1)->input == "=A1*2");
    assert(editor.book.get(id, 0, 1)->style == rx::Style{});
    assert(!editor.book.get(id, 0, 2));
    assert(editor.undo());
    assert(editor.book.get(id, 0, 2)->style == color);
    assert(editor.clear_range(id, {0, 0, 0, 2}, true));
    assert(!editor.book.cell_count());
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->input == "4");
    assert(editor.book.get(id, 0, 1)->style == color);
    assert(editor.resize_axis(id, false, 1, 1, 160));
    assert(editor.set_view(id, true, false, false, 130));
    assert(editor.merge(id, {2, 0, 2, 1}));
    assert(editor.add_sheet("Another"));
    uint32_t other = editor.book.active_id;
    editor.book.active_id = id;
    editor.progress = cancel_progress;
    assert(!editor.duplicate_sheet(id));
    assert(editor.book.sheets.size() == 2 && editor.book.active_id == id);
    editor.progress = nullptr;
    assert(editor.duplicate_sheet(id));
    uint32_t copy = editor.book.active_id;
    assert(copy != id && copy != other && editor.book.sheets.size() == 3);
    assert(editor.book.sheets[1].id == copy && editor.book.sheets[2].id == other);
    const rx::Sheet *sheet = editor.book.sheet(copy);
    assert(rx::valid_sheet_name(sheet->name.c_str()));
    assert(strstr(sheet->name.c_str(), " (2)"));
    assert(sheet->merges.size() == 1 && sheet->column_widths[1] == 160);
    assert(sheet->freeze_row && !sheet->gridlines && sheet->zoom == 130);
    assert(sheet->get(0, 1)->style == color);
    assert(editor.undo() && !editor.book.sheet(copy));
    assert(editor.redo() && editor.book.sheet(copy));
    assert(editor.set_cell(copy, 0, 0, "10"));
    assert(rx::evaluate(editor.book, copy, 0, 1).number == 20);
    assert(rx::evaluate(editor.book, id, 0, 1).number == 8);
    assert(editor.duplicate_sheet(id));
    assert(strstr(editor.book.sheet(editor.book.active_id)->name.c_str(), " (3)"));
}

static void test_fill_series() {
    rx::Editor editor;
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "2"));
    assert(editor.set_cell(id, 0, 1, "=A1*5"));
    assert(editor.set_cell(id, 2, 0, "old value"));
    rx::Style style;
    style.format = rx::NumberFormat::Currency;
    assert(editor.style_range(id, {2, 0, 2, 0}, style));
    assert(editor.fill_series(id, {0, 0, 3, 1}, true, false, 2.5));
    assert(editor.book.get(id, 0, 1)->input == "=A1*5");
    assert(rx::evaluate(editor.book, id, 1, 0).number == 4.5);
    assert(rx::evaluate(editor.book, id, 3, 1).number == 17.5);
    assert(editor.book.get(id, 2, 0)->style == style);
    assert(editor.undo() && editor.book.get(id, 2, 0)->input == "old value");
    assert(editor.redo() && rx::evaluate(editor.book, id, 2, 0).number == 7);

    assert(editor.fill_series(id, {0, 0, 1, 3}, false, true, -2));
    assert(rx::evaluate(editor.book, id, 0, 2).number == 8);
    assert(rx::evaluate(editor.book, id, 1, 3).number == -36);
    const uint64_t revision = editor.book.revision;
    assert(!editor.fill_series(id, {0, 0, 4, 4}, true, false, 99));
    assert(!editor.fill_series(id, {0, 0, 2, 0}, true, true, 1e308));
    assert(editor.book.revision == revision);
    assert(rx::evaluate(editor.book, id, 1, 0).number == 4.5);
    editor.progress = cancel_progress;
    assert(!editor.fill_series(id, {0, 0, 2, 0}, true, false, 5));
    assert(editor.book.revision == revision);
}

static void test_remove_duplicates_keeps_first_row_and_compacts_selection() {
    rx::Editor editor;
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "Alpha"));
    assert(editor.set_cell(id, 1, 0, "Alpha"));
    assert(editor.set_cell(id, 1, 1, "10"));
    assert(editor.set_cell(id, 1, 2, "first"));
    assert(editor.set_cell(id, 2, 0, "ALPHA"));
    assert(editor.set_cell(id, 2, 1, "=5+5"));
    assert(editor.set_cell(id, 2, 2, "discard"));
    assert(editor.set_cell(id, 2, 3, "outside"));
    assert(editor.set_cell(id, 3, 0, "alpha"));
    assert(editor.set_cell(id, 3, 1, "10", true));
    assert(editor.set_cell(id, 3, 2, "=D4"));
    assert(editor.set_cell(id, 4, 0, "other"));
    assert(editor.set_cell(id, 4, 1, "9"));
    assert(editor.set_cell(id, 5, 0, "alpha"));
    assert(editor.set_cell(id, 5, 1, "10"));
    rx::Style style;
    style.bold = 1;
    assert(editor.style_range(id, {4, 2, 4, 2}, style));

    rx::Array<int> keys;
    assert(keys.push(0) && keys.push(1));
    unsigned removed = 0;
    const uint64_t revision = editor.book.revision;
    editor.progress = cancel_progress;
    assert(!editor.remove_duplicates(id, {0, 0, 5, 2}, keys, true, removed));
    assert(!removed && editor.book.revision == revision);
    editor.progress = nullptr;
    assert(editor.remove_duplicates(id, {0, 0, 5, 2}, keys, true, removed));
    assert(removed == 2);
    assert(editor.book.get(id, 0, 0)->input == "Alpha");
    assert(editor.book.get(id, 1, 2)->input == "first");
    assert(editor.book.get(id, 2, 1)->literal);
    assert(editor.book.get(id, 2, 2)->input == "=D3");
    assert(editor.book.get(id, 2, 3)->input == "outside");
    assert(editor.book.get(id, 3, 2)->style == style);
    assert(editor.book.get(id, 4, 0) == nullptr && editor.book.get(id, 5, 0) == nullptr);
    assert(editor.undo() && editor.book.get(id, 2, 2)->input == "discard");
    assert(editor.redo() && editor.book.get(id, 2, 2)->input == "=D3");
    assert(editor.merge(id, {1, 4, 3, 4}));
    assert(editor.remove_duplicates(id, {0, 0, 3, 2}, keys, true, removed));
    assert(removed == 0);
    assert(!editor.remove_duplicates(id, {0, 0, 3, 4}, keys, true, removed));
}

static void test_text_to_columns_preserves_quoted_data_and_undoes() {
    rx::Editor editor;
    const uint32_t id = editor.book.active_id;
    const char *record = "\"a,b\",007,21.5,=2+3,";
    assert(editor.set_cell(id, 0, 0, record));
    assert(editor.set_cell(id, 1, 0, "\"两\n行\",\"x\"\"y\""));
    assert(editor.set_cell(id, 2, 0, "=SUM(1,2)"));
    assert(editor.set_cell(id, 3, 0, "no delimiter"));
    assert(editor.set_cell(id, 0, 4, "existing"));
    rx::Style style;
    style.italic = 1;
    assert(editor.style_range(id, {0, 4, 0, 4}, style));

    const uint64_t revision = editor.book.revision;
    assert(editor.split_text(id, {0, 0, 3, 0}, ',', false) == rx::SplitResult::OverwriteRequired);
    assert(editor.book.revision == revision && editor.book.get(id, 0, 0)->input == record);
    assert(editor.split_text(id, {0, 0, 3, 0}, ',', true) == rx::SplitResult::Applied);
    assert(editor.book.get(id, 0, 0)->input == "a,b");
    assert(editor.book.get(id, 0, 1)->literal && editor.book.get(id, 0, 1)->input == "007");
    assert(rx::evaluate(editor.book, id, 0, 2).number == 21.5);
    assert(editor.book.get(id, 0, 3)->literal && editor.book.get(id, 0, 3)->input == "=2+3");
    assert(editor.book.get(id, 0, 4)->input.empty() && editor.book.get(id, 0, 4)->style == style);
    assert(editor.book.get(id, 1, 0)->input == "两\n行");
    assert(editor.book.get(id, 1, 1)->input == "x\"y");
    assert(editor.book.get(id, 2, 0)->input == "=SUM(1,2)");
    assert(editor.book.get(id, 3, 0)->input == "no delimiter");
    assert(editor.undo() && editor.book.get(id, 0, 4)->input == "existing");
    assert(editor.book.get(id, 0, 0)->input == record);
    assert(editor.redo() && editor.book.get(id, 0, 4)->input.empty());

    assert(editor.set_cell(id, 4, 0, "a,b"));
    assert(editor.set_cell(id, 5, 0, "\"unclosed,b"));
    assert(editor.split_text(id, {4, 0, 5, 0}, ',', true) == rx::SplitResult::Failed);
    assert(editor.book.get(id, 4, 0)->input == "a,b" && !editor.book.get(id, 4, 1));
    assert(editor.set_cell(id, 0, rx::MaxCols - 1, "a|b"));
    assert(editor.split_text(id, {0, rx::MaxCols - 1, 0, rx::MaxCols - 1}, '|', true) ==
           rx::SplitResult::Failed);
    assert(editor.book.get(id, 0, rx::MaxCols - 1)->input == "a|b");
}

static void test_conditional_formatting_and_edit_history() {
    using namespace rx;
    Editor editor;
    const uint32_t id=editor.book.active_id;
    assert(editor.set_cell(id,0,0,"2") && editor.set_cell(id,0,1,"=A1*3"));
    Array<ConditionalRule> rules;
    ConditionalRule red;
    red.range={0,1,2,1}; red.condition=Condition::Between; red.number=5; red.upper=8;
    ConditionalRule amber=red;
    amber.condition=Condition::Greater; amber.number=3; amber.upper=0; amber.fill=0xffeb9c;
    ConditionalRule text;
    text.range={0,2,0,2}; text.condition=Condition::TextContains;
    assert(text.text.set("商品a"));
    assert(rules.push(red) && rules.push(amber) && rules.push(text));
    auto fill=[&](int row,int col,uint32_t expected) {
        uint32_t color=0;
        return editor.book.sheet(id)->conditional_fill(row,col,evaluate(editor.book,id,row,col),color) && color==expected;
    };
    assert(editor.set_cell(id,0,2,"促销商品A"));
    assert(editor.set_conditional_rules(id,rules));
    assert(fill(0,1,red.fill) && fill(0,2,text.fill));
    assert(!fill(0,0,red.fill) && !fill(1,1,red.fill));
    assert(editor.book.get(id,0,1)->style==Style{});
    assert(editor.undo() && !fill(0,1,red.fill));
    assert(editor.redo() && fill(0,1,red.fill));
    assert(editor.set_cell(id,0,0,"4") && fill(0,1,amber.fill));
    assert(editor.undo() && fill(0,1,red.fill));
    rules[0]=amber; rules[1]=red;
    assert(editor.set_conditional_rules(id,rules) && fill(0,1,amber.fill));
    const uint64_t revision=editor.book.revision;
    assert(editor.set_conditional_rules(id,rules) && editor.book.revision==revision);
    rules[0].fill=0x1000000;
    assert(!editor.set_conditional_rules(id,rules) && fill(0,1,amber.fill));
    assert(editor.set_view(id,false,false,true,125));
    assert(editor.undo() && fill(0,1,amber.fill));
    assert(editor.insert_axis(id,true,0,1));
    assert(fill(1,1,amber.fill) && !fill(0,1,amber.fill));
    assert(editor.delete_axis(id,false,1,1));
    const Sheet *sheet=editor.book.sheet(id);
    assert(sheet->conditional_rules.size()==1 && sheet->conditional_rules[0].range.c1==1);
    assert(editor.undo() && fill(1,1,amber.fill));
    assert(editor.duplicate_sheet(id));
    const Sheet *copy=editor.book.sheet(editor.book.active_id);
    assert(copy->id!=id && copy->conditional_rules.size()==3 && copy->conditional_rules[0].fill==amber.fill);
    ConditionalRule blank;
    blank.condition=Condition::Blank;
    assert(blank.matches(Value{}) && blank.matches(Value::string("")) && !blank.matches(Value::numeric(0)));
    blank.condition=Condition::NotBlank;
    assert(!blank.matches(Value{}) && blank.matches(Value::boolean(false)));
    blank.condition=Condition::Error;
    assert(blank.matches(Value::failure("#DIV/0!")) && !blank.matches(Value::string("#DIV/0!")));
    red.condition=Condition::Equal;
    assert(red.matches(Value::numeric(5)) && !red.matches(Value::string("5")));
    red.condition=Condition::NotEqual;
    assert(red.matches(Value::numeric(5.5)) && !red.matches(Value::numeric(5)));
    red.condition=Condition::Less;
    assert(red.matches(Value::numeric(4.9)) && !red.matches(Value::numeric(5)));
}

static void test_validation_chart_and_wide_coordinate_history() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    const int far_row = rx::MaxRows - 1, far_column = rx::MaxCols - 1;
    assert(editor.set_cell(id, 0, 0, "existing value"));
    assert(editor.set_cell(id, 262144, 0, "distinct coordinate over 32 bits"));
    assert(editor.set_cell(id, far_row, far_column, "9"));
    assert(editor.clear_range(id, {0, 0, far_row, far_column}));
    assert(editor.book.cell_count() == 0);
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->input == "existing value");
    assert(editor.book.get(id, 262144, 0)->input == "distinct coordinate over 32 bits");
    assert(editor.book.get(id, far_row, far_column)->input == "9");

    rx::ValidationRule choices;
    choices.range = {0, 0, 1, 0};
    assert(choices.options.set("Open\nClosed\n待确认\n=literal"));
    rx::Array<rx::ValidationRule> rules;
    assert(rules.push(choices));
    assert(editor.set_validation_rules(id, rules));
    assert(editor.book.get(id, 0, 0)->input == "existing value");
    const uint64_t before = editor.book.revision;
    assert(!editor.set_cell(id, 0, 0, "invalid"));
    assert(editor.book.revision == before);
    assert(!editor.set_cell(id, 0, 0, "=literal"));
    assert(editor.set_cell(id, 0, 0, "=literal", true));
    assert(rx::evaluate(editor.book, id, 0, 0).text == "=literal");
    assert(editor.set_cell(id, 0, 0, "待确认"));
    assert(editor.set_cell(id, 0, 1, "Closed"));
    assert(editor.set_cell(id, 1, 1, "invalid"));
    rx::Clipboard copy;
    assert(editor.copy_range(id, {0, 1, 1, 1}, copy));
    assert(!editor.paste(id, 0, 0, copy));
    assert(editor.book.get(id, 0, 0)->input == "待确认" && !editor.book.get(id, 1, 0));
    assert(editor.set_cell(id, 0, 0, ""));
    assert(editor.undo());
    assert(editor.book.get(id, 0, 0)->input == "待确认");

    rx::ChartDefinition chart;
    chart.source = {0, 0, 1, 1};
    chart.kind = rx::ChartKind::Line;
    assert(chart.title.set("Status"));
    rx::Array<rx::ChartDefinition> charts;
    assert(charts.push(chart) && editor.set_charts(id, charts));
    // Insert inside the two source rows and keep both rules aligned.
    assert(editor.insert_axis(id, true, 1, 1) == false); // far-right value is already on the last row
    assert(editor.set_cell(id, far_row, far_column, ""));
    assert(editor.insert_axis(id, true, 1, 1));
    assert(editor.book.sheet(id)->charts[0].source.r2 == 2);
    assert(editor.book.sheet(id)->validation_rules[0].range.r2 == 2);
    assert(editor.undo());
    assert(editor.book.sheet(id)->charts[0] == chart);
    assert(editor.book.sheet(id)->validation_rules[0] == choices);
    assert(editor.undo());
    assert(editor.undo());
    assert(editor.book.sheet(id)->charts.empty());
    assert(editor.redo());
    assert(editor.book.sheet(id)->charts[0] == chart);
    assert(editor.duplicate_sheet(id));
    assert(editor.book.sheet(editor.book.active_id)->charts[0] == chart);
    assert(editor.book.sheet(editor.book.active_id)->validation_rules[0] == choices);
}

static void test_date_formats_in_filters_and_pivot_labels() {
    rx::Editor editor;
    assert(editor.book.init());
    const uint32_t id = editor.book.active_id;
    assert(editor.set_cell(id, 0, 0, "Date"));
    assert(editor.set_cell(id, 0, 1, "Time"));
    assert(editor.set_cell(id, 0, 2, "Hours"));
    assert(editor.set_cell(id, 1, 0, "=DATE(2024,2,29)"));
    assert(editor.set_cell(id, 1, 1, "0.5"));
    assert(editor.set_cell(id, 1, 2, "3"));
    assert(editor.set_cell(id, 2, 0, "45352"));
    assert(editor.set_cell(id, 2, 1, "0.75"));
    assert(editor.set_cell(id, 2, 2, "4"));
    rx::Style style;
    style.format = rx::NumberFormat::Date;
    assert(editor.patch_style(id, {1, 0, 2, 0}, style, 256));
    style.format = rx::NumberFormat::Time;
    assert(editor.patch_style(id, {1, 1, 2, 1}, style, 256));
    assert(editor.set_filter(id, {0, 0, 2, 2}, 0, "2024-02-29", 1, true));
    assert(editor.book.sheet(id)->row_visible(1));
    assert(!editor.book.sheet(id)->row_visible(2));
    assert(editor.set_filter(id, {0, 0, 2, 2}, 0, "2024-03-01", 1, true));
    assert(editor.set_filter(id, {0, 0, 2, 2}, 1, "18:00", 0, true));
    assert(editor.book.sheet(id)->row_visible(2));

    rx::PivotOptions options;
    options.row_column = 0;
    options.column_column = 1;
    options.value_column = 2;
    options.visible_only = true;
    rx::Array<rx::Cell> cells;
    assert(rx::build_pivot(editor.book, id, {0, 0, 2, 2}, options, cells) == rx::PivotStatus::Ready);
    assert(cells[1].row == 0 && cells[1].col == 1);
    assert(cells[1].input == "0.75" && cells[1].style.format == rx::NumberFormat::Time);
    assert(cells[3].row == 1 && cells[3].col == 0);
    assert(cells[3].input == "45352" && cells[3].style.format == rx::NumberFormat::Date);
}

int main() {
    test_utf8_and_addresses();
    test_cut_paste_preserves_moved_formula_references();
    test_sparse_model_clone_and_formatting();
    test_set_cell_history_and_rejection_are_atomic();
    test_copy_paste_fill_and_clear_restore_style();
    test_structural_edits_rewrite_references_and_undo();
    test_merge_guards_and_discard();
    test_sort_filter_replace_and_sheet_history();
    test_sort_does_not_move_cells_outside_selected_columns();
    test_bulk_paste_merges_sparse_cells_and_undoes();
    test_cut_paste_between_sheets_is_undoable();
    test_cut_retargets_same_sheet_dependents_and_moved_formulas();
    test_overlapping_cut_retargets_formulas_and_undo_redo();
    test_cut_retargets_cross_sheet_references_and_preserves_moved_context();
    test_cut_rejects_partial_dependent_range_overlap_atomically();
    test_cancelled_cut_does_not_change_book_or_clipboard();
    test_cancelled_sort_does_not_change_cells();
    test_view_and_resize_changes_are_undoable();
    test_patch_style_changes_only_masked_properties_and_undoes_once();
    test_clear_modes_and_duplicate_sheet();
    test_fill_series();
    test_remove_duplicates_keeps_first_row_and_compacts_selection();
    test_text_to_columns_preserves_quoted_data_and_undoes();
    test_conditional_formatting_and_edit_history();
    test_validation_chart_and_wide_coordinate_history();
    test_date_formats_in_filters_and_pivot_labels();
    return 0;
}
