#include "pivot_data.h"
#include "formula.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace rx {
namespace {

size_t first_cell_on_row(const Sheet &sheet, int row) {
    const Cell *begin = sheet.cells.data();
    return sheet.cells.empty() ? 0 : static_cast<size_t>(std::lower_bound(begin, begin + sheet.cells.size(), row,
        [](const Cell &cell, int first) { return cell.row < first; }) - begin);
}

bool blank(const Value &value) {
    return value.kind == ValueKind::Empty || (value.kind == ValueKind::Text && value.text.empty());
}

unsigned char fold_ascii(unsigned char byte) {
    return byte >= 'A' && byte <= 'Z' ? static_cast<unsigned char>(byte + 'a' - 'A') : byte;
}

int compare_groups(const Value &left, const Value &right) {
    if (left.kind != right.kind) return left.kind < right.kind ? -1 : 1;
    if (left.kind == ValueKind::Number || left.kind == ValueKind::Boolean)
        return left.number < right.number ? -1 : (left.number > right.number ? 1 : 0);
    const auto *a = reinterpret_cast<const unsigned char *>(left.text.c_str());
    const auto *b = reinterpret_cast<const unsigned char *>(right.text.c_str());
    for (; *a && *b; ++a, ++b) {
        int difference = int(fold_ascii(*a)) - int(fold_ascii(*b));
        if (difference) return difference;
    }
    return int(*a) - int(*b);
}

struct GroupLabel {
    Value value;
    NumberFormat format = NumberFormat::General;
};

GroupLabel group_label(Workbook &book, uint32_t sheet, int row, int column) {
    if (column < 0) return {};
    Value value = evaluate(book, sheet, row, column);
    if (blank(value)) return {};
    const Cell *cell = book.get(sheet, row, column);
    const NumberFormat format = cell ? cell->style.format : NumberFormat::General;
    const bool calendar = format == NumberFormat::Date || format == NumberFormat::Time;
    return {static_cast<Value &&>(value), calendar ? format : NumberFormat::General};
}

struct Record {
    GroupLabel row, column;
    int source_row = 0, column_index = 0;
    double number = 0;
    bool numeric = false, nonempty = false;
};

struct Aggregate {
    long double sum = 0;
    double minimum = 0, maximum = 0;
    size_t numbers = 0, entries = 0;

    void add(const Record &record) {
        if (record.nonempty) ++entries;
        if (!record.numeric) return;
        if (!numbers || record.number < minimum) minimum = record.number;
        if (!numbers || record.number > maximum) maximum = record.number;
        ++numbers;
        sum += record.number;
    }
};

struct PivotOutput {
    Array<Cell> cells;
    size_t limit;
    PivotStatus status = PivotStatus::Ready;

    bool append(int row, int column, const char *input, bool literal, bool heading,
                NumberFormat format = NumberFormat::General) {
        if (cells.size() == limit) { status = PivotStatus::TooLarge; return false; }
        Cell cell;
        cell.row = row;
        cell.col = column;
        cell.literal = literal;
        cell.style.format = format;
        if (heading) {
            cell.style.bold = 1;
            cell.style.background = 0xe4edf6;
        }
        if (!cell.input.set(input) || !cells.push(static_cast<Cell &&>(cell))) {
            status = PivotStatus::NoMemory;
            return false;
        }
        return true;
    }

    bool label(int row, int column, const GroupLabel &group, const char *blank_label, bool heading) {
        const Value &value = group.value;
        if (value.kind == ValueKind::Empty) return append(row, column, blank_label, true, heading);
        if (value.kind == ValueKind::Number) return number(row, column, value.number, heading, group.format);
        return append(row, column, value.text.c_str(), value.kind != ValueKind::Boolean, heading);
    }

    bool number(int row, int column, long double value, bool heading,
                NumberFormat format = NumberFormat::General) {
        if (!std::isfinite(value) || std::fabs(value) > DBL_MAX)
            return append(row, column, "=#NUM!", false, heading);
        const double stored = static_cast<double>(value);
        char buffer[64];
        // The cell parser rejects subnormal decimal literals. A product of two
        // normal literals preserves the calculated numeric value on reopen.
        if (std::fpclassify(stored) == FP_SUBNORMAL)
            std::snprintf(buffer, sizeof(buffer), "=%.17g*%.17g", DBL_MIN, stored / DBL_MIN);
        else
            std::snprintf(buffer, sizeof(buffer), "%.17g", stored);
        return append(row, column, buffer, false, heading, format);
    }

