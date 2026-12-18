#ifndef RELIEFWORD_PDF_H
#define RELIEFWORD_PDF_H
#include "document.h"
#include "layout.h"
#include <cairo.h>
namespace office_print { struct Paper; }
namespace rw {
constexpr double PageDecorationHeight = 16;
bool paint_document_page(cairo_t *context,const Document &doc,const PageSettings &page,
                         const Layout &layout,unsigned index,const office_print::Paper &paper,Text &error);
bool save_pdf(const char *path,const Document &doc,const Layout &layout,
              unsigned first_page,unsigned last_page,Text &error,const FileStamp *expected=nullptr,
              Progress progress=nullptr,void *context=nullptr);
}
#endif
