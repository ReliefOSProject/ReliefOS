#include "pdf.h"
#include "embedded.h"
#include "../shared/printing.h"

#include <algorithm>
#include <cairo-pdf.h>
#include <pango/pangocairo.h>
#include <errno.h>
#include <libintl.h>
#include <stdio.h>
#include <unistd.h>

#ifndef T
#define T(text) gettext(text)
#endif

namespace rw {
namespace {

struct PdfOutput {
    const Document &doc;
    const Layout &layout;
    unsigned first_page, last_page;
    Progress progress;
    void *context;
    unsigned pages_written = 0;
    int fd = -1, write_error = 0;
};

bool pdf_progress(void *data,unsigned,unsigned) {
    const auto &output = *static_cast<PdfOutput *>(data);
    return !output.progress || output.progress(output.context,output.pages_written,output.last_page - output.first_page + 1);
}

cairo_status_t write_pdf_bytes(void *data,const unsigned char *bytes,unsigned length) {
    auto &output = *static_cast<PdfOutput *>(data);
    while (length) {
        const ssize_t count = write(output.fd,bytes,length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            output.write_error = count < 0 ? errno : EIO;
            return CAIRO_STATUS_WRITE_ERROR;
        }
        bytes += count;
        length -= static_cast<unsigned>(count);
    }
    return CAIRO_STATUS_SUCCESS;
}

void color(cairo_t *context,uint32_t rgb) {
    cairo_set_source_rgb(context,(rgb >> 16) / 255.0,((rgb >> 8) & 255) / 255.0,(rgb & 255) / 255.0);
}

bool printable(uint32_t cp) {
    return cp >= 0x20 && !(cp >= 0x7f && cp <= 0x9f);
}

class PageRenderer {
    cairo_t *context_;
    PangoLayout *text_;
    PangoFontDescription *font_;
    TextStyle font_style_;
    bool font_ready_ = false;
    Array<char> text_buffer_;

    void draw_object(const Embedded &o,double x,double y,double width,double height) {
        if (o.kind==EmbeddedKind::Image) {
            cairo_surface_t *image=read_embedded_png(o.contents);
            if (!image) return;
            cairo_save(context_);
            cairo_translate(context_,x,y);
            cairo_scale(context_,width/cairo_image_surface_get_width(image),height/cairo_image_surface_get_height(image));
            cairo_set_source_surface(context_,image,0,0);
            cairo_paint(context_);
            cairo_restore(context_);
            cairo_surface_destroy(image);
            return;
        }
        const double cell_w=width/o.width,cell_h=height/o.height;
        TextStyle style; style.family=FontFamily::Sans; style.size=10;
        for (unsigned row=0;row<o.height;++row) for (unsigned col=0;col<o.width;++col) {
            const double left=x+col*cell_w,top=y+row*cell_h;
            color(context_,0x566170);
            cairo_rectangle(context_,left,top,cell_w,cell_h);
            cairo_stroke(context_);
            Text text;
            if (cell_h<9||cell_w<5||!o.cell(row,col,text)||text.empty()) continue;
            cairo_save(context_);
            cairo_rectangle(context_,left+2,top+1,cell_w-4,cell_h-2);
            cairo_clip(context_);
            draw_text(text.c_str(),int(text.size()),style,left+3,top+cell_h/2+3.25);
            cairo_restore(context_);
        }
    }

