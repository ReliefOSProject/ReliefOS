#include "image_owner.h"
#include "image_payload.h"
#include <FL/Fl.H>

namespace clip {
ImageOwner::~ImageOwner()
{
    if (!initialized_) return;
    Fl::remove_timeout(tick, this);
    Fl::remove_fd(selection_.fd());
}

void ImageOwner::tick(void *context)
{
    auto *self = static_cast<ImageOwner *>(context);
    self->selection_.pump();
    Fl::repeat_timeout(.1, tick, context);
}

bool ImageOwner::copy(const unsigned char *rgb, unsigned width, unsigned height)
{
    Entry image;
    if (!image_payload(rgb, width, height, image)) return false;
    if (!initialized_) {
        if (!selection_.open()) return false;
        initialized_ = true;
        Fl::add_fd(selection_.fd(), [](int, void *p) { static_cast<ImageOwner *>(p)->selection_.pump(); }, this);
        Fl::add_timeout(.1, tick, this);
    }
    return selection_.publish(image);
}
}
