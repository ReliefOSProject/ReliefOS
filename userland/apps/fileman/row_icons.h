/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFOS_FILEMAN_ROW_ICONS_H
#define RELIEFOS_FILEMAN_ROW_ICONS_H

#include <FL/Fl_PNG_Image.H>
#include <string.h>
#include <strings.h>

namespace fm {
enum class RowIcon { Folder, Document, Image, Media, Archive, Shortcut, Device };

inline Fl_Image *row_icon(RowIcon type)
{
    // Fl_Browser borrows its row images. Reuse one copy of each for the
    // directory tree, file list, volume panel and search results.
#define ITEM_ICON(name) {"/usr/share/reliefos/fileman/icons/" name ".png"}
    static Fl_PNG_Image images[] = {
        ITEM_ICON("folder"), ITEM_ICON("document"), ITEM_ICON("image"),
        ITEM_ICON("media"), ITEM_ICON("archive"), ITEM_ICON("shortcut"),
        ITEM_ICON("device"),
    };
#undef ITEM_ICON
    auto &image = images[static_cast<unsigned>(type)];
    return image.fail() ? nullptr : &image;
}

inline RowIcon file_icon(const char *name)
{
    const char *extension = strrchr(name, '.');
    if (!extension) return RowIcon::Document;
    static constexpr struct {
        RowIcon icon;
        const char *extensions[10];
    } groups[] = {
        {RowIcon::Image, {".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".svg", ".tiff", ".ico"}},
        {RowIcon::Media, {".mp3", ".wav", ".m4a", ".flac", ".ogg", ".mp4", ".mkv", ".webm", ".avi"}},
        {RowIcon::Archive, {".tar", ".gz", ".xz", ".zst", ".bz2", ".zip", ".7z", ".rar"}},
        {RowIcon::Shortcut, {".desktop"}},
    };
    for (const auto &group : groups)
        for (const char *suffix : group.extensions) {
            if (!suffix) break;
            if (!strcasecmp(extension, suffix)) return group.icon;
        }
    return RowIcon::Document;
}
} // namespace fm
#endif
