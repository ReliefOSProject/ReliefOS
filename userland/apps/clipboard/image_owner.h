#ifndef RELIEFOS_CLIPBOARD_IMAGE_OWNER_H
#define RELIEFOS_CLIPBOARD_IMAGE_OWNER_H

#include "selection.h"

namespace clip {
class ImageOwner {
    Selection selection_;
    bool initialized_ = false;
    static void tick(void *);
public:
    ~ImageOwner();
    bool copy(const unsigned char *rgb, unsigned width, unsigned height);
};
}

#endif
