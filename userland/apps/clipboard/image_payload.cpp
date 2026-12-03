#include "image_payload.h"
#include <limits.h>
#include <png.h>

namespace clip {
namespace {
void write16(unsigned char *p, unsigned value)
{
    p[0] = static_cast<unsigned char>(value);
    p[1] = static_cast<unsigned char>(value >> 8);
}

void write32(unsigned char *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = static_cast<unsigned char>(value >> (8 * i));
}
}

bool image_payload(const unsigned char *rgb, unsigned width, unsigned height, Entry &out)
{
    if (!rgb || !width || !height || width > INT_MAX / 3 ||
        height > SIZE_MAX / 3 / width) return false;

    Entry entry;
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = width;
    png.height = height;
    png.format = PNG_FORMAT_RGB;
    png_alloc_size_t count = 0;
    Array<unsigned char> encoded;
    if (png_image_write_to_memory(&png, nullptr, &count, 0, rgb, 0, nullptr)) {
        if (count > MaxEntryBytes) count = MaxEntryBytes;
        if (encoded.resize(size_t(count)) &&
            png_image_write_to_memory(&png, encoded.data(), &count, 0, rgb, 0, nullptr) &&
            count <= MaxEntryBytes &&
            !entry.add("image/png", "image/png", encoded.data(), size_t(count))) {
            png_image_free(&png);
            return false;
        }
    }
    png_image_free(&png);
    encoded.reset();

    const size_t stride = (size_t(width) * 3 + 3) & ~size_t(3);
    const size_t available = MaxEntryBytes - entry.size();
    if (available >= 54 && height <= (available - 54) / stride) {
        const size_t size = 54 + stride * height;
        Array<unsigned char> bmp;
        if (!bmp.resize(size)) return false;
        memset(bmp.data(), 0, size);
        bmp[0] = 'B'; bmp[1] = 'M';
        write32(bmp.data() + 2, uint32_t(size));
        write32(bmp.data() + 10, 54);
        write32(bmp.data() + 14, 40);
        write32(bmp.data() + 18, width);
        write32(bmp.data() + 22, height);
        write16(bmp.data() + 26, 1);
        write16(bmp.data() + 28, 24);
        write32(bmp.data() + 34, uint32_t(stride * height));
        for (unsigned y = 0; y < height; ++y) {
            unsigned char *row = bmp.data() + 54 + size_t(height - 1 - y) * stride;
            const unsigned char *source = rgb + size_t(y) * width * 3;
            for (unsigned x = 0; x < width; ++x) {
                row[x * 3] = source[x * 3 + 2];
                row[x * 3 + 1] = source[x * 3 + 1];
                row[x * 3 + 2] = source[x * 3];
            }
        }
        if (!entry.add("image/bmp", "image/bmp", bmp.data(), size)) return false;
    }
    if (entry.formats.empty()) return false;
    out = static_cast<Entry &&>(entry);
    return true;
}
}