    bool aggregate(int row, int column, const Aggregate &value, PivotOperation operation, bool heading = false) {
        switch (operation) {
        case PivotOperation::Sum: return number(row, column, value.sum, heading);
        case PivotOperation::Count: return number(row, column, value.entries, heading);
        case PivotOperation::Average:
            if (value.numbers) return number(row, column, value.sum / value.numbers, heading);
            break;
        case PivotOperation::Minimum:
            if (value.numbers) return number(row, column, value.minimum, heading);
            break;
        case PivotOperation::Maximum:
            if (value.numbers) return number(row, column, value.maximum, heading);
            break;
        }
        return !heading || append(row, column, "", false, true);
    }
};

const PivotField *find_field(const Array<PivotField> &fields, int column) {
    for (size_t i = 0; i < fields.size(); ++i)
        if (fields[i].column == column) return &fields[i];
    return nullptr;
}

}

const char *pivot_status_message(PivotStatus status) {
    switch (status) {
    case PivotStatus::InvalidSource: return "Select a range with column headings and at least one data row.";
    case PivotStatus::InvalidFields: return "Select valid, distinct fields for the pivot groups.";
    case PivotStatus::Empty: return "The selection contains no records to summarize.";
    case PivotStatus::TooLarge: return "The pivot summary exceeds worksheet or workbook limits.";
    case PivotStatus::NoMemory: return "Not enough memory";
    case PivotStatus::Cancelled: return "Operation cancelled";
    case PivotStatus::Ready: return "";
    }
    return "";
}

PivotStatus pivot_fields(Workbook &book, uint32_t sheet_id, Range source, Array<PivotField> &fields) {
    const Sheet *sheet = book.sheet(sheet_id);
    if (!sheet || !source.valid() || source.r1 == source.r2) return PivotStatus::InvalidSource;
    Array<PivotField> next;
    for (size_t i = first_cell_on_row(*sheet, source.r1); i < sheet->cells.size(); ++i) {
        const Cell &cell = sheet->cells[i];
        if (cell.row != source.r1 || cell.col > source.c2) break;
        if (cell.col < source.c1 || cell.input.empty()) continue;
        Value value = evaluate(book, sheet_id, source.r1, cell.col);
        if (blank(value) || value.kind == ValueKind::Error) continue;
        PivotField field{cell.col, format_value(value)};
        if (field.caption.empty() || !next.push(static_cast<PivotField &&>(field))) return PivotStatus::NoMemory;
    }
    if (next.empty()) return PivotStatus::InvalidSource;
    fields.swap(next);
    return PivotStatus::Ready;
}

