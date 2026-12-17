#ifndef RELIEFWORD_MODEL_H
#define RELIEFWORD_MODEL_H
#include "storage.h"
namespace rw {
constexpr size_t MaxChars=500000, MaxParagraphs=50000, MaxStyles=512;
constexpr size_t MaxEmbedded=128, MaxComments=1024, MaxTrackedChanges=2048;
constexpr size_t MaxTrackedBytes=13u*1024u*1024u;
constexpr unsigned MaxTableRows=20, MaxTableColumns=8;
constexpr uint32_t ObjectMarker=0xfffc;
using Progress=bool (*)(void *,unsigned,unsigned);
enum class FontFamily:uint8_t { Sans,Serif,Mono };
enum class Alignment:uint8_t { Left,Center,Right,Justify };
enum class ListKind:uint8_t { Plain,Bullet,Number };
enum class CaseChange { Lowercase,Uppercase,CapitalizeWords,Toggle,Cycle };
struct TextStyle {
    uint32_t foreground=0x202020,background=0xffff80;
    uint16_t size=12;
    FontFamily family=FontFamily::Serif;
    uint8_t bold=0,italic=0,underline=0,strike=0,highlight=0;
    bool operator==(const TextStyle &other) const;
};
enum StyleMask:unsigned { Size=1,Family=2,Bold=4,Italic=8,Underline=16,Strike=32,Foreground=64,Highlight=128,AllStyle=255 };
struct ParagraphStyle {
    Alignment alignment=Alignment::Left;
    ListKind list=ListKind::Plain;
    int16_t left_indent=0,right_indent=0,first_indent=0;
    uint16_t before=0,after=6,line_spacing=120;
    uint8_t heading=0;
    bool contents=false;
    bool operator==(const ParagraphStyle &other) const;
};
enum ParagraphMask:unsigned { ParaAlignment=1,ParaList=2,ParaIndent=4,ParaSpacing=8,ParaHeading=16,AllParagraph=31 };
struct PageSettings {
    uint16_t width=595,height=842,left=54,right=54,top=54,bottom=54;
    bool page_numbers=true;
    Text header,footer;
};
struct Glyph { uint32_t codepoint=0; uint16_t style=0; };
struct Paragraph { size_t start=0; ParagraphStyle style; };
enum class EmbeddedKind:uint8_t { Image,Table };
struct Embedded {
    size_t offset=0;
    EmbeddedKind kind=EmbeddedKind::Image;
    uint16_t width=0,height=0; // image dimensions in points, or columns and rows for tables
    Text contents; // PNG bytes, or row-major cells separated by U+001F
    bool cell(size_t row,size_t column,Text &text) const;
};
enum class TableAxis { Row, Column };
class TableCells {
    unsigned rows_=0, columns_=0;
    Array<Text> cells_;
public:
    unsigned rows() const { return rows_; }
    unsigned columns() const { return columns_; }
    bool open(unsigned rows,unsigned columns,const Embedded *source=nullptr);
    const Text &at(unsigned row,unsigned column) const { return cells_[row*columns_+column]; }
    bool set(unsigned row,unsigned column,const char *value,size_t length);
    bool change(TableAxis axis,unsigned index,bool insert);
    bool paste(unsigned row,unsigned column,const char *value,size_t length);
    bool copy(Text &output) const;
    bool encode(Embedded &object) const;
};
struct ReviewComment { size_t start=0,end=0; Text body; };
bool png_dimensions(const Text &bytes,unsigned &width,unsigned &height);
struct Document;
class ReviewFragment {
    struct Shared;
    Shared *data_=nullptr;
    void release();
public:
    ReviewFragment()=default;
    ReviewFragment(const ReviewFragment &other);
    ReviewFragment(ReviewFragment &&other) noexcept;
    ~ReviewFragment();
    ReviewFragment &operator=(const ReviewFragment &other);
    ReviewFragment &operator=(ReviewFragment &&other) noexcept;
    bool set(Document &&document);
    const Document *get() const;
    size_t size() const;
};
struct TrackedEdit { size_t start=0,end=0; ReviewFragment original; };
struct Document {
    Array<Glyph> chars;
    Array<TextStyle> styles;
    Array<Paragraph> paragraphs;
    Array<Embedded> embedded;
    Array<ReviewComment> comments;
    Array<TrackedEdit> changes;
    bool track_changes=false;
    PageSettings page;
    Text title,author;
    uint64_t revision=1;
    bool init();
    bool clone_from(const Document &other);
    bool validate(Text &error) const;
    size_t paragraph_at(size_t offset) const;
    size_t paragraph_boundary(size_t offset,bool forward) const;
    const Embedded *object_at(size_t offset) const;
    const TextStyle &style_at(size_t offset) const;
};
bool valid_scalar(uint32_t cp);
bool valid_utf8(const char *text,size_t length);
bool decode_utf8(const char *text,size_t length,Array<uint32_t> &output,Text &error);
unsigned encode_utf8(uint32_t cp,char output[4]);
bool document_text(const Document &doc,size_t start,size_t end,Text &output);
size_t previous_cluster(const Document &doc,size_t offset);
size_t next_cluster(const Document &doc,size_t offset);
struct Statistics { size_t characters=0,nonspace=0,words=0,paragraphs=0; };
Statistics statistics(const Document &doc,size_t start=0,size_t end=SIZE_MAX);
struct SearchMatch { size_t start=0,end=0; };
class Editor {
    struct History;
    History *history_=nullptr;
    uint64_t revision_high_water_=1;
    bool apply_format(const TextStyle *text,unsigned text_mask,
                      const ParagraphStyle *paragraph,unsigned paragraph_mask);
    bool insert_text(const char *text,size_t length,const Embedded *object,size_t reject=SIZE_MAX);
    bool paste_fragment(const Document &fragment,size_t reject);
public:
    Document doc;
    Text error;
    size_t anchor=0,caret=0;
    TextStyle typing_style;
    Editor();
    ~Editor();
    Editor(const Editor &)=delete;
    Editor &operator=(const Editor &)=delete;
    size_t selection_start() const { return anchor<caret?anchor:caret; }
    size_t selection_end() const { return anchor>caret?anchor:caret; }
    void select(size_t start,size_t end);
    bool insert_utf8(const char *text,size_t length);
    bool insert_object(const Embedded &object);
    bool update_object(size_t offset,const Embedded &object);
    bool set_comment(size_t index,const Text &body);
    bool erase_comment(size_t index);
    bool set_tracking(bool enabled);
    bool review_change(size_t index,bool accept);
    bool review_all(bool accept);
    bool erase(bool backward);
    bool apply_style(const TextStyle &style,unsigned mask=AllStyle);
    bool apply_paragraph(const ParagraphStyle &style,unsigned mask=AllParagraph);
    bool apply_format(const TextStyle &text,const ParagraphStyle &paragraph);
    bool apply_heading(const TextStyle &text,uint8_t heading);
    bool set_page(const PageSettings &page);
    bool set_properties(const Text &title,const Text &author);
    bool change_case(CaseChange mode);
    bool copy_selection(Document &output);
    bool paste_document(const Document &fragment);
    bool find(const char *query,bool match_case,size_t from,size_t &start,size_t &end,bool whole_word=false) const;
    bool find_all(const char *query,bool match_case,bool whole_word,size_t limit,
                  Array<SearchMatch> &matches,size_t &total);
    bool replace_all(const char *query,const char *replacement,bool match_case,unsigned &count,bool whole_word=false);
    bool undo(); bool redo();
    bool can_undo() const; bool can_redo() const;
    bool replace_document(Document &&replacement);
    void reset_history();
};
}
#endif
