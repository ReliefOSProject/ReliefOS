#include "pdf.h"
#include "print.h"

#include <assert.h>
#include <cairo-pdf.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static rw::Metrics measure(void *,uint32_t cp,const rw::TextStyle &style) {
    const float width = cp >= 0x2e80 ? style.size : style.size * .55f;
    return {width,style.size * .9f,style.size * .25f};
}

static bool partial_output(int fd,void *,rw::Text &error) {
    assert(write(fd,"incomplete",10) == 10);
    assert(error.set("Test output interrupted"));
    return false;
}

static bool cancel_after_page(void *context,unsigned written,unsigned total) {
    assert(total == 2);
    *static_cast<unsigned *>(context) = written;
    return written < 1;
}

static cairo_status_t collect_png(void *context,const unsigned char *bytes,unsigned length) {
    auto &output=*static_cast<rw::Array<char> *>(context);
    const size_t start=output.size();
    if (!output.resize(start+length)) return CAIRO_STATUS_WRITE_ERROR;
    memcpy(output.data()+start,bytes,length);
    return CAIRO_STATUS_SUCCESS;
}

static bool has_ink(cairo_surface_t *surface,int left,int top,int right,int bottom) {
    cairo_surface_flush(surface);
    const auto *pixels = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    for (int y = top; y < bottom; ++y) {
        const auto *row = reinterpret_cast<const uint32_t *>(pixels + y * stride);
        for (int x = left; x < right; ++x)
            if (row[x] != 0xffffffffu) return true;
    }
    return false;
}

