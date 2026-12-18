#include "window.h"
#include "view.h"
#include "embedded.h"
#include "../fltk_support.h"
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Value_Input.H>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
namespace rw {
namespace {
bool search_escape(int event) {
    return (event==FL_KEYDOWN||event==FL_SHORTCUT)&&Fl::event_key()==FL_Escape;
}
class SearchWindow : public Fl_Window {
public:
    using Fl_Window::Fl_Window;
    int handle(int event) override {
        if(search_escape(event)) { do_callback(); return 1; }
        return Fl_Window::handle(event);
    }
};
class SearchInput : public Fl_Input {
public:
    using Fl_Input::Fl_Input;
    int handle(int event) override {
        // FLTK dispatches keys to the focused input before its window. Make
        // cancellation explicit here as well as for buttons in SearchWindow.
        if(search_escape(event)) { window()->do_callback(); return 1; }
        return Fl_Input::handle(event);
    }
};
void field(Fl_Widget &widget) { widget.align(FL_ALIGN_TOP_LEFT); }
void number(Fl_Value_Input &input,double value,double low,double high,double step=1) { input.value(value); input.bounds(low,high); input.step(step); field(input); }
bool valid_number(const Fl_Value_Input &input,double low,double high) {
    double value=input.value(); return isfinite(value)&&value>=low&&value<=high;
}
void close_dialog(Fl_Widget *widget,void *) { widget->window()->hide(); }
void accept_dialog(Fl_Widget *widget,void *context) {
    *static_cast<bool *>(context)=true;
    close_dialog(widget,nullptr);
}
void wait_dialog(Fl_Window &window) {
    reliefos_fltk::style(&window); window.set_modal();
    int X,Y,W,H; Fl::screen_work_area(X,Y,W,H); window.position(X+(W-window.w())/2,Y+(H-window.h())/2);
    window.show(); while(window.shown()) Fl::wait();
}
bool append(Array<char> &output,const char *data,size_t size) {
    const size_t offset=output.size();
    if(size>MaxChars*4-offset||!output.resize(offset+size)) return false;
    if(size) memcpy(output.data()+offset,data,size);
    return true;
}
class TableEditorDialog : public Fl_Window {
    class CellInput : public Fl_Input {
        TableEditorDialog &dialog_;
        unsigned row_,column_;
    public:
        CellInput(int x,int y,TableEditorDialog &dialog,unsigned row,unsigned column)
            :Fl_Input(x,y,142,26),dialog_(dialog),row_(row),column_(column) {}
        int handle(int event) override {
            if(event==FL_KEYDOWN&&Fl::event_key()=='v'&&Fl::event_state(FL_CTRL|FL_SHIFT)==(FL_CTRL|FL_SHIFT)) {
                dialog_.request_paste();
                return 1;
            }
            const int handled=Fl_Input::handle(event);
            if(handled&&(event==FL_FOCUS||(event==FL_PUSH&&Fl::event_button()==FL_LEFT_MOUSE)))
                dialog_.select(row_,column_);
            return handled;
        }
    };
    TableCells &table_;
    Fl_Scroll *grid_=nullptr;
    Fl_Box *position_=nullptr;
    Fl_Button *actions_[6]{};
    CellInput *cells_[MaxTableRows*MaxTableColumns]{};
    unsigned row_=0,column_=0;
    bool rebuilding_=false;

    void select(unsigned row,unsigned column) {
        if(rebuilding_) return;
        row_=row; column_=column;
        char label[96];
        snprintf(label,sizeof(label),T("Row %u of %u, column %u of %u"),row+1,table_.rows(),column+1,table_.columns());
        position_->copy_label(label);
        const CellInput *cell=cells_[row*table_.columns()+column];
        const int left=grid_->x()+4,top=grid_->y()+4;
        const int right=grid_->x()+grid_->w()-Fl::scrollbar_size()-4;
        const int bottom=grid_->y()+grid_->h()-Fl::scrollbar_size()-4;
        int x=grid_->xposition(),y=grid_->yposition();
        if(cell->x()<left) x+=cell->x()-left;
        else if(cell->x()+cell->w()>right) x+=cell->x()+cell->w()-right;
        if(cell->y()<top) y+=cell->y()-top;
        else if(cell->y()+cell->h()>bottom) y+=cell->y()+cell->h()-bottom;
        grid_->scroll_to(x,y);
    }

    void rebuild() {
        rebuilding_=true;
        grid_->scroll_to(0,0);
        grid_->clear();
        Fl_Group *previous=Fl_Group::current();
        grid_->begin();
        for(unsigned row=0;row<table_.rows();++row) for(unsigned column=0;column<table_.columns();++column) {
            CellInput *cell=new CellInput(grid_->x()+4+column*148,grid_->y()+4+row*30,*this,row,column);
            cell->maximum_size(192);
            cell->value(table_.at(row,column).c_str());
            cells_[row*table_.columns()+column]=cell;
        }
        grid_->end();
        Fl_Group::current(previous);
        const bool enabled[]={table_.rows()<MaxTableRows,table_.rows()<MaxTableRows,table_.rows()>1,
            table_.columns()<MaxTableColumns,table_.columns()<MaxTableColumns,table_.columns()>1};
        for(unsigned i=0;i<6;++i) {
            if(enabled[i]) actions_[i]->activate(); else actions_[i]->deactivate();
        }
        rebuilding_=false;
        select(row_,column_);
        grid_->redraw();
    }

