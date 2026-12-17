#include "print.h"
#include "document.h"
#include "render.h"
#include <FL/Fl_RGB_Image.H>
#include <limits>
#include <FL/Fl.H>
#include <FL/x.H>
#include <cairo-pdf.h>
#include <cassert>
#include <cstdio>
#include <string>
#include <unistd.h>
using namespace rp;
static void rectangle(Editor &ed, Rect bounds, unsigned color) {
    Object item;
    item.kind = Kind::Rectangle;
    item.rect = bounds;
    item.style.filled = true;
    item.style.fill = color;
    assert(ed.insert_object(item));
}
struct RenderTarget {
    cairo_surface_t *target;
    cairo_t *cr;
    explicit RenderTarget(cairo_surface_t *surface) : target(surface), cr(cairo_create(target)) {}
    void paint(PrintDocument &doc, size_t page) {
        std::string error;
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_paint(cr);
        assert(doc.draw_page(cr, page, error));
    }
    ~RenderTarget() {
        cairo_destroy(cr);
        cairo_surface_finish(target);
        assert(cairo_surface_status(target) == CAIRO_STATUS_SUCCESS);
        cairo_surface_destroy(target);
    }
};
int main(int argc, char **argv) {
    assert(argc == 2 && chdir(argv[1]) == 0);
    fl_open_display();
    const char *families[]={"Noto Sans CJK SC", "Liberation Sans", "Liberation Mono"};
    for (unsigned i = 0; i < 3; ++i) Fl::set_font(16+4*i,families[i]);
    Editor editor;
    assert(editor.set_background(0xa01810));
    rectangle(editor, {24, 30, 110, 65}, 0x185f45);
    assert(editor.set_master(MasterAction::UseCurrent));
    assert(editor.add_slide(Layout::Blank));
    assert(editor.set_master(MasterAction::InheritCurrent));
    rectangle(editor,{730,350,155,112},0x329cbb);
    assert(editor.set_animation(ObjectAnimation::FlyIn));
    std::string notes = "Opening language test 中文と日本語\n";
    for(unsigned i=0;i<120;++i) notes += "Line " + std::to_string(i+1) + "\n";
    notes += "Final note marker";
    assert(editor.set_notes(notes.c_str(), notes.size()));
    assert(editor.add_slide(Layout::Blank));
    assert(editor.set_background(0x000000));
    assert(editor.set_slide_hidden(true));
    assert(editor.set_notes("This hidden note must stay absent", 33));
    const uint32_t colors[] = {0x3868bd,0x6f35bc,0x007f31,0x9f7e00,0x1f7e80,0xce512e};
    for(uint32_t color: colors) {
        assert(editor.add_slide(Layout::Blank));
        assert(editor.set_background(color));
    }
    Text save_error;
    assert(save_deck("fixture.rppt",editor.deck,save_error));
    for(float scale: {0.0f,-1.0f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN(),10000.0f})
        assert(!render_slide_image(editor.deck,1,scale,save_error));
    assert(!render_slide_image(editor.deck,999,1,save_error));
    PrintDocument doc(editor.deck);
    const office_print::Paper portrait{595,842,30,30,30,30};
    const office_print::Paper landscape{842,595,30,30,30,30};
    std::string error;
    FILE *page_counts = fopen("pages.txt", "w");
    assert(page_counts);
    for(auto layout: {PrintSlides,PrintTwoUp,PrintFourUp,PrintSixUp,PrintNotes}) {
        const bool slide_only = layout == PrintSlides;
        const office_print::Paper &paper = slide_only ? landscape : portrait;
        constexpr size_t pages_expected[] = {7,0,4,2,2};
        const size_t pages = doc.paginate(paper,layout,0,error);
        fprintf(stderr, "layout=%u pages=%zu error=%s\n", unsigned(layout), pages, error.c_str());
        assert(error.empty());
        if (layout == PrintNotes) {
            // Font metrics determine how many continuation pages the notes need.
            assert(pages > pages_expected[PrintSlides]);
        } else {
            assert(pages == pages_expected[layout]);
        }
        assert(fprintf(page_counts, "%u %zu\n", unsigned(layout), pages) > 0);
        char name[64];
        snprintf(name,sizeof(name),"layout-%u.pdf",unsigned(layout));
        RenderTarget pdf(cairo_pdf_surface_create(name,paper.width,paper.height));
        for(size_t page=0;page<pages;++page) {
            pdf.paint(doc,page);
            cairo_show_page(pdf.cr);
        }
        snprintf(name,sizeof(name),"layout-%u-preview.png",unsigned(layout));
        RenderTarget preview(cairo_image_surface_create(CAIRO_FORMAT_ARGB32,int(paper.width),int(paper.height)));
        preview.paint(doc,0);
        assert(cairo_surface_write_to_png(preview.target,name) == CAIRO_STATUS_SUCCESS);
        assert(!doc.draw_page(preview.cr,pages,error) && !error.empty());
    }
    assert(fclose(page_counts) == 0);
    assert(doc.paginate(landscape,PrintSixUp,PrintHiddenSlides,error)==2);
    assert(doc.paginate(landscape,PrintSlides,PrintHiddenSlides,error)==9);
    for (size_t i=0;i<editor.deck.slides.size();++i) editor.deck.slides[i].hidden = true;
    assert(doc.paginate(landscape,PrintSlides,0,error)==0 && !error.empty());
    assert(doc.paginate({50,50,20,20,20,20},PrintSlides,PrintHiddenSlides,error)==0 && !error.empty());
}
