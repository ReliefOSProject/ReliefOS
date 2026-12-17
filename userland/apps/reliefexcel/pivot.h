#ifndef RELIEFEXCEL_PIVOT_H
#define RELIEFEXCEL_PIVOT_H
#include "model.h"

namespace rx {
bool pivot_table_dialog(Editor &editor, uint32_t sheet_id, Range source);
bool edit_pivot_dialog(Editor &editor, uint32_t sheet_id);
}
#endif
