/* fbdev helpers; independent of window systems. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <reliefos/device_abi.h>
#include <reliefos/fb.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

struct fb_layout {
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
};

static int read_layout(int fd, struct fb_layout *layout)
{
    memset(layout, 0, sizeof(*layout));
    if (ioctl(fd, FBIOGET_VSCREENINFO, &layout->var) < 0)
        return -1;
    return ioctl(fd, FBIOGET_FSCREENINFO, &layout->fix);
}

static int close_result(int fd, int result)
{
    int error = errno;
    close(fd);
    errno = error;
    return result;
}

int reliefos_fb_info(struct reliefos_fb_info *info)
{
    if (!info) { errno = EINVAL; return -1; }
    int fd = open(RELIEFOS_DEV_FB0, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    struct fb_layout layout;
    int result = read_layout(fd, &layout);
    if (!result)
        *info = (struct reliefos_fb_info){layout.var.xres, layout.var.yres,
                                        layout.fix.line_length, layout.var.bits_per_pixel};
    return close_result(fd, result);
}

int reliefos_fb_capabilities(struct reliefos_fb_capabilities *caps)
{
    if (!caps) { errno = EINVAL; return -1; }
    int fd = open(RELIEFOS_DEV_FB0, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct fb_layout layout;
    if (read_layout(fd, &layout) < 0) return close_result(fd, -1);
    *caps = (struct reliefos_fb_capabilities){
        .bytes_per_pixel = (layout.var.bits_per_pixel + 7u) / 8u,
        .max_width = layout.var.xres,
        .max_height = layout.var.yres,
        .max_bytes = layout.fix.smem_len,
    };
    struct fb_var_screeninfo test = layout.var;
    if (test.xres > 1) {
        test.xres_virtual = --test.xres;
        test.xoffset = 0;
        test.activate = FB_ACTIVATE_TEST;
        if (!ioctl(fd, FBIOPUT_VSCREENINFO, &test) && test.xres < layout.var.xres)
            caps->capabilities |= RELIEFOS_FB_CAP_MODE_SET;
    }
    return close_result(fd, 0);
}

int reliefos_fb_set_mode(uint32_t width, uint32_t height)
{
    if (!width || !height) { errno = EINVAL; return -1; }
    int fd = open(RELIEFOS_DEV_FB0, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct fb_var_screeninfo var = {0};
    int result = ioctl(fd, FBIOGET_VSCREENINFO, &var);
    if (!result) {
        var.xres = var.xres_virtual = width;
        var.yres = var.yres_virtual = height;
        var.xoffset = var.yoffset = 0;
        var.activate = FB_ACTIVATE_NOW;
        result = ioctl(fd, FBIOPUT_VSCREENINFO, &var);
    }
    return close_result(fd, result);
}

static uint32_t channel_max(struct fb_bitfield field)
{
    return (1u << field.length) - 1u;
}

static int valid_channel(struct fb_bitfield field, uint32_t bpp)
{
    return field.length && field.length <= 16u && field.offset < bpp &&
           field.length <= bpp - field.offset && !field.msb_right;
}

static void *map_pixels(int fd, struct fb_layout *layout, int prot, size_t *length)
{
    if (read_layout(fd, layout) < 0) return MAP_FAILED;
    const struct fb_var_screeninfo *var = &layout->var;
    const struct fb_fix_screeninfo *fix = &layout->fix;
    if (fix->type != FB_TYPE_PACKED_PIXELS || fix->visual != FB_VISUAL_TRUECOLOR ||
        (var->bits_per_pixel != 24 && var->bits_per_pixel != 32) ||
        !valid_channel(var->red, var->bits_per_pixel) ||
        !valid_channel(var->green, var->bits_per_pixel) ||
        !valid_channel(var->blue, var->bits_per_pixel)) {
        errno = EOPNOTSUPP;
        return MAP_FAILED;
    }
    uint64_t end_row = (uint64_t)var->yoffset + var->yres;
    uint64_t end_pixel = (uint64_t)var->xoffset + var->xres;
    if (!var->xres || !var->yres ||
        end_pixel * (var->bits_per_pixel / 8u) > fix->line_length ||
        end_row > fix->smem_len / fix->line_length) {
        errno = EIO;
        return MAP_FAILED;
    }
    *length = end_row * fix->line_length;
    return mmap(NULL, *length, prot, MAP_SHARED, fd, 0);
}

static uint32_t pack_channel(unsigned value, struct fb_bitfield field)
{
    return ((value * channel_max(field) + 127u) / 255u) << field.offset;
}

static uint32_t unpack_channel(uint32_t pixel, struct fb_bitfield field)
{
    uint32_t mask = channel_max(field);
    return (((pixel >> field.offset) & mask) * 255u + mask / 2u) / mask;
}

static int fb_draw(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                   uint32_t color, uint32_t stride, const uint32_t *pixels)
{
    int fd = open(RELIEFOS_DEV_FB0, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct fb_layout layout;
    size_t length;
    unsigned char *mapping = map_pixels(fd, &layout, PROT_READ | PROT_WRITE, &length);
    if (mapping == MAP_FAILED) return close_result(fd, -1);
    const struct fb_var_screeninfo *var = &layout.var;
    int result = 0;
    if (!width || !height || x >= var->xres || y >= var->yres) goto out;
    if (width > var->xres - x) width = var->xres - x;
    if (height > var->yres - y) height = var->yres - y;
    if (pixels && ((uint64_t)(height - 1u) * stride + width > SIZE_MAX / sizeof(*pixels))) {
        errno = EOVERFLOW;
        result = -1;
        goto out;
    }
    unsigned bytes = var->bits_per_pixel / 8u;
    for (uint32_t row = 0; row < height; ++row) {
        size_t offset = ((size_t)y + var->yoffset + row) * layout.fix.line_length +
                        ((size_t)x + var->xoffset) * bytes;
        for (uint32_t col = 0; col < width; ++col) {
            uint32_t rgb = pixels ? pixels[(size_t)row * stride + col] : color;
            uint32_t packed = pack_channel((rgb >> 16) & 255u, var->red) |
                              pack_channel((rgb >> 8) & 255u, var->green) |
                              pack_channel(rgb & 255u, var->blue);
            memcpy(mapping + offset + (size_t)col * bytes, &packed, bytes);
        }
    }
    result = ioctl(fd, FBIOPAN_DISPLAY, var);
    /* Fixed framebuffers can expose a direct mapping without a pan callback. */
    if (result < 0 && (errno == EINVAL || errno == ENOTTY)) result = 0;
