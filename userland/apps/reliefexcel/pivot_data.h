#ifndef RELIEFEXCEL_PIVOT_DATA_H
#define RELIEFEXCEL_PIVOT_DATA_H
#include "model.h"

namespace rx {

enum class PivotStatus { Ready, InvalidSource, InvalidFields, Empty, TooLarge, NoMemory, Cancelled };

struct PivotField {
    int column = 0;
    Text caption;
};

struct PivotOptions {
    int row_column = 0;
    int column_column = -1; // No horizontal grouping.
    int value_column = 0;
    PivotOperation operation = PivotOperation::Sum;
    const char *total_label = "Grand total";
    const char *blank_label = "(blank)";
    bool visible_only = false, allow_empty = false;
};

const char *pivot_status_message(PivotStatus status);
PivotStatus pivot_fields(Workbook &book, uint32_t sheet, Range source, Array<PivotField> &fields);
PivotStatus build_pivot(Workbook &book, uint32_t sheet, Range source, const PivotOptions &options,
                        Array<Cell> &result, Progress progress = nullptr, void *context = nullptr,
                        size_t replaced_cells = 0);

}
#endif