    void change(unsigned action) {
        const TableAxis axis=action<3?TableAxis::Row:TableAxis::Column;
        unsigned &selection=axis==TableAxis::Row?row_:column_;
        const bool insert=action%3!=2;
        const unsigned index=selection+(action%3==1);
        if(!read_cells()||!table_.change(axis,index,insert)) {
            fl_alert("%s",T("Could not update the table structure"));
            return;
        }
        const unsigned count=axis==TableAxis::Row?table_.rows():table_.columns();
        selection=index<count?index:count-1;
        rebuild();
        cells_[row_*table_.columns()+column_]->take_focus();
    }

    void request_paste() { Fl::paste(*this,1); }

public:
    bool accepted=false;
    explicit TableEditorDialog(TableCells &table):Fl_Window(760,466,T("Edit table cells")),table_(table) {
        const char *labels[]={T("Insert row above"),T("Insert row below"),T("Delete row"),
            T("Insert column left"),T("Insert column right"),T("Delete column")};
        for(unsigned i=0;i<6;++i) {
            actions_[i]=new Fl_Button(14+(i%3)*148,14+(i/3)*36,142,30,labels[i]);
            actions_[i]->clear_visible_focus();
            actions_[i]->callback([](Fl_Widget *widget,void *data) {
                auto *dialog=static_cast<TableEditorDialog *>(widget->window());
                dialog->change(unsigned(reinterpret_cast<uintptr_t>(data)));
            },reinterpret_cast<void *>(uintptr_t(i)));
        }
        position_=new Fl_Box(466,14,280,66);
        position_->align(FL_ALIGN_LEFT|FL_ALIGN_INSIDE);
        grid_=new Fl_Scroll(14,90,732,320);
        grid_->type(Fl_Scroll::BOTH_ALWAYS);
        grid_->end();
        auto *copy=new Fl_Button(14,424,142,30,T("Copy table"));
        copy->callback([](Fl_Widget *widget,void *) {
            auto *dialog=static_cast<TableEditorDialog *>(widget->window());
            Text text;
            if(dialog->read_cells()&&dialog->table_.copy(text)) Fl::copy(text.c_str(),int(text.size()),1);
            else fl_alert("%s",T("Could not copy the table cells"));
        });
        auto *paste=new Fl_Button(162,424,142,30,T("Paste cells"));
        paste->tooltip(T("Paste cells (Ctrl+Shift+V)"));
        paste->callback([](Fl_Widget *widget,void *) { static_cast<TableEditorDialog *>(widget->window())->request_paste(); });
        auto *cancel=new Fl_Button(536,424,100,30,T("Cancel"));
        cancel->callback(close_dialog);
        auto *apply=new Fl_Return_Button(646,424,100,30,T("Apply"));
        apply->callback(accept_dialog,&accepted);
        end();
        rebuild();
    }

    int handle(int event) override {
        if(event!=FL_PASTE) return Fl_Window::handle(event);
        if(!read_cells()||!table_.paste(row_,column_,Fl::event_text(),size_t(Fl::event_length()))) {
            fl_alert("%s",T("The clipboard must contain tab-separated cells that fit in the table"));
            return 1;
        }
        rebuild();
        cells_[row_*table_.columns()+column_]->take_focus();
        return 1;
    }

