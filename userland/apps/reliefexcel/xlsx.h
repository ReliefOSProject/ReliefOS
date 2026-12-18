#ifndef RELIEFEXCEL_XLSX_H
#define RELIEFEXCEL_XLSX_H

#include "model.h"
#include "../shared/ooxml_package.h"

namespace rx {

bool decode_xlsx(const reliefos::ooxml::Package &package, Workbook &output, Text &error);
bool encode_xlsx(const Workbook &book, reliefos::ooxml::Package &package, Text &error);

}

#endif
