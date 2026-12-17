#ifndef RELIEFWORD_DOCX_H
#define RELIEFWORD_DOCX_H

#include "model.h"
#include "../shared/ooxml_package.h"

namespace rw {

bool decode_docx(const reliefos::ooxml::Package &package, Document &output,
                 Text &error, Text *warning = nullptr);
bool encode_docx(const Document &document, reliefos::ooxml::Package &package,
                 Text &error);

}

#endif
