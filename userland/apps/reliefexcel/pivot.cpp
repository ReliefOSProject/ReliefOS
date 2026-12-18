#include "pivot.h"
#include "pivot_data.h"
#include "../fltk_support.h"

#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Return_Button.H>
#include <cstdio>

namespace rx {
namespace {

bool menu_label(Text &label, const PivotField &field) {
    char column[12], buffer[256];
    if (!column_label(field.column, column, sizeof(column))) return false;
    int length = std::snprintf(buffer, sizeof(buffer), "%s  ", column);
    if (length < 0 || static_cast<size_t>(length) >= sizeof(buffer)) return false;
    size_t at = static_cast<size_t>(length);
    const char *caption = field.caption.c_str();
    size_t bytes = field.caption.size();
    if (bytes > 112) {
        bytes = 112;
        while ((static_cast<unsigned char>(caption[bytes]) & 0xc0) == 0x80) --bytes;
    }
    for (size_t i = 0; i < bytes; ++i) {
        unsigned char byte = static_cast<unsigned char>(caption[i]);
        if (byte == '&') buffer[at++] = '&';
        buffer[at++] = byte < 0x20 || byte == 0x7f ? ' ' : caption[i];
    }
    if (bytes < field.caption.size()) {
        memcpy(buffer + at, "…", 3);
        at += 3;
    }
    return label.set(buffer, at);
}

bool configure_fields(Editor &editor, PivotDefinition &definition, bool editing) {
    Array<PivotField> fields;
    const PivotStatus status = pivot_fields(editor.book, definition.source_sheet, definition.source, fields);
    if (status != PivotStatus::Ready) {
        fl_alert("%s", T(pivot_status_message(status)));
        return false;
    }

    Array<Text> menu_text;
    Array<Fl_Menu_Item> menu;
    if (!menu_text.resize(fields.size()) || !menu.resize(fields.size() + 2)) {
        fl_alert("%s", T("Not enough memory"));
        return false;
    }
    menu[0].label(T("None"));
    for (size_t i = 0; i < fields.size(); ++i) {
        if (!menu_label(menu_text[i], fields[i])) {
            fl_alert("%s", T("Not enough memory"));
            return false;
        }
        menu[i + 1].label(menu_text[i].c_str());
    }

    auto menu_index = [&](int column, int fallback) {
        if (editing)
            for (size_t i=0; i<fields.size(); ++i)
                if (fields[i].column == column) return static_cast<int>(i);
        return fallback;
    };
    bool accepted = false;
    Fl_Group *previous = Fl_Group::current();
    Fl_Group::current(nullptr);
    {
        Fl_Double_Window dialog(568, 318, editing ? T("Edit pivot summary") : T("Pivot table"));
        Fl_Choice rows(185, 18, 362, 30, T("Group rows by:"));
        Fl_Choice columns(185, 57, 362, 30, T("Group columns by:"));
        Fl_Choice values(185, 96, 362, 30, T("Summarize field:"));
        Fl_Choice operation(185, 135, 362, 30, T("Calculate:"));
        Fl_Check_Button visible(180, 175, 363, 25, T("Only use rows visible after filtering"));
        visible.value(definition.visible_only);
        Fl_Box explanation(20, 208, 528, 51, editing
            ? T("Applies these settings to the generated summary cells.")
            : T("The first row supplies field names. The summary is saved in a new worksheet."));
        explanation.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        Fl_Button cancel(274, 271, 102, 31, T("Cancel"));
        Fl_Return_Button create(386, 271, 162, 31, editing ? T("Apply and refresh") : T("Create summary"));
        rows.menu(menu.data() + 1);
        rows.value(menu_index(definition.row_field, 0));
        columns.menu(menu.data());
        columns.value(menu_index(definition.column_field, -1) + 1);
        values.menu(menu.data() + 1);
        values.value(menu_index(definition.value_field, fields.size() > 1 ? 1 : 0));
        const char *operations[] = {T("Sum"), T("Count"), T("Average"), T("Minimum"), T("Maximum")};
        for (const char *item : operations)
            operation.add(item);
        operation.value(static_cast<int>(definition.operation));

        struct Dialog {
            Fl_Double_Window &window;
            Fl_Choice &rows, &columns, &values, &operation;
            Fl_Check_Button &visible;
            const Array<PivotField> &fields;
            PivotDefinition &definition;
            bool &accepted;
        } state{dialog, rows, columns, values, operation, visible, fields, definition, accepted};
        cancel.shortcut(FL_Escape);
        cancel.callback([](Fl_Widget *, void *context) { static_cast<Fl_Window *>(context)->hide(); }, &dialog);
        create.callback([](Fl_Widget *, void *context) {
            auto &state = *static_cast<Dialog *>(context);
            int row = state.rows.value(), column = state.columns.value();
            if (column > 0 && column - 1 == row) {
                fl_alert("%s", T(pivot_status_message(PivotStatus::InvalidFields)));
                return;
            }
            state.definition.row_field = state.fields[static_cast<size_t>(row)].column;
            state.definition.column_field = column > 0 ? state.fields[static_cast<size_t>(column - 1)].column : -1;
            state.definition.value_field = state.fields[static_cast<size_t>(state.values.value())].column;
            state.definition.operation = static_cast<PivotOperation>(state.operation.value());
            state.definition.visible_only = state.visible.value() != 0;
            state.accepted = true;
            state.window.hide();
        }, &state);
        dialog.end();
        reliefos_fltk::style(&dialog);
        dialog.set_modal();
        dialog.show();
        while (dialog.shown()) Fl::wait();
    }
    Fl_Group::current(previous);
    return accepted;
}

bool select_source(Editor &editor, uint32_t sheet_id, PivotDefinition &definition) {
    uint32_t sources[MaxSheets]{};
    Fl_Menu_Item menu[MaxSheets + 1]{};
    int count = 0, selected = 0;
    for (size_t i = 0; i < editor.book.sheets.size(); ++i) {
        const Sheet &source = editor.book.sheets[i];
        if (!editor.book.valid_pivot_source(sheet_id, source.id)) continue;
        if (source.id == definition.source_sheet) selected = count;
        sources[count] = source.id;
        menu[count++].label(source.name.c_str());
    }
    if (!count) {
        fl_alert("%s", T("No worksheets are available as a pivot source"));
        return false;
    }

    Fl_Group *previous = Fl_Group::current();
    Fl_Group::current(nullptr);
    bool accepted = false;
    {
        Fl_Double_Window dialog(548, 185, T("Pivot source"));
        Fl_Choice sheet(150, 18, 378, 28, T("Source worksheet:"));
        sheet.menu(menu);
        sheet.value(selected);
        Fl_Input range(150, 58, 378, 28, T("Source range:"));
        char first[8], last[8], address[48];
        column_label(definition.source.c1, first, sizeof(first));
        column_label(definition.source.c2, last, sizeof(last));
        std::snprintf(address, sizeof(address), "%s%d:%s%d", first, definition.source.r1 + 1,
            last, definition.source.r2 + 1);
        range.value(address);
        range.maximum_size(31);
        Fl_Box detail(20, 93, 508, 30, T("Include the header row and all rows you want to summarize."));
        detail.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        Fl_Button cancel(290, 140, 104, 29, T("Cancel"));
        Fl_Return_Button next(406, 140, 122, 29, T("Next"));
        struct SourceDialog {
            Fl_Double_Window &window;
            Fl_Choice &sheet;
            Fl_Input &range;
            const uint32_t *sources;
            PivotDefinition &definition;
            bool &accepted;
        } state{dialog, sheet, range, sources, definition, accepted};
        cancel.shortcut(FL_Escape);
        cancel.callback([](Fl_Widget *, void *context) { static_cast<Fl_Window *>(context)->hide(); }, &dialog);
        next.callback([](Fl_Widget *, void *context) {
            auto &value = *static_cast<SourceDialog *>(context);
            Range source;
            if (!parse_cell_range(value.range.value(), source) || source.r1 == source.r2) {
                fl_alert("%s", T(pivot_status_message(PivotStatus::InvalidSource)));
                return;
            }
            value.definition.source_sheet = value.sources[value.sheet.value()];
            value.definition.source = source;
            value.definition.broken = false;
            value.accepted = true;
            value.window.hide();
        }, &state);
        dialog.end();
        reliefos_fltk::style(&dialog);
        dialog.set_modal();
        dialog.show();
        while (dialog.shown()) Fl::wait();
    }
    Fl_Group::current(previous);
    return accepted;
}

}

bool pivot_table_dialog(Editor &editor, uint32_t sheet_id, Range source) {
    editor.error.clear();
    PivotDefinition definition;
    definition.source_sheet = sheet_id;
    definition.source = source;
    if (!configure_fields(editor, definition, false)) return false;
    if (!definition.total_label.set(T("Grand total")) || !definition.blank_label.set(T("(blank)"))) {
        fl_alert("%s", T("Not enough memory"));
        return false;
    }

    char name[128];
    unsigned suffix = 0;
    do { std::snprintf(name, sizeof(name), T("Pivot%u"), ++suffix); }
    while (editor.book.find_sheet(name) && suffix <= MaxSheets);
    return editor.update_pivot(0, static_cast<PivotDefinition &&>(definition), name);
}

bool edit_pivot_dialog(Editor &editor, uint32_t sheet_id) {
    const Sheet *sheet = editor.book.sheet(sheet_id);
    editor.error.clear();
    if (!sheet || !sheet->pivot.source_sheet) {
        fl_alert("%s", T("This worksheet has no pivot summary"));
        return false;
    }
    PivotDefinition definition = sheet->pivot;
    if (!select_source(editor, sheet_id, definition) || !configure_fields(editor, definition, true)) return false;
    return editor.update_pivot(sheet_id, static_cast<PivotDefinition &&>(definition));
}

}