int main(int argc,char **argv) {
    assert(argc == 2);
    char whole[4096], subset[4096], empty[4096], objects[4096], print[4096];
    snprintf(whole,sizeof(whole),"%s/all.pdf",argv[1]);
    snprintf(subset,sizeof(subset),"%s/subset.pdf",argv[1]);
    snprintf(empty,sizeof(empty),"%s/empty.pdf",argv[1]);
    snprintf(objects,sizeof(objects),"%s/objects.pdf",argv[1]);
    snprintf(print,sizeof(print),"%s/print.pdf",argv[1]);

    rw::Editor editor;
    const char text[] = u8"Hello Café 中文\nBullet item\nLeft\tRight\n"
                        "Justified text with enough words to reach the page margin and wrap onto a second line.\n"
                        "\fSecond page";
    assert(editor.insert_utf8(text,sizeof(text) - 1));
    rw::Text title, author;
    assert(title.set(u8"ReliefWord 中文说明") && author.set("ReliefOS"));
    assert(editor.set_properties(title,author));

    rw::PageSettings page = editor.doc.page;
    page.width = 360; page.height = 500;
    assert(page.header.set("Header {page}") && page.footer.set("Footer {page}"));
    assert(editor.set_page(page));
    editor.select(0,5);
    rw::TextStyle style = editor.typing_style;
    style.bold = 1; style.underline = 1; style.strike = 1; style.highlight = 1;
    style.background = 0x00ff00;
    assert(editor.apply_style(style));
    size_t start = 0, end = 0;
    assert(editor.find("Bullet",true,0,start,end));
    editor.select(start,end);
    rw::ParagraphStyle paragraph;
    paragraph.list = rw::ListKind::Bullet;
    assert(editor.apply_paragraph(paragraph,rw::ParaList));
    assert(editor.find("Justified",true,0,start,end));
    editor.select(start,end);
    paragraph.alignment = rw::Alignment::Justify;
    assert(editor.apply_paragraph(paragraph,rw::ParaAlignment));

    rw::Layout layout;
    assert(layout.build(editor.doc,measure) && layout.pages == 2);
    rw::Text error;
    assert(rw::save_pdf(whole,editor.doc,layout,0,1,error));
    assert(rw::save_pdf(subset,editor.doc,layout,1,1,error));
    assert(!rw::save_pdf(subset,editor.doc,layout,1,0,error));
    assert(!rw::save_pdf(subset,editor.doc,layout,0,2,error));

    rw::PrintDocument print_document(editor.doc,layout,measure);
    const office_print::Paper original=print_document.initial_paper();
    assert(original.width==360&&original.height==500&&original.left==54&&original.top==54&&
        original.right==54&&original.bottom==54);
    std::string print_error;
    assert(print_document.paginate(original,0,0,print_error)==2&&print_error.empty());
    cairo_surface_t *printed=cairo_pdf_surface_create(print,original.width,original.height);
    cairo_t *target=cairo_create(printed);
    assert(!print_document.draw_page(target,2,print_error)&&!print_error.empty());
    assert(print_document.draw_page(target,1,print_error)&&print_error.empty());
    cairo_show_page(target);
    cairo_destroy(target);
    cairo_surface_finish(printed);
    assert(cairo_surface_status(printed)==CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(printed);

    const office_print::Paper narrow{160,144,31,21,30,21};
    assert(print_document.paginate(narrow,0,0,print_error)>2&&print_error.empty());
    assert(editor.doc.page.width==original.width&&editor.doc.page.left==original.left&&layout.pages==2);
    cairo_surface_t *preview=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,160,144);
    cairo_t *preview_context=cairo_create(preview);
    assert(print_document.draw_page(preview_context,0,print_error));
    assert(print_document.paginate({160,144,50,21,50,21},0,0,print_error)==0&&!print_error.empty());
    assert(!print_document.draw_page(preview_context,0,print_error));
    assert(print_document.paginate(narrow,0,0,print_error)>2&&print_error.empty());
    assert(print_document.draw_page(preview_context,0,print_error));
    assert(print_document.paginate(original,0,0,print_error)==2&&print_error.empty());
    cairo_destroy(preview_context);
    cairo_surface_destroy(preview);

    const office_print::Paper hardware{360,500,54,72,82,86,{30,72,82,86}};
    assert(print_document.paginate(hardware,0,0,print_error)==2&&print_error.empty());
    preview=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,360,500);
    preview_context=cairo_create(preview);
    cairo_set_source_rgb(preview_context,1,1,1);
    cairo_paint(preview_context);
    assert(print_document.draw_page(preview_context,1,print_error));
    assert(has_ink(preview,110,72,220,88));   // Header
    assert(has_ink(preview,110,398,220,414)); // Footer
    assert(has_ink(preview,262,398,278,414)); // Page number
    assert(!has_ink(preview,0,0,360,72));
    assert(!has_ink(preview,0,414,360,500));
    assert(!has_ink(preview,278,0,360,500));
    cairo_destroy(preview_context);
    cairo_surface_destroy(preview);

    rw::FileStamp before, after;
    assert(rw::file_stamp(whole,before,error) && before.exists);
    assert(!rw::save_generated_document(whole,partial_output,nullptr,error,&before));
    assert(error == "Test output interrupted");
    assert(rw::file_stamp(whole,after,error) && rw::same_stamp(before,after));
    unsigned cancelled_after = 0;
    assert(!rw::save_pdf(whole,editor.doc,layout,0,1,error,&before,cancel_after_page,&cancelled_after));
    assert(cancelled_after == 1 && error == "Operation cancelled");
    assert(rw::file_stamp(whole,after,error) && rw::same_stamp(before,after));
    rw::FileStamp stale;
    assert(!rw::save_pdf(whole,editor.doc,layout,1,1,error,&stale));
    assert(rw::file_stamp(whole,after,error) && rw::same_stamp(before,after));

    rw::Document blank;
    assert(blank.init());
    blank.page.page_numbers = false;
    assert(layout.build(blank,measure));
    assert(rw::save_pdf(empty,blank,layout,0,0,error));

    rw::Editor embedded;
    rw::Embedded table{0,rw::EmbeddedKind::Table,2,1,{}};
    assert(table.contents.set("Invoice\x1f" "Total")&&embedded.insert_object(table));
    assert(embedded.insert_utf8("\n",1));
    cairo_surface_t *pixels=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,24,12);
    cairo_t *paint=cairo_create(pixels);
    cairo_set_source_rgb(paint,0.8,0.2,0.3);
    cairo_paint(paint);
    cairo_destroy(paint);
    rw::Array<char> png;
    assert(cairo_surface_write_to_png_stream(pixels,collect_png,&png)==CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(pixels);
    rw::Embedded image{0,rw::EmbeddedKind::Image,48,24,{}};
    assert(image.contents.set(png.data(),png.size())&&embedded.insert_object(image));
    assert(embedded.insert_utf8("\xcc\x81",2));
    assert(layout.build(embedded.doc,measure)&&layout.grapheme_boundaries[2]&&layout.grapheme_boundaries[3]);
    assert(rw::save_pdf(objects,embedded.doc,layout,0,0,error));
    rw::Text plain,html;
    assert(rw::encode_document(embedded.doc,rw::FileFormat::Text,plain,error));
    assert(strstr(plain.c_str(),"Invoice\tTotal\n[Image]"));
    assert(rw::encode_document(embedded.doc,rw::FileFormat::Html,html,error));
    assert(strstr(html.c_str(),"<table ")&&strstr(html.c_str(),"data:image/png;base64,iVBORw0KGgo"));
}
