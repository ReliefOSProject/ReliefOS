#include "window.h"
#include "view.h"
#include "pdf.h"
#include "print.h"
#include "../fltk_support.h"
#include <FL/Fl_Progress.H>
#include <atomic>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
namespace rw {
namespace {
void remove_copy(Text &path,int &descriptor) {
    if(!path.empty()&&descriptor>=0) {
        unlink(path.c_str()); char lock[4096];
        int n=snprintf(lock,sizeof(lock),"%s.lock",path.c_str()); if(n>0&&n<int(sizeof(lock))) unlink(lock);
    }
    unlock_recovery_path(descriptor); path.clear();
}
bool release_unlocked_reservation(Text &path) {
    if(path.empty()) return true;
    if(unlink(path.c_str())<0&&errno!=ENOENT) return false;
    path.clear(); return true;
}
bool same_file_identity(const FileStamp &a,const FileStamp &b) {
    return a.exists&&b.exists&&a.device==b.device&&a.inode==b.inode;
}
FileFormat path_format(const char *path) {
    const char *extension=strrchr(path,'.');
    if(extension&&!strcasecmp(extension,".docx")) return FileFormat::Docx;
    if(extension&&!strcasecmp(extension,".txt")) return FileFormat::Text;
    if(extension&&(!strcasecmp(extension,".html")||!strcasecmp(extension,".htm"))) return FileFormat::Html;
    return FileFormat::Native;
}

struct PdfExport {
    const Text &path;
    const Document &doc;
    const Layout &layout;
    const FileStamp &expected;
    unsigned first, last;
    std::atomic<unsigned> pages_written{0};
    std::atomic<bool> cancelled{false}, finished{false};
    Text error{};
    bool ok=false;
};
bool report_pdf_progress(void *data,unsigned current,unsigned) {
    auto &job=*static_cast<PdfExport *>(data);
    job.pages_written.store(current,std::memory_order_relaxed);
    return !job.cancelled.load(std::memory_order_relaxed);
}
void *run_pdf_export(void *data) {
    auto &job=*static_cast<PdfExport *>(data);
    job.ok=save_pdf(job.path.c_str(),job.doc,job.layout,job.first,job.last,job.error,&job.expected,
                    report_pdf_progress,&job);
    job.finished.store(true,std::memory_order_release);
    return nullptr;
}
bool export_pdf_with_progress(const Text &path,const Document &doc,const Layout &layout,unsigned first,unsigned last,
                              const FileStamp &expected,Text &error,bool &cancelled) {
    PdfExport job{path,doc,layout,expected,first,last};
    Fl_Window dialog(380,116,T("Exporting PDF"));
    Fl_Progress bar(20,20,340,24);
    bar.minimum(0); bar.maximum(last-first+1);
    Fl_Button cancel(256,66,104,30,T("Cancel"));
    auto cancel_job=[](Fl_Widget *,void *data){
        static_cast<PdfExport *>(data)->cancelled.store(true,std::memory_order_relaxed);
    };
    cancel.callback(cancel_job,&job); dialog.callback(cancel_job,&job);
    dialog.end(); reliefos_fltk::style(&dialog); dialog.set_modal();
    int X,Y,W,H; Fl::screen_work_area(X,Y,W,H);
    dialog.position(X+(W-dialog.w())/2,Y+(H-dialog.h())/2); dialog.show();
    pthread_t worker;
    if(pthread_create(&worker,nullptr,run_pdf_export,&job)) {
        dialog.hide(); error.set(T("Could not start PDF export")); return false;
    }
    while(!job.finished.load(std::memory_order_acquire)) {
        bar.value(job.pages_written.load(std::memory_order_relaxed));
        Fl::wait(.05);
    }
    pthread_join(worker,nullptr);
    dialog.hide();
    cancelled=!job.ok&&job.cancelled.load(std::memory_order_relaxed);
    error=job.error;
    return job.ok;
}
}
bool WordWindow::confirm_discard() {
    if(editor.doc.revision==saved_revision_) return true;
    int choice=fl_choice("%s",T("Cancel"),T("Discard"),T("Save"),T("Save changes before continuing?"));
    return choice==1||(choice==2&&save(false));
}
bool WordWindow::choose_path(Text &output,bool saving,FileFormat format) {
    const char *filter=saving?"*.{rword,docx}":"*.{rword,docx,txt,html,htm}",*suffix=".rword";
    switch(format) {
    case FileFormat::Native: break;
    case FileFormat::Docx: filter="*.docx"; suffix=".docx"; break;
    case FileFormat::Text: filter="*.txt"; suffix=".txt"; break;
    case FileFormat::Html: filter="*.{html,htm}"; suffix=".html"; break;
    case FileFormat::Pdf: filter="*.pdf"; suffix=".pdf"; break;
    }
    Text suggested;
    const char *initial=path_.empty()?nullptr:path_.c_str();
    const char *title=saving?T("Save document"):T("Open document");
    if(format==FileFormat::Pdf) {
        title=T("Save PDF");
        const Text &source=path_.empty()?import_path_:path_;
        if(!source.empty()) {
            const char *slash=strrchr(source.c_str(),'/');
            const char *base=slash?slash+1:source.c_str(),*dot=strrchr(base,'.');
            size_t stem=dot&&dot!=base?size_t(dot-source.c_str()):source.size();
            char candidate[4096];
            if(stem+sizeof(".pdf")<=sizeof(candidate)) {
                memcpy(candidate,source.c_str(),stem);
                memcpy(candidate+stem,".pdf",sizeof(".pdf"));
                if(suggested.set(candidate)) initial=suggested.c_str();
            }
        }
    }
    const char *selected=fl_file_chooser(title,filter,initial,saving?0:1);
    if(!selected||!*selected) return false;
    Text path; if(!path.set(selected)) { message(T("Not enough memory")); return false; }
    if(saving) {
        const char *extension=strrchr(path.c_str(),'.');
        bool matches=extension&&!strcasecmp(extension,suffix);
        if(format==FileFormat::Native&&extension&&!strcasecmp(extension,".docx")) matches=true;
        if(format==FileFormat::Html&&extension&&!strcasecmp(extension,".htm")) matches=true;
        if(!matches) {
            char extended[4096]; int n=snprintf(extended,sizeof(extended),"%s%s",path.c_str(),suffix);
            if(n<0||n>=int(sizeof(extended))||!path.set(extended)) { message(T("File path is too long")); return false; }
        }
    }
    output=path; return true;
}
void WordWindow::discard_recovery() {
    if(recovery_descriptor_>=0) remove_copy(recovery_path_,recovery_descriptor_);
    else release_unlocked_reservation(recovery_path_);
    remove_copy(recovered_from_,recovered_descriptor_); recovery_revision_=0;
}
bool WordWindow::save(bool as_new) {
    Text target=path_,error;
    if((as_new||target.empty())&&!choose_path(target,true,FileFormat::Native)) return false;
    FileStamp expected;
    if(target==path_&&!as_new) expected=stamp_;
    else {
        if(!file_stamp(target.c_str(),expected,error)) { fl_alert("%s",T(error.c_str())); return false; }
        if(expected.exists&&fl_choice(T("Replace the existing file?\n%s"),T("Cancel"),T("Replace"),nullptr,target.c_str())!=1) return false;
    }
    FileFormat output_format=path_format(target.c_str());
    if (output_format == FileFormat::Docx &&
        fl_choice("%s", T("Cancel"), T("Save"), nullptr,
                  T("Saving as DOCX preserves supported text, paragraphs, tables and PNG images. Complex layout and fields may be simplified or lost. Continue saving?")) != 1)
        return false;
    busy_=true; cursor(FL_CURSOR_WAIT); message(T("Saving document...")); Fl::flush();
    bool ok=save_document(target.c_str(),editor.doc,output_format,error,&expected);
    busy_=false; cursor(FL_CURSOR_DEFAULT);
    if(!ok) {
        FileStamp current; Text check;
        if(file_stamp(target.c_str(),current,check)&&!same_stamp(current,expected)) {
            int choice=fl_choice("%s",T("Cancel"),T("Save a copy..."),T("Replace"),T("The file changed outside ReliefWord. Save a copy or explicitly replace it."));
            if(choice==1) return save(true);
            if(choice==2) { busy_=true; cursor(FL_CURSOR_WAIT); ok=save_document(target.c_str(),editor.doc,output_format,error,&current); busy_=false; cursor(FL_CURSOR_DEFAULT); }
        }
    }
    if(!ok) { fl_alert("%s",T(error.c_str())); message(T("Document was not saved")); return false; }
    path_=target;
    if(!file_stamp(target.c_str(),stamp_,error)) { fl_alert("%s",T(error.c_str())); return false; }
    saved_revision_=editor.doc.revision; discard_recovery(); selected(); message(T("Document saved")); view->take_focus(); return true;
}
void WordWindow::open_file(const char *path,FileFormat format) {
    Text error,warning,candidate_path,candidate_import_path; FileStamp before,after;
    if(format==FileFormat::Native||format==FileFormat::Docx) {
        if(!candidate_path.set(path)) { error.set("Not enough memory to retain the opened file path"); fl_alert("%s",T(error.c_str())); return; }
    } else if(!candidate_import_path.set(path)) {
        error.set("Not enough memory to retain the import source path"); fl_alert("%s",T(error.c_str())); return;
    }
    if(!file_stamp(path,before,error)) { fl_alert("%s",T(error.c_str())); return; }
    Document replacement; busy_=true; cursor(FL_CURSOR_WAIT); message(T("Opening document...")); Fl::flush();
    bool ok=load_document(path,format,replacement,error,&warning);
    if(ok) ok=file_stamp(path,after,error);
    if(ok&&!same_stamp(before,after)) { error.set("The file changed while it was being opened"); ok=false; }
    busy_=false; cursor(FL_CURSOR_DEFAULT);
    if(!ok) { fl_alert("%s",T(error.c_str())); message(T("Could not open the document")); return; }
    if(!warning.empty()&&fl_choice("%s",T("Cancel"),T("Import"),nullptr,T(warning.c_str()))!=1) return;
    if(!editor.replace_document(static_cast<Document &&>(replacement))) { fl_alert("%s",T(editor.error.c_str())); return; }
    discard_recovery(); statistics_revision_=0;
    if(format==FileFormat::Native||format==FileFormat::Docx) {
        path_=static_cast<Text &&>(candidate_path); stamp_=after; saved_revision_=editor.doc.revision;
        import_path_.clear(); import_stamp_={};
    } else {
        path_.clear(); stamp_={}; saved_revision_=0;
        import_path_=static_cast<Text &&>(candidate_import_path); import_stamp_=after;
    }
    view->reflow(true); changed();
    if(format==FileFormat::Docx&&view->layout.error.empty()) message(T("DOCX opened; some Office features may not be preserved"));
    else if(format!=FileFormat::Native&&view->layout.error.empty()) message(T("Imported — save as .rword to keep formatting"));
}
void WordWindow::load_initial(const char *path) {
    if(path&&*path&&confirm_discard()) open_file(path,path_format(path));
}
void WordWindow::export_file(FileFormat format) {
    if(format==FileFormat::Text&&fl_choice("%s",T("Cancel"),T("Export"),nullptr,T("TXT keeps text only. Character formatting, paragraph layout and page settings are not saved. Your original document remains open."))!=1) return;
    unsigned first=0,last=0;
    if(format==FileFormat::Pdf&&!pdf_export_range(first,last)) return;
    Text target,error; if(!choose_path(target,true,format)) return;
    FileStamp expected; if(!file_stamp(target.c_str(),expected,error)) { fl_alert("%s",T(error.c_str())); return; }
    if(!import_path_.empty()&&(target==import_path_||same_file_identity(expected,import_stamp_))) {
        fl_alert("%s",T("Exporting over the imported source could discard content ReliefWord did not preserve"));
        message(T("Choose a different export file")); return;
    }
    if(!path_.empty()&&(target==path_||same_file_identity(expected,stamp_))) {
        fl_alert("%s",T("Choose a different export file")); return;
    }
    if(expected.exists&&fl_choice(T("Replace the existing file?\n%s"),T("Cancel"),T("Replace"),nullptr,target.c_str())!=1) return;
    busy_=true; cursor(FL_CURSOR_WAIT); message(T("Exporting document...")); Fl::flush();
    bool cancelled=false;
    bool ok=format==FileFormat::Pdf?export_pdf_with_progress(target,editor.doc,view->layout,first,last,expected,error,cancelled)
                                   :save_document(target.c_str(),editor.doc,format,error,&expected);
    busy_=false; cursor(FL_CURSOR_DEFAULT);
    if(!ok&&!cancelled) fl_alert("%s",T(error.c_str()));
    message(ok?T("Document exported; original remains open"):cancelled?T("Operation cancelled"):T("Could not export the document"));
    view->take_focus();
}
void WordWindow::print_document() {
    if(!view->reflow()) {
        fl_alert("%s",T(view->layout.error.c_str()));
        return;
    }
    PrintDocument document(editor.doc,view->layout,PageView::measure);
    office_print::Choices choices;
    choices.initial_paper=document.initial_paper();
    const Text &filename=path_.empty()?import_path_:path_;
    const char *base=strrchr(filename.c_str(),'/');
    const char *title=!editor.doc.title.empty()?editor.doc.title.c_str():
        filename.empty()?T("Untitled"):base?base+1:filename.c_str();
    busy_=true;
    office_print::show_dialog(this,title,document,choices);
    busy_=false;
    view->take_focus();
}
void WordWindow::recovery_tick(void *context) {
    WordWindow *window=static_cast<WordWindow *>(context);
    if(!window->busy_&&window->shown()&&window->editor.doc.revision!=window->saved_revision_&&window->editor.doc.revision!=window->recovery_revision_) {
        Text error; bool ok=true;
        if(window->recovery_descriptor_<0) {
            ok=release_unlocked_reservation(window->recovery_path_);
        }
        if(ok&&window->recovery_path_.empty()) {
            ok=reserve_recovery_path(window->recovery_path_,error);
            if(ok&&!lock_recovery_path(window->recovery_path_.c_str(),window->recovery_descriptor_,error)) {
                release_unlocked_reservation(window->recovery_path_); ok=false;
            }
        }
        if(ok&&window->recovery_descriptor_>=0&&!window->recovery_path_.empty()) {
            window->busy_=true; ok=save_document(window->recovery_path_.c_str(),window->editor.doc,FileFormat::Native,error); window->busy_=false;
        } else ok=false;
        if(ok) { window->recovery_revision_=window->editor.doc.revision; window->message(T("Recovery copy saved")); }
        else window->message(T("Could not save the recovery copy"));
    }
    Fl::repeat_timeout(60,recovery_tick,window);
}
void WordWindow::offer_recovery() {
    Text directory,error; if(!recovery_directory(directory,error)) return;
    DIR *dir=opendir(directory.c_str()); if(!dir) return;
    Text candidate; int descriptor=-1;
    for(struct dirent *entry;(entry=readdir(dir));) {
        const char *extension=strrchr(entry->d_name,'.'); if(!extension||strcmp(extension,".rword")) continue;
        char path[4096]; int n=snprintf(path,sizeof(path),"%s/%s",directory.c_str(),entry->d_name); if(n<=0||n>=int(sizeof(path))) continue;
        struct stat info{}; if(lstat(path,&info)<0||!S_ISREG(info.st_mode)||!info.st_size||info.st_uid!=getuid()) continue;
        if(lock_recovery_path(path,descriptor,error)) { if(!candidate.set(path)) unlock_recovery_path(descriptor); else break; }
    }
    closedir(dir); if(candidate.empty()) return;
    int choice=fl_choice("%s",T("Later"),T("Discard"),T("Recover"),T("An unsaved ReliefWord recovery copy is available. Recover it into a new document?"));
    if(choice==0) { unlock_recovery_path(descriptor); return; }
    if(choice==1) { remove_copy(candidate,descriptor); return; }
    Document recovered;
    if(!load_document(candidate.c_str(),FileFormat::Native,recovered,error)||!editor.replace_document(static_cast<Document &&>(recovered))) {
        unlock_recovery_path(descriptor); fl_alert("%s",T(error.empty()?editor.error.c_str():error.c_str())); return;
    }
    recovered_from_=candidate; recovered_descriptor_=descriptor; path_.clear(); stamp_={}; import_path_.clear(); import_stamp_={}; saved_revision_=0; statistics_revision_=0;
    view->reflow(true); changed(); message(T("Recovered — save this document to a new file"));
}
}
