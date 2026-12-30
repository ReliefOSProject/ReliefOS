#ifndef RELIEFOS_FLTK_ICONS_H
#define RELIEFOS_FLTK_ICONS_H
#include "app_icon_pixels.h"
#include <FL/Fl_PNG_Image.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/Fl_Window.H>
#include <memory>
#include <reliefos/layout.h>
#include <unistd.h>
#include <utility>

namespace reliefos_fltk {
inline void app_icons(const char *app) {
    if(!app || !*app) return;
    for(const char *p=app;*p;++p) if(!((*p>='a' && *p<='z') || (*p>='0' && *p<='9') || *p=='-')) return;
    char path[512],identity[128];
    int length=snprintf(identity,sizeof(identity),"reliefos-%s",app);
    if(length<=0 || length>=int(sizeof(identity))) return;
    Fl_Window::default_xclass(identity);
    constexpr int sizes[] = {16, 32, 48, 64, 128};
    constexpr size_t capacity = sizeof(sizes) / sizeof(sizes[0]);
    std::unique_ptr<Fl_PNG_Image> sources[capacity];
    const Fl_RGB_Image *images[capacity];
    int count = 0;
    for (int size : sizes) {
        length = snprintf(path, sizeof(path), "/usr/share/icons/hicolor/%dx%d/apps/%s.png", size, size, identity);
        if (length <= 0 || length >= int(sizeof(path)) || access(path, R_OK) != 0) continue;
        auto image = std::make_unique<Fl_PNG_Image>(path);
        if (image->fail() || image->w() != size || image->h() != size || image->d() != 4) continue;
        images[count] = image.get();
        sources[count++] = std::move(image);
    }
    if (count > 0) {
        // FLTK copies the native sizes and exposes them through _NET_WM_ICON.
        Fl_Window::default_icons(images, count);
        return;
    }

    // Accept the private 32 px icon in older or minimal installations.
    length = snprintf(path, sizeof(path), RELIEFOS_LAYOUT_RELIEFOS_APPS "/%s/%s.bmp", app, app);
    if (length <= 0 || length >= int(sizeof(path))) return;
    unsigned char rgba[32*32*4];
    if (!read_app_icon(path, rgba)) return;
    Fl_RGB_Image fallback(rgba, 32, 32, 4);
    const Fl_RGB_Image *fallback_images[] = {&fallback};
    Fl_Window::default_icons(fallback_images, 1);
}
}
#endif