    void set_font(const TextStyle &style) {
        if (font_ready_ && style.size == font_style_.size && style.family == font_style_.family &&
            style.bold == font_style_.bold && style.italic == font_style_.italic) return;
        const char *const families[] = {
            "Liberation Sans,Noto Sans CJK SC,sans-serif",
            "SimSun,Noto Serif CJK SC,Liberation Serif,serif",
            "Liberation Mono,Noto Sans Mono CJK SC,monospace",
        };
        pango_font_description_set_family(font_,families[unsigned(style.family)]);
        pango_font_description_set_absolute_size(font_,style.size * PANGO_SCALE);
        pango_font_description_set_weight(font_,style.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        pango_font_description_set_style(font_,style.italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
        pango_layout_set_font_description(text_,font_);
        font_style_ = style;
        font_ready_ = true;
    }

    void draw_text(const char *bytes,int length,const TextStyle &style,double x,double baseline,double width=0) {
        set_font(style);
        pango_layout_set_text(text_,bytes,length);
        color(context_,style.foreground);
        const double top = baseline - pango_layout_get_baseline(text_) / double(PANGO_SCALE);
        if (width > 0) {
            PangoRectangle logical{};
            pango_layout_get_extents(text_,nullptr,&logical);
            if (logical.width > 0) {
                const double scale = width * PANGO_SCALE / logical.width;
                if (scale > .125 && scale < 8 && (scale < .98 || scale > 1.02)) {
                    cairo_save(context_);
                    cairo_translate(context_,x,top);
                    cairo_scale(context_,scale,1);
                    cairo_move_to(context_,0,0);
                    pango_cairo_show_layout(context_,text_);
                    cairo_restore(context_);
                    return;
                }
            }
        }
        cairo_move_to(context_,x,top);
        pango_cairo_show_layout(context_,text_);
    }

    bool decoration(const Text &value,unsigned page,const TextStyle &style,double left,double center,double width) {
        if (value.empty()) return true;
        if (!text_buffer_.resize(value.size() + 1)) return false;
        char *bytes = text_buffer_.data();
        const size_t length = format_page_text(value,page,bytes,text_buffer_.size());
        for (size_t i = 0; i < length; ++i)
            if (static_cast<unsigned char>(bytes[i]) < 0x20) bytes[i] = ' ';
        set_font(style);
        pango_layout_set_text(text_,bytes,int(length));
        PangoRectangle logical{};
        pango_layout_get_extents(text_,nullptr,&logical);
        cairo_save(context_);
        cairo_rectangle(context_,left,center - PageDecorationHeight / 2,width,PageDecorationHeight);
        cairo_clip(context_);
        color(context_,style.foreground);
        cairo_move_to(context_,left + (width - logical.width / double(PANGO_SCALE)) / 2,
                      center - (logical.y + logical.height / 2.0) / PANGO_SCALE);
        pango_cairo_show_layout(context_,text_);
        cairo_restore(context_);
        return true;
    }

    bool draw_run(const Document &doc,const Layout &layout,const Line &line,
                  size_t cluster_start,size_t start,size_t end) {
        if (const Embedded *o=doc.chars[start].codepoint==ObjectMarker?doc.object_at(start):nullptr) {
            const GlyphBox &box=layout.boxes[start];
            draw_object(*o,box.x,line.baseline-box.height,box.width,box.height);
            return true;
        }
        const TextStyle &style = doc.style_at(start);
        double width = 0;
        for (size_t i = start; i < end; ++i) width += layout.boxes[i].width;
        const double x = layout.boxes[width > 0 ? start : cluster_start].x;
        if (style.highlight) {
            color(context_,style.background);
            cairo_rectangle(context_,x,line.y,width > 0 ? width : 1.5,line.height);
            cairo_fill(context_);
        }
        if (!text_buffer_.resize((end - start) * 4)) return false;
        char *bytes = text_buffer_.data();
        int length = 0;
        for (size_t i = start; i < end; ++i) {
            const uint32_t cp = doc.chars[i].codepoint;
            if (printable(cp)) length += encode_utf8(cp,bytes + length);
        }
        if (!length) return true;
        draw_text(bytes,length,style,x,line.baseline,width);
        if (style.underline) {
            cairo_move_to(context_,x,line.baseline + 1.5);
            cairo_line_to(context_,x + width,line.baseline + 1.5);
        }
        if (style.strike) {
            const double y = line.baseline - style.size * .32;
            cairo_move_to(context_,x,y);
            cairo_line_to(context_,x + width,y);
        }
        if (style.underline || style.strike) cairo_stroke(context_);
        return true;
    }

public:
    explicit PageRenderer(cairo_t *context) : context_(context),font_(pango_font_description_new()) {
        PangoFontMap *map = pango_cairo_font_map_new();
        PangoContext *pango = pango_font_map_create_context(map);
        pango_cairo_update_context(context,pango);
        text_ = pango_layout_new(pango);
        g_object_unref(pango);
        g_object_unref(map);
        pango_layout_set_single_paragraph_mode(text_,true);
    }
    ~PageRenderer() {
        pango_font_description_free(font_);
        g_object_unref(text_);
    }
    bool draw_margin(const PageSettings &page,unsigned index,bool footer,const office_print::Paper *paper) {
        TextStyle style;
        style.family = FontFamily::Sans;
        style.size = 9;
        style.foreground = 0x686868;
        const double width = page.width - page.left - page.right;
        double y = footer ? page.height - page.bottom / 2.0 : page.top / 2.0;
        if (paper) {
            const double half = PageDecorationHeight / 2;
            if (footer) y = std::min(y, paper->height - paper->printer_margins.bottom - half);
            else y = std::max(y, paper->printer_margins.top + half);
        }
        if (!decoration(footer ? page.footer : page.header,index,style,page.left,y,width)) return false;
        if (footer && page.page_numbers) {
            char number[16];
            const int length = snprintf(number,sizeof(number),"%u",index + 1);
            double x = page.width - 50, baseline = y;
            if (paper) {
                set_font(style);
                pango_layout_set_text(text_,number,length);
                PangoRectangle logical{};
                pango_layout_get_extents(text_,nullptr,&logical);
                x = std::min(x, paper->width - paper->printer_margins.right - logical.width / double(PANGO_SCALE) - 2);
                baseline += (pango_layout_get_baseline(text_) - logical.y - logical.height / 2.0) / PANGO_SCALE;
            }
            draw_text(number,length,style,x,baseline);
        }
        return true;
    }
    bool draw_line(const Document &doc,const Layout &layout,const Line &line) {
        if (line.paragraph_start) {
            const ListKind kind = doc.paragraphs[line.paragraph].style.list;
            if (kind != ListKind::Plain) {
                TextStyle style = doc.style_at(line.start);
                style.foreground = 0x303030;
                char label[32];
                const int length = kind == ListKind::Number ? snprintf(label,sizeof(label),"%u.",line.list_number)
                                                           : snprintf(label,sizeof(label),"•");
                draw_text(label,length,style,line.x - 20,line.baseline);
            }
        }
        for (size_t cluster = line.start; cluster < line.end;) {
            size_t cluster_end = cluster + 1;
            while (cluster_end < line.end && !layout.grapheme_boundaries[cluster_end]) ++cluster_end;
            for (size_t run = cluster; run < cluster_end;) {
                size_t next = run + 1;
                while (next < cluster_end && doc.chars[next].style == doc.chars[run].style) ++next;
                if (!draw_run(doc,layout,line,cluster,run,next)) return false;
                run = next;
            }
            cluster = cluster_end;
        }
        return true;
    }
    bool draw_page(const Document &doc,const PageSettings &page,const Layout &layout,unsigned index,
                   const office_print::Paper *paper=nullptr) {
        size_t first=0,last=layout.lines.size();
        while (first<last) {
            const size_t middle=first+(last-first)/2;
            if (layout.lines[middle].page<index) first=middle+1;
            else last=middle;
        }
        cairo_save(context_);
        cairo_set_line_width(context_,.75);
        cairo_new_path(context_);
        if (paper) {
            const auto &hard = paper->printer_margins;
            cairo_rectangle(context_,hard.left,hard.top,paper->width-hard.left-hard.right,
                            paper->height-hard.top-hard.bottom);
        } else cairo_rectangle(context_,0,0,page.width,page.height);
        cairo_clip(context_);
        bool ok=draw_margin(page,index,false,paper);
        for (size_t line=first;ok&&line<layout.lines.size()&&layout.lines[line].page==index;++line)
            ok=draw_line(doc,layout,layout.lines[line]);
        if (ok) ok=draw_margin(page,index,true,paper);
        cairo_restore(context_);
        return ok;
    }
};

bool valid_layout(const Document &doc,const Layout &layout,unsigned first_page,unsigned last_page,Text &error) {
    if (!layout.error.empty()) { error=layout.error; return false; }
    if (layout.lines.empty()||layout.boxes.size()!=doc.chars.size()+1||
        layout.grapheme_boundaries.size()!=doc.chars.size()+1||
        first_page>last_page||last_page>=layout.pages) {
        error.set(T("Invalid PDF page range or document layout"));
        return false;
    }
    return true;
}

bool write_pdf(int fd,void *data,Text &error) {
    auto &output = *static_cast<PdfOutput *>(data);
    output.fd = fd;
    const Document &doc = output.doc;
    const Layout &layout = output.layout;
    cairo_surface_t *surface = cairo_pdf_surface_create_for_stream(write_pdf_bytes,&output,doc.page.width,doc.page.height);
    cairo_pdf_surface_set_metadata(surface,CAIRO_PDF_METADATA_TITLE,doc.title.c_str());
    cairo_pdf_surface_set_metadata(surface,CAIRO_PDF_METADATA_AUTHOR,doc.author.c_str());
    cairo_pdf_surface_set_metadata(surface,CAIRO_PDF_METADATA_CREATOR,"ReliefWord");
    cairo_t *context = cairo_create(surface);
    bool drawn = true, cancelled = false;
    if (cairo_status(context) == CAIRO_STATUS_SUCCESS) {
        PageRenderer renderer(context);
        for (unsigned page = output.first_page; page <= output.last_page; ++page) {
            char page_number[16];
            snprintf(page_number,sizeof(page_number),"%u",page + 1);
            cairo_pdf_surface_set_page_label(surface,page_number);
            drawn = renderer.draw_page(doc,doc.page,layout,page);
            if (!drawn || cairo_status(context) != CAIRO_STATUS_SUCCESS) break;
            cairo_show_page(context);
            ++output.pages_written;
            if (!pdf_progress(&output,0,0)) { cancelled = true; break; }
        }
    }
    cairo_status_t status = cairo_status(context);
    cairo_destroy(context);
    cairo_surface_finish(surface);
    if (status == CAIRO_STATUS_SUCCESS) status = cairo_surface_status(surface);
    cairo_surface_destroy(surface);
    if (cancelled) { error.set(T("Operation cancelled")); return false; }
    if (!drawn) { error.set(T("Not enough memory")); return false; }
    if (status == CAIRO_STATUS_SUCCESS) return true;
    char message[256];
    const char *detail = output.write_error ? strerror(output.write_error) : cairo_status_to_string(status);
    snprintf(message,sizeof(message),"%s: %s",T("Could not write the PDF file"),detail);
    error.set(message);
    return false;
}

} // namespace

bool paint_document_page(cairo_t *context,const Document &doc,const PageSettings &page,
                         const Layout &layout,unsigned index,const office_print::Paper &paper,Text &error) {
    if (!valid_layout(doc,layout,index,index,error)) return false;
    if (cairo_status(context)==CAIRO_STATUS_SUCCESS) {
        PageRenderer renderer(context);
        if (!renderer.draw_page(doc,page,layout,index,&paper)) {
            error.set(T("Not enough memory"));
            return false;
        }
    }
    const cairo_status_t status=cairo_status(context);
    if (status!=CAIRO_STATUS_SUCCESS) {
        error.set(cairo_status_to_string(status));
        return false;
    }
    error.clear();
    return true;
}

bool save_pdf(const char *path,const Document &doc,const Layout &layout,
              unsigned first_page,unsigned last_page,Text &error,const FileStamp *expected,
              Progress progress,void *context) {
    if (!doc.validate(error)||!valid_layout(doc,layout,first_page,last_page,error)) return false;
    PdfOutput output{doc,layout,first_page,last_page,progress,context};
    return save_generated_document(path,write_pdf,&output,error,expected,pdf_progress);
}

} // namespace rw
