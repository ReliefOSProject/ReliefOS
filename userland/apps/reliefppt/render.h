#ifndef RELIEFPPT_RENDER_H
#define RELIEFPPT_RENDER_H
#include "geometry.h"
#include <FL/Enumerations.H>
class Fl_RGB_Image;
namespace rp {
Fl_Font style_font(const Style &);
Fl_Font editing_font(const Style &, const char *, size_t);
float measure_text(void *, const char *, size_t, const Style &);
struct AnimationFrame { float progress[MaxObjectsPerSlide]{}; };
bool draw_slide(const Deck &, size_t, int x, int y, float scale, const Array<Object> *preview = nullptr,
                Text *error = nullptr, const AnimationFrame *animation = nullptr);
Fl_RGB_Image *render_slide_image(const Deck &, size_t, float scale, Text &error);
bool render_png(const Deck &, size_t, Text &png, Text &error, bool force_rgb = false);
using ExportProgress = bool (*)(void *, unsigned, unsigned);
enum class PdfLayout { FullSlide = 1, TwoPerPage = 2, FourPerPage = 4 };
bool render_pdf(const Deck &, PdfLayout, Text &pdf, Text &error,
                ExportProgress progress = nullptr, void *context = nullptr);
bool render_html(const Deck &, Text &html, Text &error, ExportProgress progress = nullptr,
                 void *context = nullptr);
bool load_image(const char *, Asset &, Text &error);
bool text_overflows(const Object &);
} // namespace rp
#endif
