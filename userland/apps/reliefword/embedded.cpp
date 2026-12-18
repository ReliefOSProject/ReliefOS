#include "embedded.h"
namespace rw {
namespace {
struct PngReader { const Text &bytes; size_t at=0; };
cairo_status_t read_png(void *data,unsigned char *output,unsigned length) {
    auto &r=*static_cast<PngReader *>(data);
    if (length>r.bytes.size()-r.at) return CAIRO_STATUS_READ_ERROR;
    memcpy(output,r.bytes.c_str()+r.at,length);
    r.at+=length;
    return CAIRO_STATUS_SUCCESS;
}
}
cairo_surface_t *read_embedded_png(const Text &bytes) {
    unsigned width,height;
    if (!png_dimensions(bytes,width,height)) return nullptr;
    PngReader reader{bytes};
    cairo_surface_t *surface=cairo_image_surface_create_from_png_stream(read_png,&reader);
    if (cairo_surface_status(surface)==CAIRO_STATUS_SUCCESS) return surface;
    cairo_surface_destroy(surface);
    return nullptr;
}
}
