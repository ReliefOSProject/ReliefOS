#ifndef RELIEFWORD_EMBEDDED_H
#define RELIEFWORD_EMBEDDED_H
#include "model.h"
#include <cairo.h>
namespace rw {
cairo_surface_t *read_embedded_png(const Text &bytes);
}
#endif
