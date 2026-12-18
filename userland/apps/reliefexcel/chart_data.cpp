#include "chart_data.h"
#include "formula.h"

#include <cmath>
#include <cstdio>

namespace rx {
namespace {
constexpr int MaxChartCategories = 120;
constexpr int MaxChartSeries = 12;

bool text_label(Workbook &book, uint32_t id, int row, int column) {
    Value value = evaluate(book, id, row, column);
    return value.kind == ValueKind::Text && !value.text.empty();
}

bool label(Workbook &book, uint32_t id, int row, int col, bool sheet_label,
           bool column_fallback, Text &out) {
    if (sheet_label) {
        const Cell *cell = book.get(id, row, col);
        Value value = evaluate(book, id, row, col);
        if (cell && value.kind != ValueKind::Empty && value.kind != ValueKind::Error) {
            out = format_value(value, cell->style);
            if (!out.empty()) return true;
        }
    }
    char name[20];
    if (column_fallback) return column_label(col, name, sizeof(name)) && out.set(name);
    int count = snprintf(name, sizeof(name), "%d", row + 1);
    return count > 0 && size_t(count) < sizeof(name) && out.set(name, size_t(count));
}
}

ChartOptions chart_defaults(Workbook &book, uint32_t id, Range selection) {
    if (!selection.valid() || !book.sheet(id)) return {};
    // Sample only a bounded region, even when the worksheet selection is large.
    int sample_rows = selection.r2 - selection.r1;
    int sample_cols = selection.c2 - selection.c1;
    if (sample_rows > 16) sample_rows = 16;
    if (sample_cols > MaxChartSeries) sample_cols = MaxChartSeries;
    ChartOptions options;
    if (sample_cols && sample_rows) {
        int labels = 0;
        for (int row = 1; row <= sample_rows; ++row)
            labels += text_label(book, id, selection.r1 + row, selection.c1);
        options.labels = labels > sample_rows / 2;
    }
    if (sample_rows) {
        int text_count = 0, value_columns = 0;
        for (int offset = options.labels ? 1 : 0; offset <= sample_cols; ++offset) {
            ++value_columns;
            text_count += text_label(book, id, selection.r1, selection.c1 + offset);
        }
        options.headings = text_count && text_count == value_columns;
    }
    return options;
}

ChartStatus chart_data(Workbook &book, uint32_t id, Range selection, ChartOptions options,
                       ChartData &output) {
    output = {};
    if (!selection.valid() || !book.sheet(id)) return ChartStatus::Empty;
    int first_row = selection.r1 + options.headings;
    int first_col = selection.c1 + options.labels;
    int rows = selection.r2 - first_row + 1;
    int cols = selection.c2 - first_col + 1;
    if (rows <= 0 || cols <= 0) return ChartStatus::Empty;
    if (rows > MaxChartCategories || cols > MaxChartSeries) return ChartStatus::SelectionTooLarge;

    ChartData next;
    if (!next.categories.resize(size_t(rows)) || !next.series.resize(size_t(cols)) ||
        !next.points.resize(size_t(rows) * size_t(cols))) return ChartStatus::OutOfMemory;
    for (int col = first_col; col <= selection.c2; ++col)
        if (!label(book, id, selection.r1, col, options.headings, true, next.series[size_t(col - first_col)]))
            return ChartStatus::OutOfMemory;

    bool has_number = false;
    for (int row = first_row; row <= selection.r2; ++row) {
        if (!label(book, id, row, selection.c1, options.labels, false, next.categories[size_t(row - first_row)]))
            return ChartStatus::OutOfMemory;
        for (int col = first_col; col <= selection.c2; ++col) {
            Value value = evaluate(book, id, row, col);
            if (value.kind != ValueKind::Number || !std::isfinite(value.number)) continue;
            next.points[size_t(row - first_row) * size_t(cols) + size_t(col - first_col)] = {value.number, true};
            if (value.number < next.low) next.low = value.number;
            if (value.number > next.high) next.high = value.number;
            has_number = true;
        }
    }
    if (!has_number) return ChartStatus::NoNumbers;
    if (next.low == next.high) next.high = 1;
    output = static_cast<ChartData &&>(next);
    return ChartStatus::Ready;
}

double chart_fraction(double value, double low, double high) {
    // Scale first so crossing zero with two very large magnitudes remains finite.
    double scale = std::fmax(std::fabs(low), std::fabs(high));
    if (scale == 0 || low == high) return 0;
    return (value / scale - low / scale) / (high / scale - low / scale);
}
}