    bool read_cells() {
        for(unsigned row=0;row<table_.rows();++row) for(unsigned column=0;column<table_.columns();++column) {
            const CellInput *cell=cells_[row*table_.columns()+column];
            if(!table_.set(row,column,cell->value(),size_t(cell->size()))) return false;
        }
        return true;
    }
};
const Embedded *selected_object(const Editor &editor) {
    size_t at=editor.selection_start();
    if(const Embedded *object=editor.doc.object_at(at)) return object;
    return at==editor.selection_end()&&at?editor.doc.object_at(at-1):nullptr;
}
bool read_image_file(const char *path,Text &output) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK);
    if(fd<0) return false;
    struct stat status{};
    bool ok=fstat(fd,&status)==0&&S_ISREG(status.st_mode)&&status.st_size>=33&&status.st_size<=4*1024*1024;
    Array<char> bytes;
    if(ok) ok=bytes.resize(size_t(status.st_size));
    for(size_t offset=0;ok&&offset<bytes.size();) {
        ssize_t length=read(fd,bytes.data()+offset,bytes.size()-offset);
        if(length<0&&errno==EINTR) continue;
        if(length<=0) { ok=false; break; }
        offset+=size_t(length);
    }
    close(fd);
    return ok&&output.set(bytes.data(),bytes.size());
}
size_t paragraph_end(const Document &doc,size_t index) {
    return index+1<doc.paragraphs.size()?doc.paragraphs[index+1].start-1:doc.chars.size();
}
struct OutlineEntry { size_t offset; unsigned level; Text title; unsigned page=0; };
bool collect_headings(const Document &doc,Array<OutlineEntry> &headings,size_t skip_start=0,size_t skip_end=0) {
    for(size_t index=0;index<doc.paragraphs.size();++index) {
        const Paragraph &paragraph=doc.paragraphs[index];
        const size_t end=paragraph_end(doc,index);
        if(!paragraph.style.heading||paragraph.start==end||
           (paragraph.start>=skip_start&&paragraph.start<skip_end)) continue;
        Array<char> bytes;
        for(size_t i=paragraph.start;i<end;++i) {
            uint32_t cp=doc.chars[i].codepoint;
            if(cp=='\f'||cp==ObjectMarker||cp=='\t') cp=' ';
            char encoded[4];
            const unsigned count=encode_utf8(cp,encoded);
            if(!append(bytes,encoded,count)) return false;
        }
        Text title;
        if(!title.set(bytes.data(),bytes.size())||!headings.push({paragraph.start,paragraph.style.heading,title})) return false;
    }
    return true;
}
}
void WordWindow::page_dialog() {
    const PageSettings &page=editor.doc.page;
    Fl_Window dialog(480,500,T("Page setup")); int accepted=0;
    Fl_Choice paper(22,40,205,28,T("Paper size")); field(paper); paper.add("A4"); paper.add("Letter"); paper.add(T("Custom"));
    unsigned short_edge=page.width<page.height?page.width:page.height,long_edge=page.width>page.height?page.width:page.height;
    paper.value(short_edge==595&&long_edge==842?0:short_edge==612&&long_edge==792?1:2);
    Fl_Choice orientation(253,40,205,28,T("Orientation")); field(orientation); orientation.add(T("Portrait")); orientation.add(T("Landscape")); orientation.value(page.width>page.height);
    Fl_Value_Input width(22,100,205,28,T("Width (mm)")),height(253,100,205,28,T("Height (mm)"));
    number(width,page.width*25.4/72,50,1000,.1); number(height,page.height*25.4/72,50,1000,.1);
    Fl_Value_Input left(22,166,205,28,T("Left margin (mm)")),right(253,166,205,28,T("Right margin (mm)"));
    Fl_Value_Input top(22,222,205,28,T("Top margin (mm)")),bottom(253,222,205,28,T("Bottom margin (mm)"));
    number(left,page.left*25.4/72,0,100,.1); number(right,page.right*25.4/72,0,100,.1);
    number(top,page.top*25.4/72,0,100,.1); number(bottom,page.bottom*25.4/72,0,100,.1);
    Fl_Input header(22,284,436,28,T("Header")); field(header); header.value(page.header.c_str()); header.maximum_size(512);
    Fl_Input footer(22,342,436,28,T("Footer ({page} inserts the page number)")); field(footer); footer.value(page.footer.c_str()); footer.maximum_size(512);
    Fl_Check_Button numbers(22,389,436,28,T("Show page numbers")); numbers.value(page.page_numbers);
    Fl_Button cancel(268,454,90,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button apply(368,454,90,30,T("Apply"));
    apply.callback([](Fl_Widget *widget,void *context){ *static_cast<int *>(context)=1; widget->window()->hide(); },&accepted);
    dialog.end();
    struct Sizes { Fl_Value_Input *width,*height; } sizes{&width,&height};
    auto availability=[](Fl_Widget *widget,void *context) {
        auto *fields=static_cast<Sizes *>(context); bool custom=static_cast<Fl_Choice *>(widget)->value()==2;
        if(custom) { fields->width->activate(); fields->height->activate(); } else { fields->width->deactivate(); fields->height->deactivate(); }
    };
    paper.callback(availability,&sizes); availability(&paper,&sizes);
    for(;;) {
        accepted=0; wait_dialog(dialog); if(!accepted) break;
        if(!valid_number(width,50,1000)||!valid_number(height,50,1000)||
           !valid_number(left,0,100)||!valid_number(right,0,100)||
           !valid_number(top,0,100)||!valid_number(bottom,0,100)) {
            fl_alert("%s",T("Enter finite page values within the displayed ranges")); continue;
        }
        PageSettings candidate=page;
        candidate.width=uint16_t(round(width.value()*72/25.4)); candidate.height=uint16_t(round(height.value()*72/25.4));
        if(paper.value()==0) { candidate.width=595; candidate.height=842; }
        else if(paper.value()==1) { candidate.width=612; candidate.height=792; }
        if((orientation.value()==0&&candidate.width>candidate.height)||(orientation.value()==1&&candidate.width<candidate.height)) { uint16_t n=candidate.width; candidate.width=candidate.height; candidate.height=n; }
        candidate.left=uint16_t(round(left.value()*72/25.4)); candidate.right=uint16_t(round(right.value()*72/25.4));
        candidate.top=uint16_t(round(top.value()*72/25.4)); candidate.bottom=uint16_t(round(bottom.value()*72/25.4)); candidate.page_numbers=numbers.value();
        if(!candidate.header.set(header.value())||!candidate.footer.set(footer.value())) { fl_alert("%s",T("Not enough memory")); continue; }
        if(editor.set_page(candidate)) { changed(); break; }
        fl_alert("%s",T(editor.error.c_str()));
    }
    view->take_focus();
}
void WordWindow::paragraph_dialog() {
    ParagraphStyle style=editor.doc.paragraphs[editor.doc.paragraph_at(editor.caret)].style;
    Fl_Window dialog(464,375,T("Paragraph")); int accepted=0;
    Fl_Choice alignment(22,40,198,28,T("Alignment")); field(alignment); alignment.add(T("Left")); alignment.add(T("Center")); alignment.add(T("Right")); alignment.add(T("Justify")); alignment.value(int(style.alignment));
    Fl_Choice list(244,40,198,28,T("List")); field(list); list.add(T("None")); list.add(T("Bullets")); list.add(T("Numbering")); list.value(int(style.list));
    Fl_Value_Input left(22,105,198,28,T("Left indent (mm)")),right(244,105,198,28,T("Right indent (mm)"));
    number(left,style.left_indent*25.4/72,0,100,.1); number(right,style.right_indent*25.4/72,0,100,.1);
    Fl_Value_Input first(22,167,198,28,T("First line indent (mm)")),spacing(244,167,198,28,T("Line spacing (%)"));
    number(first,style.first_indent*25.4/72,-50,100,.1); number(spacing,style.line_spacing,100,300,5);
    Fl_Value_Input before(22,229,198,28,T("Space before (pt)")),after(244,229,198,28,T("Space after (pt)"));
    number(before,style.before,0,144); number(after,style.after,0,144);
    Fl_Button cancel(244,323,92,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button apply(350,323,92,30,T("Apply")); apply.callback([](Fl_Widget *widget,void *context){ *static_cast<int *>(context)=1; widget->window()->hide(); },&accepted); dialog.end();
    for(;;) {
        accepted=0; wait_dialog(dialog); if(!accepted) break;
        if(!valid_number(left,0,100)||!valid_number(right,0,100)||
           !valid_number(first,-50,100)||!valid_number(spacing,100,300)||
           !valid_number(before,0,144)||!valid_number(after,0,144)) {
            fl_alert("%s",T("Enter finite paragraph values within the displayed ranges")); continue;
        }
        style.alignment=Alignment(alignment.value()); style.list=ListKind(list.value());
        style.left_indent=int16_t(round(left.value()*72/25.4)); style.right_indent=int16_t(round(right.value()*72/25.4)); style.first_indent=int16_t(round(first.value()*72/25.4));
        style.before=uint16_t(before.value()); style.after=uint16_t(after.value()); style.line_spacing=uint16_t(spacing.value());
        if(editor.apply_paragraph(style)) { changed(); break; } fl_alert("%s",T(editor.error.c_str()));
    }
    view->take_focus();
}
void WordWindow::navigation_dialog(bool paragraph) {
    if(!paragraph&&!view->reflow()) return;
    const unsigned count=paragraph?unsigned(editor.doc.paragraphs.size()):view->layout.pages;
    const char *title=paragraph?T("Go to paragraph"):T("Go to page");
    Fl_Window dialog(360,144,title);
    char prompt[96];
    snprintf(prompt,sizeof(prompt),paragraph?T("Paragraph number (1–%u)"):T("Page number (1–%u)"),count);
    Fl_Value_Input index(20,44,320,28,prompt);
    number(index,(paragraph?editor.doc.paragraph_at(editor.caret):view->current_page())+1,1,count);
    Fl_Button cancel(81,94,90,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button go(181,94,159,30,title);
    bool accepted=false;
    go.callback(accept_dialog,&accepted);
    dialog.end();
    for(;;) {
        accepted=false;
        wait_dialog(dialog);
        if(!accepted) break;
        if(valid_number(index,1,count)&&floor(index.value())==index.value()) {
            const unsigned target=unsigned(index.value())-1;
            if(paragraph) {
                const size_t offset=editor.doc.paragraphs[target].start;
                view->reveal_selection(offset,offset);
                break;
            }
            if(view->go_to_page(target)) break;
        }
        fl_alert("%s",paragraph?T("Enter a paragraph number in the displayed range"):T("Enter a page number in the displayed range"));
    }
    view->take_focus();
}
bool WordWindow::pdf_export_range(unsigned &first,unsigned &last) {
    if(!view->reflow()) return false;
    const unsigned pages=view->layout.pages;
    first=0; last=pages-1;
    if(pages==1) return true;
    Fl_Window dialog(380,184,T("PDF pages"));
    char prompt[128];
    snprintf(prompt,sizeof(prompt),T("Export pages from 1 to %u"),pages);
    Fl_Box instructions(20,16,340,24,prompt);
    instructions.align(FL_ALIGN_LEFT|FL_ALIGN_INSIDE);
    Fl_Value_Input start(20,64,162,28,T("First page")),end(198,64,162,28,T("Last page"));
    number(start,1,1,pages); number(end,pages,1,pages);
    Fl_Button cancel(150,132,96,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button export_button(256,132,104,30,T("Export"));
    bool accepted=false;
    export_button.callback(accept_dialog,&accepted);
    dialog.end();
    for(;;) {
        accepted=false;
        wait_dialog(dialog);
        if(!accepted) { view->take_focus(); return false; }
        if(valid_number(start,1,pages)&&valid_number(end,start.value(),pages)&&
            floor(start.value())==start.value()&&floor(end.value())==end.value()) {
            first=unsigned(start.value())-1;
            last=unsigned(end.value())-1;
            view->take_focus(); return true;
        }
        fl_alert("%s",T("Enter an ordered range of whole page numbers"));
    }
}
void WordWindow::properties_dialog() {
    Fl_Window dialog(444,204,T("Document properties"));
    Fl_Input title(20,40,404,28,T("Document title")); field(title);
    title.value(editor.doc.title.c_str()); title.maximum_size(4096);
    Fl_Input author(20,102,404,28,T("Author")); field(author);
    author.value(editor.doc.author.c_str()); author.maximum_size(4096);
    Fl_Button cancel(232,154,90,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button apply(334,154,90,30,T("Apply"));
    bool accepted=false;
    apply.callback(accept_dialog,&accepted);
    dialog.end();
    for(;;) {
        accepted=false;
        wait_dialog(dialog);
        if(!accepted) break;
        Text new_title,new_author;
        if(!new_title.set(title.value())||!new_author.set(author.value())) {
            fl_alert("%s",T("Not enough memory")); continue;
        }
        if(editor.set_properties(new_title,new_author)) { changed(); break; }
        fl_alert("%s",T(editor.error.c_str()));
    }
    view->take_focus();
}
void WordWindow::symbol_dialog() {
    const char *const symbols[]={
        "©","®","™","§","¶","°",
        "±","×","÷","≠","≤","≥",
        "∞","√","π","€","£","¥",
        "—","…","✓","→","←","•"
    };
    Fl_Window dialog(332,252,T("Insert symbol"));
    const char *chosen=nullptr;
    for(unsigned i=0;i<sizeof(symbols)/sizeof(symbols[0]);++i) {
        Fl_Button *button=new Fl_Button(20+(i%6)*49,20+(i/6)*44,46,38,symbols[i]);
        button->labelsize(18);
        button->callback([](Fl_Widget *widget,void *context) {
            *static_cast<const char **>(context)=widget->label();
            widget->window()->hide();
        },&chosen);
    }
    Fl_Button cancel(222,202,90,30,T("Cancel")); cancel.callback(close_dialog);
    dialog.end();
    wait_dialog(dialog);
    if(chosen) {
        if(editor.insert_utf8(chosen,strlen(chosen))) changed();
        else message(editor.error.c_str());
    }
    view->take_focus();
}
void WordWindow::table_dialog(const Embedded *existing) {
    const size_t offset=existing?existing->offset:SIZE_MAX;
    unsigned rows=existing?existing->height:3,columns=existing?existing->width:3;
    if(!existing) {
        Fl_Window dialog(350,148,T("Insert table"));
        Fl_Value_Input row_field(20,42,144,28,T("Rows")),col_field(186,42,144,28,T("Columns"));
        number(row_field,rows,1,MaxTableRows); number(col_field,columns,1,MaxTableColumns);
        Fl_Button cancel(130,98,94,30,T("Cancel")); cancel.callback(close_dialog);
        Fl_Return_Button apply(236,98,94,30,T("Insert"));
        bool accepted=false; apply.callback(accept_dialog,&accepted); dialog.end();
        for(;;) {
            accepted=false; wait_dialog(dialog); if(!accepted) return;
            if(valid_number(row_field,1,MaxTableRows)&&valid_number(col_field,1,MaxTableColumns)&&
               floor(row_field.value())==row_field.value()&&floor(col_field.value())==col_field.value()) {
                rows=unsigned(row_field.value()); columns=unsigned(col_field.value()); break;
            }
            fl_alert("%s",T("Enter whole numbers within the displayed ranges"));
        }
    }
    TableCells table;
    if(!table.open(rows,columns,existing)) { message(T("Could not read the table cells")); return; }
    TableEditorDialog dialog(table);
    for(;;) {
        dialog.accepted=false; wait_dialog(dialog); if(!dialog.accepted) break;
        Embedded object;
        if(!dialog.read_cells()||!table.encode(object)) {
            fl_alert("%s",T("Could not read the table cells")); continue;
        }
        const uint64_t revision=editor.doc.revision;
        if(existing?editor.update_object(offset,object):editor.insert_object(object)) {
            if(editor.doc.revision!=revision) changed();
            break;
        }
        fl_alert("%s",T(editor.error.c_str()));
    }
    view->take_focus();
}
void WordWindow::insert_image() {
    const char *path=fl_file_chooser(T("Insert PNG image"),"*.{png,PNG}",nullptr,1);
    if(!path) return;
    Embedded image;
    if(!read_image_file(path,image.contents)) { fl_alert("%s",T("Could not read the PNG image")); return; }
    cairo_surface_t *pixels=read_embedded_png(image.contents);
    if(!pixels) { fl_alert("%s",T("Choose a valid PNG image no larger than 2048 × 2048 pixels")); return; }
    image.width=uint16_t(fmax(1,round(cairo_image_surface_get_width(pixels)*.75)));
    image.height=uint16_t(fmax(1,round(cairo_image_surface_get_height(pixels)*.75)));
    cairo_surface_destroy(pixels);
    if(editor.insert_object(image)) changed();
    else fl_alert("%s",T(editor.error.c_str()));
}
void WordWindow::edit_object() {
    const Embedded *selected=selected_object(editor);
    if(!selected) { message(T("Select a table or image first")); return; }
    if(selected->kind==EmbeddedKind::Table) { table_dialog(selected); return; }
    Embedded image=*selected;
    Fl_Window dialog(366,150,T("Image size"));
    Fl_Value_Input width(18,42,156,28,T("Width (mm)")),height(192,42,156,28,T("Height (mm)"));
    number(width,image.width*25.4/72,1,700,.1); number(height,image.height*25.4/72,1,700,.1);
    Fl_Button cancel(145,102,95,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button apply(253,102,95,30,T("Apply"));
    bool accepted=false; apply.callback(accept_dialog,&accepted); dialog.end();
    for(;;) {
        accepted=false; wait_dialog(dialog); if(!accepted) break;
        if(valid_number(width,1,700)&&valid_number(height,1,700)) {
            image.width=uint16_t(round(width.value()*72/25.4)); image.height=uint16_t(round(height.value()*72/25.4));
            if(editor.update_object(image.offset,image)) { changed(); break; }
        }
        fl_alert("%s",T("Enter image dimensions within the displayed ranges"));
    }
    view->take_focus();
}
void WordWindow::outline_dialog() {
    Array<OutlineEntry> headings;
    if(!collect_headings(editor.doc,headings)) { message(T("Not enough memory")); return; }
    if(headings.empty()) { message(T("Apply heading styles to add entries")); return; }
    Fl_Window dialog(520,360,T("Headings"));
    Fl_Hold_Browser list(16,16,488,286); list.format_char(0); list.column_char(0);
    for(size_t i=0;i<headings.size();++i) {
        char row[512]; snprintf(row,sizeof(row),"%*s%s",int(headings[i].level-1)*3,"",headings[i].title.c_str());
        list.add(row);
    }
    list.value(1);
    Fl_Button cancel(288,316,100,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button go(403,316,100,30,T("Go to heading"));
    bool accepted=false; go.callback(accept_dialog,&accepted); dialog.end(); wait_dialog(dialog);
    const int choice=list.value();
    if(accepted&&choice>0&&size_t(choice)<=headings.size()) {
        const size_t offset=headings[choice-1].offset;
        view->reveal_selection(offset,offset);
    }
    view->take_focus();
}
void WordWindow::insert_contents(bool refresh) {
    if(!view->reflow()) return;
    const Document &doc=editor.doc;
    size_t first=doc.paragraph_at(editor.caret),last=first;
    if(refresh) {
        if(!doc.paragraphs[first].style.contents) { message(T("Place the cursor in a table of contents")); return; }
        while(first&&doc.paragraphs[first-1].style.contents) --first;
        while(last<doc.paragraphs.size()&&doc.paragraphs[last].style.contents) ++last;
    }
    const size_t start=doc.paragraphs[first].start;
    const size_t end=last<doc.paragraphs.size()?doc.paragraphs[last].start:doc.chars.size();
    Array<OutlineEntry> headings;
    if(!collect_headings(doc,headings,start,end)) { message(T("Not enough memory")); return; }
    if(headings.empty()) { message(T("Apply heading styles to add entries")); return; }
    for(size_t i=0;i<headings.size();++i)
        headings[i].page=view->layout.lines[view->layout.line_for(headings[i].offset)].page+1;
    const char *title=T("Table of contents");
    for(unsigned pass=0;pass<8;++pass) {
        Array<char> body;
        bool success=append(body,title,strlen(title))&&append(body,"\n",1);
        for(size_t i=0;success&&i<headings.size();++i) {
            const OutlineEntry &heading=headings[i];
            char number[16];
            const int length=snprintf(number,sizeof(number),"\t%u\n",heading.page);
            success=length>0&&size_t(length)<sizeof(number)&&
                append(body,heading.title.c_str(),heading.title.size())&&append(body,number,size_t(length));
        }
        Editor contents;
        if(!success||!contents.insert_utf8(body.data(),body.size())) break;
        for(size_t i=0;i+1<contents.doc.paragraphs.size();++i) {
            ParagraphStyle &style=contents.doc.paragraphs[i].style;
            style.contents=true;
            if(i) style.left_indent=int16_t((headings[i-1].level-1)*18);
        }
        contents.doc.paragraphs[contents.doc.paragraphs.size()-1].style=
            last<doc.paragraphs.size()?doc.paragraphs[last].style:ParagraphStyle{};
        contents.select(0,contents.doc.paragraphs[1].start-1);
        TextStyle title_style=contents.doc.style_at(0);
        title_style.bold=1; title_style.size=16;
        if(!contents.apply_style(title_style,Bold|Size)) break;

        Editor preview;
        Document candidate;
        if(!candidate.clone_from(doc)) break;
        candidate.comments.clear(); candidate.changes.clear(); candidate.track_changes=false;
        if(!preview.replace_document(static_cast<Document &&>(candidate))) break;
        preview.select(start,end);
        if(!preview.paste_document(contents.doc)) break;
        Layout layout;
        if(!layout.build(preview.doc,PageView::measure)) { message(layout.error.c_str()); return; }
        bool stable=true;
        for(size_t i=0;i<headings.size();++i) {
            OutlineEntry &heading=headings[i];
            const size_t offset=heading.offset<start?heading.offset:start+contents.doc.chars.size()+heading.offset-end;
            const unsigned page=layout.lines[layout.line_for(offset)].page+1;
            if(page!=heading.page) { heading.page=page; stable=false; }
        }
        if(!stable) continue;
        const size_t previous_anchor=editor.anchor,previous_caret=editor.caret;
        editor.select(start,end);
        if(editor.paste_document(contents.doc)) changed();
        else { editor.select(previous_anchor,previous_caret); message(editor.error.c_str()); }
        return;
    }
    message(T("Could not generate the table of contents"));
}
void WordWindow::comment_dialog(size_t index) {
    Fl_Window dialog(490,210,T("Comment"));
    Fl_Multiline_Input input(20,34,450,106,T("Comment text")); field(input); input.maximum_size(4096);
    if(index!=SIZE_MAX) input.value(editor.doc.comments[index].body.c_str());
    Fl_Button cancel(256,160,100,30,T("Cancel")); cancel.callback(close_dialog);
    Fl_Return_Button apply(370,160,100,30,T("Apply"));
    bool accepted=false; apply.callback(accept_dialog,&accepted); dialog.end();
    for(;;) {
        accepted=false; wait_dialog(dialog); if(!accepted) break;
        Text body;
        if(body.set(input.value())&&editor.set_comment(index,body)) { changed(); break; }
        fl_alert("%s",T("Enter a valid comment"));
    }
    view->take_focus();
}
void WordWindow::review_dialog(bool edits) {
    const size_t count=edits?editor.doc.changes.size():editor.doc.comments.size();
    if(!count) { message(edits?T("No tracked changes"):T("No comments")); return; }
    Fl_Window dialog(630,edits?452:410,edits?T("Review changes"):T("Comments"));
    Fl_Hold_Browser list(16,16,598,318); list.format_char(0); list.column_char(0);
    for(size_t i=0;i<count;++i) {
        char row[1024];
        if(edits) {
            const TrackedEdit &change=editor.doc.changes[i];
            Text original,current;
            if(const Document *fragment=change.original.get())
                document_text(*fragment,0,fragment->chars.size(),original);
            document_text(editor.doc,change.start,change.end,current);
            snprintf(row,sizeof(row),T("%zu  Original: %.350s   Current: %.350s"),i+1,original.c_str(),current.c_str());
        } else snprintf(row,sizeof(row),"%zu  %.800s",i+1,editor.doc.comments[i].body.c_str());
        for(char *p=row;*p;++p) if(*p=='\n'||*p=='\t') *p=' ';
        list.add(row);
    }
    list.value(1);
    Fl_Button go(16,354,120,30,T("Go to selection")),first(146,354,146,30,edits?T("Accept change"):T("Edit comment"));
    Fl_Button second(302,354,146,30,edits?T("Reject change"):T("Delete comment")),close(512,354,102,30,T("Close"));
    Fl_Button accept_all(146,396,146,30,T("Accept all changes")),reject_all(302,396,146,30,T("Reject all changes"));
    if(!edits) { accept_all.hide(); reject_all.hide(); }
    enum Action { Close,GoTo,First,Second,AcceptAll,RejectAll } action=Close;
    struct Choice { Action &result; Action value; };
    Choice options[]={{action,GoTo},{action,First},{action,Second},{action,AcceptAll},{action,RejectAll}};
    Fl_Button *buttons[]={&go,&first,&second,&accept_all,&reject_all};
    for(unsigned i=0;i<sizeof(buttons)/sizeof(buttons[0]);++i) {
        buttons[i]->callback([](Fl_Widget *widget,void *data) {
            auto &choice=*static_cast<Choice *>(data);
            choice.result=choice.value;
            widget->window()->hide();
        },&options[i]);
    }
    close.callback(close_dialog); dialog.end(); wait_dialog(dialog);
    if(action==AcceptAll||action==RejectAll) {
        if(editor.review_all(action==AcceptAll)) changed();
        else message(editor.error.c_str());
        view->take_focus();
        return;
    }
    const int choice=list.value();
    if(action==Close||choice<=0||size_t(choice)>count) { view->take_focus(); return; }
    const size_t i=size_t(choice)-1;
    if(action==GoTo) {
        const size_t start=edits?editor.doc.changes[i].start:editor.doc.comments[i].start;
        const size_t end=edits?editor.doc.changes[i].end:editor.doc.comments[i].end;
        view->reveal_selection(start,end); view->take_focus(); return;
    }
    if(!edits&&action==First) { comment_dialog(i); return; }
    const bool ok=edits?editor.review_change(i,action==First):editor.erase_comment(i);
    if(ok) changed(); else message(editor.error.c_str());
}
void WordWindow::navigate_change(bool forward) {
    const Array<TrackedEdit> &changes=editor.doc.changes;
    if(changes.empty()) { message(T("No tracked changes")); return; }
    const size_t start=editor.selection_start(),end=editor.selection_end();
    size_t target=forward?0:changes.size()-1;
    for(size_t i=0;i<changes.size();++i) {
        const size_t index=forward?i:changes.size()-1-i;
        const TrackedEdit &change=changes[index];
        if(start==change.start&&end==change.end) continue;
        if(forward?change.start>=end:change.end<=start) { target=index; break; }
    }
    view->reveal_selection(changes[target].start,changes[target].end);
    view->take_focus();
}
void WordWindow::search_dialog(bool replace) {
    if(!search_window_) {
        search_window_=new SearchWindow(530,418,T("Find and replace")); search_window_->begin();
        find_=new SearchInput(90,18,420,28,T("Find:")); find_->maximum_size(2048);
        replacement_=new SearchInput(90,56,420,28,T("Replace:")); replacement_->maximum_size(2048);
        match_case_=new Fl_Check_Button(90,94,128,26,T("Match case"));
        whole_word_=new Fl_Check_Button(228,94,192,26,T("Find whole words only"));
        auto clear_results=[](Fl_Widget *,void *context){ static_cast<WordWindow *>(context)->clear_find_results(); };
        match_case_->callback(clear_results,this); whole_word_->callback(clear_results,this);
        Fl_Button *next=new Fl_Button(20,131,116,30,T("Find next"));
        next->callback([](Fl_Widget *,void *context){ static_cast<WordWindow *>(context)->act(Command::FindNext); },this);
        Fl_Button *all=new Fl_Button(144,131,116,30,T("Find all"));
        all->callback([](Fl_Widget *,void *context){ static_cast<WordWindow *>(context)->find_all(); },this);
        replace_one_button_=new Fl_Button(269,131,116,30,T("Replace"));
        replace_one_button_->callback([](Fl_Widget *,void *context){ static_cast<WordWindow *>(context)->act(Command::ReplaceOne); },this);
        replace_all_button_=new Fl_Button(394,131,116,30,T("Replace all"));
        replace_all_button_->callback([](Fl_Widget *,void *context){ static_cast<WordWindow *>(context)->act(Command::ReplaceAll); },this);
        find_results_=new Fl_Hold_Browser(20,176,490,194);
        find_results_->format_char(0); find_results_->column_char(0);
        find_results_->when(FL_WHEN_CHANGED|FL_WHEN_RELEASE_ALWAYS);
        find_results_->callback([](Fl_Widget *,void *context){ static_cast<WordWindow *>(context)->select_find_result(); },this);
        find_summary_=new Fl_Box(20,376,382,28); find_summary_->align(FL_ALIGN_LEFT|FL_ALIGN_INSIDE|FL_ALIGN_CLIP);
        Fl_Button *close=new Fl_Button(418,376,92,28,T("Close"));
        close->callback([](Fl_Widget *widget,void *context){
            auto *owner=static_cast<WordWindow *>(context); widget->window()->hide();
            if(owner->view) owner->view->take_focus();
        },this);
        find_->when(FL_WHEN_CHANGED|FL_WHEN_ENTER_KEY_ALWAYS);
        find_->callback([](Fl_Widget *,void *context){
            auto *owner=static_cast<WordWindow *>(context);
            if(Fl::event()==FL_KEYDOWN&&(Fl::event_key()==FL_Enter||Fl::event_key()==FL_KP_Enter)) owner->find_next();
            else owner->clear_find_results();
        },this);
        search_window_->end(); reliefos_fltk::style(search_window_); search_window_->set_non_modal();
        search_window_->callback([](Fl_Widget *widget,void *context){
            auto *owner=static_cast<WordWindow *>(context); widget->hide();
            if(owner->view) owner->view->take_focus();
        },this);
    }
    search_window_->label(replace?T("Find and replace"):T("Find"));
    Fl_Widget *replace_controls[]={replacement_,replace_one_button_,replace_all_button_};
    for(Fl_Widget *widget:replace_controls) {
        if(replace) widget->show();
        else widget->hide();
    }
    search_window_->position(x()+w()-search_window_->w()-20,y()+115); search_window_->show();
    find_->take_focus();
#if FL_API_VERSION >= 10400
    find_->insert_position(0,find_->size());
#else
    find_->position(0,find_->size());
#endif
}
void WordWindow::find_next() {
    if(!find_||!*find_->value()) { search_dialog(false); message(T("Enter search text")); return; }
    size_t a=0,b=0; bool found=editor.find(find_->value(),match_case_->value(),editor.selection_end(),a,b,whole_word_->value());
    if(!found) found=editor.find(find_->value(),match_case_->value(),0,a,b,whole_word_->value());
    if(!found) { message(T("Text not found")); return; }
    view->reveal_selection(a,b); message(T("Match selected"));
}
void WordWindow::clear_find_results() {
    if(!find_results_) return;
    matches_revision_=0;
    matches_.clear(); find_results_->clear(); find_summary_->copy_label("");
}
void WordWindow::find_all() {
    if(busy_) return;
    clear_find_results();
    if(!*find_->value()) { find_summary_->copy_label(T("Enter search text")); return; }
    constexpr size_t DisplayLimit=1000;
    size_t total=0;
    if(!editor.find_all(find_->value(),match_case_->value(),whole_word_->value(),DisplayLimit,matches_,total)) {
        find_summary_->copy_label(T(editor.error.c_str()));
        return;
    }
    matches_revision_=editor.doc.revision;
    const Document &doc=editor.doc;
    for(size_t i=0;i<matches_.size();++i) {
        const SearchMatch &match=matches_[i];
        const size_t p=doc.paragraph_at(match.start),begin=doc.paragraphs[p].start;
        const size_t left=match.start-begin>16?match.start-16:begin;
        const size_t right=doc.chars.size()-match.start>48?match.start+48:doc.chars.size();
        char row[448];
        int prefix=snprintf(row,sizeof(row),T("Paragraph %zu, character %zu  ·  "),p+1,match.start-begin+1);
        if(prefix<0||size_t(prefix)>sizeof(row)-4*(16+48)-16) prefix=0;
        size_t used=size_t(prefix);
        if(left>begin) { memcpy(row+used,"…",3); used+=3; }
        for(size_t j=left;j<right;++j) {
            if(j==match.start) row[used++]='[';
            const uint32_t cp=doc.chars[j].codepoint;
            used+=encode_utf8(cp<0x20||(cp>=0x7f&&cp<=0x9f)?' ':cp,row+used);
            if(j+1==match.end) row[used++]=']';
        }
        if(right<doc.chars.size()) { memcpy(row+used,"…",3); used+=3; }
        if(match.end>right) row[used++]=']';
        row[used]='\0'; find_results_->add(row);
    }
    char summary[192];
    if(total==0) find_summary_->copy_label(T("Text not found"));
    else if(total>matches_.size()) {
        snprintf(summary,sizeof(summary),T("Showing the first %zu of %zu matches"),matches_.size(),total);
        find_summary_->copy_label(summary);
    } else {
        snprintf(summary,sizeof(summary),T("Matches found: %zu"),total);
        find_summary_->copy_label(summary);
    }
}
void WordWindow::select_find_result() {
    if(busy_||matches_revision_!=editor.doc.revision) return;
    const int row=find_results_->value();
    if(row<=0||size_t(row)>matches_.size()) return;
    const SearchMatch &match=matches_[row-1];
    view->reveal_selection(match.start,match.end); message(T("Match selected"));
    if(Fl::event()==FL_RELEASE&&Fl::event_clicks()) {
        search_window_->hide(); view->take_focus();
    }
}
void WordWindow::replace_one() {
    if(!find_||!*find_->value()) { message(T("Enter search text")); return; }
    size_t a=0,b=0;
    bool exact=editor.find(find_->value(),match_case_->value(),editor.selection_start(),a,b,whole_word_->value())&&a==editor.selection_start()&&b==editor.selection_end();
    if(exact) {
        if(!editor.insert_utf8(replacement_->value(),strlen(replacement_->value()))) { message(editor.error.c_str()); return; }
        changed();
    }
    find_next();
    if(search_window_&&search_window_->shown()) find_->take_focus();
}
void WordWindow::replace_all() {
    if(!find_||!*find_->value()) { message(T("Enter search text")); return; }
    unsigned count=0;
    if(!editor.replace_all(find_->value(),replacement_->value(),match_case_->value(),count,whole_word_->value())) { message(editor.error.c_str()); return; }
    changed(); char text[128]; snprintf(text,sizeof(text),T("Replaced %u matches"),count); message(text);
    if(search_window_&&search_window_->shown()) find_->take_focus();
}
}
