#include "../../userland/apps/reliefexcel/chart_data.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

namespace {
void worksheet_series() {
    rx::Workbook book;
    assert(book.init());
    uint32_t sheet = book.active_id;
    auto set = [&](int row, int col, const char *text, bool literal = false) {
        assert(book.set_input(sheet, row, col, text, literal));
    };
    set(0, 0, "月份");
    set(0, 1, "收入");
    set(0, 2, "净值");
    set(1, 0, "一月");
    set(2, 0, "二月");
    set(3, 0, "三月");
    set(1, 1, "100");
    set(1, 2, "=B2*2");
    set(2, 1, "-14");
    set(2, 2, "=1/0");
    set(3, 1, "12", true);
    const rx::Range range{0, 0, 3, 2};

    const rx::ChartOptions defaults = rx::chart_defaults(book, sheet, range);
    assert(defaults.headings && defaults.labels);
    const uint64_t revision = book.revision;
    rx::ChartData data;
    assert(rx::chart_data(book, sheet, range, defaults, data) == rx::ChartStatus::Ready);
    assert(book.revision == revision);
    assert(data.series.size() == 2 && data.series[0] == "收入" && data.series[1] == "净值");
    assert(data.categories.size() == 3 && data.categories[1] == "二月");
    assert(data.point(0, 1).present && data.point(0, 1).value == 200);
    assert(data.point(1, 0).present && data.point(1, 0).value == -14);
    assert(!data.point(1, 1).present && !data.point(2, 0).present && !data.point(2, 1).present);
    assert(data.low == -14 && data.high == 200);

    assert(rx::chart_data(book, sheet, range, {false, false}, data) == rx::ChartStatus::Ready);
    assert(data.series.size() == 3 && data.series[0] == "A" && data.categories[0] == "1");
    assert(!data.point(0, 0).present && data.point(1, 1).value == 100);
}

void selection_boundaries() {
    rx::Workbook book;
    assert(book.init());
    uint32_t sheet = book.active_id;
    rx::ChartData data;
    assert(rx::chart_data(book, sheet, {0, 0, 0, 0}, {}, data) == rx::ChartStatus::NoNumbers);
    assert(rx::chart_data(book, sheet, {0, 0, 0, 0}, {true, false}, data) == rx::ChartStatus::Empty);
    assert(rx::chart_data(book, sheet, {0, 0, 0, 0}, {false, true}, data) == rx::ChartStatus::Empty);
    assert(rx::chart_data(book, sheet, {-1, 0, 0, 0}, {}, data) == rx::ChartStatus::Empty);
    assert(rx::chart_data(book, sheet + 100, {}, {}, data) == rx::ChartStatus::Empty);
    assert(rx::chart_data(book, sheet, {0, 0, 120, 2}, {}, data) == rx::ChartStatus::SelectionTooLarge);
    assert(rx::chart_data(book, sheet, {0, 0, 3, 12}, {}, data) == rx::ChartStatus::SelectionTooLarge);
    assert(book.set_input(sheet, 0, 0, "0"));
    assert(rx::chart_data(book, sheet, {0, 0, 119, 11}, {}, data) == rx::ChartStatus::Ready);
    assert(data.point(0, 0).present && data.point(0, 0).value == 0 && data.low == 0 && data.high == 1);
    assert(!data.point(119, 11).present);

    double hi = std::numeric_limits<double>::max();
    double lo = std::numeric_limits<double>::denorm_min();
    assert(rx::chart_fraction(0, -hi, hi) == 0.5);
    assert(rx::chart_fraction(-hi, -hi, hi) == 0.0 && rx::chart_fraction(hi, -hi, hi) == 1.0);
    assert(rx::chart_fraction(lo, 0, lo) == 1.0);
    assert(std::isfinite(rx::chart_fraction(0, 0, 0)));
}
}

int main() {
    worksheet_series();
    selection_boundaries();
    puts("ok - ReliefExcel chart headings, numeric formulas, missing values, ranges and scaling");
}