out:
    {
        int error = errno;
        munmap(mapping, length);
        errno = error;
    }
    return close_result(fd, result);
}

int reliefos_fb_fill(uint32_t color)
{
    struct reliefos_fb_info info;
    if (reliefos_fb_info(&info) < 0) return -1;
    return reliefos_fb_rect(0, 0, info.width, info.height, color);
}

int reliefos_fb_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                   uint32_t color)
{
    return fb_draw(x, y, width, height, color, 0, NULL);
}

int reliefos_fb_text(uint32_t x, uint32_t y, const char *text, uint32_t fg, uint32_t bg)
{
    static const uint8_t glyph[][7] = {
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
        {0x00,0x00,0x5f,0x00,0x00,0x00,0x00},
        {0x00,0x07,0x00,0x07,0x00,0x00,0x00},
        {0x14,0x7f,0x14,0x7f,0x14,0x00,0x00},
        {0x24,0x2a,0x7f,0x2a,0x12,0x00,0x00},
        {0x23,0x13,0x08,0x64,0x62,0x00,0x00},
        {0x36,0x49,0x55,0x22,0x50,0x00,0x00},
        {0x00,0x05,0x03,0x00,0x00,0x00,0x00},
    };
    if (!text) return -1;
    for (uint32_t i = 0; text[i]; ++i) {
        uint8_t ch = (uint8_t)text[i];
        const uint8_t *rows = ch < sizeof(glyph) / sizeof(glyph[0]) ? glyph[ch] : glyph[0];
        for (uint32_t row = 0; row < 7u; ++row) {
            for (uint32_t bit = 0; bit < 5u; ++bit) {
                uint32_t color = (rows[row] & (1u << bit)) ? fg : bg;
                (void)reliefos_fb_rect(x + i * 6u + bit, y + row, 1, 1, color);
            }
        }
    }
    return 0;
}

uint32_t reliefos_fb_pixel(uint32_t x, uint32_t y)
{
    int fd = open(RELIEFOS_DEV_FB0, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    struct fb_layout layout;
    size_t length;
    unsigned char *mapping = map_pixels(fd, &layout, PROT_READ, &length);
    uint32_t rgb = 0;
    if (mapping != MAP_FAILED) {
        const struct fb_var_screeninfo *var = &layout.var;
        if (x < var->xres && y < var->yres) {
            unsigned bytes = var->bits_per_pixel / 8u;
            uint32_t pixel = 0;
            memcpy(&pixel, mapping + ((size_t)y + var->yoffset) * layout.fix.line_length +
                          ((size_t)x + var->xoffset) * bytes, bytes);
            rgb = (unpack_channel(pixel, var->red) << 16) |
                  (unpack_channel(pixel, var->green) << 8) | unpack_channel(pixel, var->blue);
        }
        munmap(mapping, length);
    }
    close(fd);
    return rgb;
}

int reliefos_fb_blit(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                   uint32_t stride, const uint32_t *pixels)
{
    if (!pixels || stride < width) { errno = EINVAL; return -1; }
    return fb_draw(x, y, width, height, 0, stride, pixels);
}
