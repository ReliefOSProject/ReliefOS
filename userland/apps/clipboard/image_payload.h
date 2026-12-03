#ifndef RELIEFOS_CLIPBOARD_IMAGE_PAYLOAD_H
#define RELIEFOS_CLIPBOARD_IMAGE_PAYLOAD_H

#include "data.h"

namespace clip {
// Encode tightly packed RGB pixels for X11 image selection targets.
bool image_payload(const unsigned char *rgb, unsigned width, unsigned height, Entry &out);
}

#endif
