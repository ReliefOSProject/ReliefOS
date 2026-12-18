#ifndef RELIEFWORD_PRINT_H
#define RELIEFWORD_PRINT_H

#include "layout.h"
#include "../shared/printing.h"

namespace rw {

class PrintDocument final : public office_print::Document {
    const rw::Document &source_;
    const Layout &original_layout_;
    Measure measure_;
    rw::Document reflowed_;
    Layout reflowed_layout_;
    office_print::Paper paper_{};
    const rw::Document *active_=nullptr;
    const Layout *active_layout_=nullptr;
    bool reflowed_ready_=false;
public:
    PrintDocument(const rw::Document &source,const Layout &layout,Measure measure);
    office_print::Paper initial_paper() const;
    size_t paginate(const office_print::Paper &paper,unsigned layout,unsigned flags,std::string &error) override;
    bool draw_page(cairo_t *context,size_t page,std::string &error) override;
};

} // namespace rw
#endif
