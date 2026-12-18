#ifndef RELIEFPPT_PPTX_H
#define RELIEFPPT_PPTX_H

#include "model.h"
#include "../shared/ooxml_package.h"

namespace rp {

bool decode_pptx(const reliefos::ooxml::Package &package, Deck &output, Text &error);
bool encode_pptx(const Deck &deck, reliefos::ooxml::Package &package, Text &error);

}

#endif
