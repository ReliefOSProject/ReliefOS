#ifndef RELIEFEXCEL_CHART_DATA_H
#define RELIEFEXCEL_CHART_DATA_H

#include "model.h"

namespace rx {
struct ChartOptions {
    bool headings = false, labels = false;
};
struct ChartPoint {
    double value = 0;
    bool present = false;
};
struct ChartData {
    Array<Text> categories, series;
    Array<ChartPoint> points;
    double low = 0, high = 0;
    const ChartPoint &point(size_t row, size_t column) const {
        return points[row * series.size() + column];
    }
};

enum class ChartStatus { Ready, Empty, SelectionTooLarge, NoNumbers, OutOfMemory };

ChartOptions chart_defaults(Workbook &book, uint32_t sheet, Range selection);
ChartStatus chart_data(Workbook &book, uint32_t sheet, Range selection, ChartOptions options,
                       ChartData &output);
double chart_fraction(double value, double low, double high);
}

#endif