PivotStatus build_pivot(Workbook &book, uint32_t sheet_id, Range source, const PivotOptions &options,
                        Array<Cell> &result, Progress progress, void *context, size_t replaced_cells) {
    Array<PivotField> fields;
    PivotStatus status = pivot_fields(book, sheet_id, source, fields);
    if (status != PivotStatus::Ready) return status;
    const PivotField *row_field = find_field(fields, options.row_column);
    const PivotField *value_field = find_field(fields, options.value_column);
    const bool columns = options.column_column >= 0;
    if (!row_field || !value_field || options.column_column < -1 ||
        (columns && (options.column_column == options.row_column || !find_field(fields, options.column_column))) ||
        options.operation < PivotOperation::Sum || options.operation > PivotOperation::Maximum ||
        !options.blank_label || !options.total_label) return PivotStatus::InvalidFields;

    const Sheet &sheet = *book.sheet(sheet_id);
    const unsigned rows = static_cast<unsigned>(source.r2 - source.r1);
    if (progress && !progress(context, 0, rows + 1)) return PivotStatus::Cancelled;
    Array<Record> records;
    unsigned scanned = 0;
    for (size_t start = first_cell_on_row(sheet, source.r1 + 1); start < sheet.cells.size();) {
        const int row = sheet.cells[start].row;
        if (row > source.r2) break;
        bool has_data = false;
        do {
            const Cell &cell = sheet.cells[start++];
            if (source.contains(row, cell.col) && !cell.input.empty()) has_data = true;
        } while (start < sheet.cells.size() && sheet.cells[start].row == row);
        if (progress && (++scanned & 255u) == 0 &&
            !progress(context, static_cast<unsigned>(row - source.r1), rows + 1)) return PivotStatus::Cancelled;
        if (!has_data) continue;
        if (options.visible_only && sheet.filter_enabled && row >= sheet.filter_range.r1 &&
            row <= sheet.filter_range.r2) {
            for (size_t i = 0; i < sheet.filters.size(); ++i)
                evaluate(book, sheet_id, row, sheet.filters[i].column);
            if (!sheet.row_visible(row)) continue;
        }
        Record record;
        record.source_row = row;
        record.row = group_label(book, sheet_id, row, options.row_column);
        record.column = group_label(book, sheet_id, row, options.column_column);
        Value value = evaluate(book, sheet_id, row, options.value_column);
        record.numeric = value.kind == ValueKind::Number;
        record.nonempty = !blank(value);
        record.number = value.number;
        if (!records.push(static_cast<Record &&>(record))) return PivotStatus::NoMemory;
    }
    if (records.empty() && !options.allow_empty) return PivotStatus::Empty;

    Array<GroupLabel> column_groups;
    if (columns && !records.empty()) {
        std::sort(records.data(), records.data() + records.size(), [](const Record &left, const Record &right) {
            int order = compare_groups(left.column.value, right.column.value);
            return order ? order < 0 : left.source_row < right.source_row;
        });
        for (size_t i = 0; i < records.size(); ++i) {
            Record &record = records[i];
            if (column_groups.empty() || compare_groups(column_groups[column_groups.size() - 1].value, record.column.value)) {
                if (column_groups.size() == size_t(MaxCols - 2)) return PivotStatus::TooLarge;
                if (!column_groups.push(record.column)) return PivotStatus::NoMemory;
            }
            record.column_index = static_cast<int>(column_groups.size() - 1);
        }
    }
    if (!records.empty())
        std::sort(records.data(), records.data() + records.size(), [](const Record &left, const Record &right) {
            int order = compare_groups(left.row.value, right.row.value);
            if (order) return order < 0;
            if (left.column_index != right.column_index) return left.column_index < right.column_index;
            return left.source_row < right.source_row;
        });

    const size_t used = book.cell_count();
    if (used < replaced_cells || used - replaced_cells >= MaxCells) return PivotStatus::TooLarge;
    PivotOutput output{{}, MaxCells - (used - replaced_cells)};
    Array<Aggregate> totals;
    if (!totals.resize(columns ? column_groups.size() : 1)) return PivotStatus::NoMemory;
    const int total_column = columns ? static_cast<int>(column_groups.size()) + 1 : 1;
    if (!output.append(0, 0, row_field->caption.c_str(), true, true)) return output.status;
    for (size_t i = 0; i < column_groups.size(); ++i) {
        if (!output.label(0, static_cast<int>(i) + 1, column_groups[i], options.blank_label, true))
            return output.status;
    }
    if (!output.append(0, total_column, columns ? options.total_label : value_field->caption.c_str(), true, true))
        return output.status;

    Aggregate grand_total;
    int row = 1;
    for (size_t position = 0; position < records.size(); ++row) {
        if (row >= MaxRows - 1) return PivotStatus::TooLarge;
        const Record &first = records[position];
        if (!output.label(row, 0, first.row, options.blank_label, false)) return output.status;
        Aggregate row_total;
        do {
            int column = records[position].column_index;
            Aggregate subtotal;
            do {
                const Record &record = records[position++];
                subtotal.add(record);
                row_total.add(record);
                totals[column].add(record);
                grand_total.add(record);
            } while (position < records.size() && records[position].column_index == column &&
                     !compare_groups(first.row.value, records[position].row.value));
            if (!output.aggregate(row, column + 1, subtotal, options.operation)) return output.status;
        } while (position < records.size() && !compare_groups(first.row.value, records[position].row.value));
        if (columns && !output.aggregate(row, total_column, row_total, options.operation)) return output.status;
    }
    if (!output.append(row, 0, options.total_label, true, true)) return output.status;
    if (columns) {
        for (size_t i = 0; i < totals.size(); ++i)
            if (!output.aggregate(row, static_cast<int>(i) + 1, totals[i], options.operation, true)) return output.status;
    }
    if (!output.aggregate(row, total_column, grand_total, options.operation, true)) return output.status;
    if (progress && !progress(context, rows + 1, rows + 1)) return PivotStatus::Cancelled;
    result.swap(output.cells);
    return PivotStatus::Ready;
}

}
