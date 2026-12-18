#include "print.h"
#include "pdf.h"

#include <algorithm>
#include <cmath>
#include <libintl.h>

#define T(text) gettext(text)

namespace rw {
namespace {

bool unchanged_paper(const PageSettings &a,const PageSettings &b) {
    return a.width==b.width&&a.height==b.height&&a.left==b.left&&a.right==b.right&&
        a.top==b.top&&a.bottom==b.bottom;
}

bool configure_paper(PageSettings &settings,const office_print::Paper &paper) {
    const auto &hard=paper.printer_margins;
    const double values[]={paper.width,paper.height,paper.left,paper.top,paper.right,paper.bottom,
        hard.left,hard.top,hard.right,hard.bottom};
    for (double value : values)
        if (!std::isfinite(value)||value<0||value>2000) return false;
    settings.width=uint16_t(std::lround(paper.width));
    settings.height=uint16_t(std::lround(paper.height));
    const double header=settings.header.empty()?0:PageDecorationHeight;
    const double footer=settings.footer.empty()&&!settings.page_numbers?0:PageDecorationHeight;
    settings.left=uint16_t(std::ceil(std::max(paper.left,hard.left)));
    settings.top=uint16_t(std::ceil(std::max(paper.top,hard.top+header)));
    const double right=hard.right+settings.width-paper.width;
    const double bottom=hard.bottom+settings.height-paper.height;
    settings.right=uint16_t(std::ceil(std::max(paper.right,right)));
    settings.bottom=uint16_t(std::ceil(std::max(paper.bottom,bottom+footer)));
    return settings.width>=144&&settings.height>=144&&
        settings.left+settings.right+72<=settings.width&&settings.top+settings.bottom+72<=settings.height;
}

} // namespace

PrintDocument::PrintDocument(const rw::Document &source,const Layout &layout,Measure measure)
    :source_(source),original_layout_(layout),measure_(measure) {}

office_print::Paper PrintDocument::initial_paper() const {
    const PageSettings &page=source_.page;
    return {double(page.width),double(page.height),double(page.left),double(page.top),double(page.right),double(page.bottom)};
}

size_t PrintDocument::paginate(const office_print::Paper &paper,unsigned,unsigned,std::string &error) {
    active_=nullptr;
    active_layout_=nullptr;
    PageSettings settings=source_.page;
    if (!configure_paper(settings,paper)) {
        error=T("The selected paper and margins leave too little space for this document");
        return 0;
    }
    if (unchanged_paper(settings,source_.page)) {
        active_=&source_;
        active_layout_=&original_layout_;
    } else {
        if (!reflowed_ready_||!unchanged_paper(settings,reflowed_.page)) {
            if (reflowed_.styles.empty()&&!reflowed_.clone_from(source_)) {
                error=T("Not enough memory");
                return 0;
            }
            reflowed_.page=settings;
            reflowed_ready_=reflowed_layout_.build(reflowed_,measure_);
            if (!reflowed_ready_) {
                error=T(reflowed_layout_.error.c_str());
                return 0;
            }
        }
        active_=&reflowed_;
        active_layout_=&reflowed_layout_;
    }
    paper_=paper;
    error.clear();
    return active_layout_->pages;
}

bool PrintDocument::draw_page(cairo_t *context,size_t page,std::string &error) {
    if (!active_layout_||page>=active_layout_->pages) {
        error=T("Invalid PDF page range or document layout");
        return false;
    }
    Text detail;
    if (!paint_document_page(context,*active_,active_->page,*active_layout_,unsigned(page),paper_,detail)) {
        error=T(detail.c_str());
        return false;
    }
    error.clear();
    return true;
}

} // namespace rw
