#ifndef RELIEFEXCEL_MODEL_H
#define RELIEFEXCEL_MODEL_H
#include "storage.h"
namespace rx {
constexpr int MaxRows = 1048576, MaxCols = 16384, MaxSheets = 16;
constexpr int LegacyMaxRows = 10000, LegacyMaxCols = 256;
constexpr size_t MaxCells = 500000, MaxTextBytes = 32768;
constexpr size_t MaxConditionalRules = 64, MaxConditionTextBytes = 256;
constexpr uint64_t MaxDenseRange = uint64_t(LegacyMaxRows) * LegacyMaxCols;
constexpr size_t MaxCharts = 64, MaxChartTitleBytes = 256;
constexpr size_t MaxValidationRules = 64, MaxValidationOptions = 64, MaxValidationOptionBytes = 256;
using Progress = bool (*)(void *, unsigned, unsigned);
struct Range {
    int r1 = 0, c1 = 0, r2 = 0, c2 = 0;
    bool valid() const { return r1 >= 0 && c1 >= 0 && r2 >= r1 && c2 >= c1 && r2 < MaxRows && c2 < MaxCols; }
    bool contains(int row, int col) const { return row >= r1 && row <= r2 && col >= c1 && col <= c2; }
    uint64_t area() const { return uint64_t(r2 - r1 + 1) * uint64_t(c2 - c1 + 1); }
    bool operator==(const Range &other) const {
        return r1 == other.r1 && c1 == other.c1 && r2 == other.r2 && c2 == other.c2;
    }
};
inline uint64_t coordinate_key(int row, int column) { return uint64_t(row) * MaxCols + column; }
enum class NumberFormat : uint8_t { General, Number, Percent, Currency, Date, Time };
enum class Alignment : uint8_t { Auto, Left, Center, Right };
struct Style {
    uint32_t foreground = 0x202520, background = 0xffffff;
    uint16_t size = 14;
    uint8_t bold = 0, italic = 0, wrap = 0, borders = 0;
    Alignment alignment = Alignment::Auto;
    NumberFormat format = NumberFormat::General;
    bool operator==(const Style &other) const;
};
enum class ValueKind : uint8_t { Empty, Number, Text, Boolean, Error };
struct Value {
    ValueKind kind = ValueKind::Empty;
    double number = 0;
    Text text;
    static Value numeric(double number);
    static Value boolean(bool value);
    static Value string(const char *text);
    static Value failure(const char *error);
};
struct Cell {
    int row = 0, col = 0;
    Text input;
    Style style;
    bool literal = false;
    Value result;
    uint64_t calculated = 0;
    uint8_t evaluating = 0;
};
enum class Condition : uint8_t { Greater, Less, Equal, NotEqual, Between, TextContains, Blank, NotBlank, Error };
struct ConditionalRule {
    Range range;
    Condition condition = Condition::Greater;
    double number = 0, upper = 0;
    Text text;
    uint32_t fill = 0xffc7ce;
    bool valid() const;
    bool matches(const Value &value) const;
    bool operator==(const ConditionalRule &other) const;
};
enum class ChartKind : uint8_t { Column, Bar, Line, Pie };
struct ChartDefinition {
    Range source;
    ChartKind kind = ChartKind::Column;
    bool headings = false, labels = false;
    Text title;
    bool valid() const;
    bool operator==(const ChartDefinition &other) const;
};
struct ValidationRule {
    Range range;
    Text options; // one accepted value per line
    bool valid() const;
    bool accepts(const char *input, bool literal) const;
    bool operator==(const ValidationRule &other) const { return range == other.range && options == other.options; }
};
struct FilterTerm { int column = 0; Text query; uint8_t operation = 0; }; // contains, equal, >, <, nonempty
enum class PivotOperation : uint8_t { Sum, Count, Average, Minimum, Maximum };
struct PivotDefinition {
    uint32_t source_sheet = 0;
    Range source, output;
    int row_field = 0, column_field = -1, value_field = 0;
    PivotOperation operation = PivotOperation::Sum;
    bool visible_only = false, broken = false;
    Text total_label, blank_label;
    bool valid() const;
    bool operator==(const PivotDefinition &other) const;
};
struct PivotOwnedCell {
    int row = 0, col = 0;
    uint64_t fingerprint = 0;
    bool operator==(const PivotOwnedCell &other) const {
        return row == other.row && col == other.col && fingerprint == other.fingerprint;
    }
};
uint64_t pivot_cell_fingerprint(const Cell &cell);
struct Sheet {
    uint32_t id = 0;
    Text name;
    Array<Cell> cells; // sorted row-major; only nonempty or styled cells
    Array<Range> merges;
    Array<int> column_widths, row_heights;
    Array<FilterTerm> filters;
    Array<ConditionalRule> conditional_rules;
    Array<ChartDefinition> charts;
    Array<ValidationRule> validation_rules;
    PivotDefinition pivot;
    Array<PivotOwnedCell> pivot_cells; // Generated cells in row-major order, excluding naturally blank cells.
    Range filter_range;
    bool filter_enabled = false, filter_header = true;
    bool freeze_row = false, freeze_column = false, gridlines = true;
    int zoom = 100, cursor_row = 0, cursor_col = 0, scroll_row = 0, scroll_col = 0;
    Sheet() = default;
    Sheet(Sheet &&) noexcept = default;
    Sheet &operator=(Sheet &&) noexcept = default;
    bool clone_from(const Sheet &other);
    const Cell *get(int row, int col) const;
    Cell *get(int row, int col);
    bool set_input(int row, int col, const char *input, bool literal = false);
    bool set_style(int row, int col, const Style &style);
    bool row_visible(int row) const;
    bool conditional_fill(int row, int col, const Value &value, uint32_t &fill) const;
    const ValidationRule *validation_rule(int row, int col) const;
    int used_rows() const;
    int used_columns() const;
};
struct Workbook {
    Array<Sheet> sheets;
    uint32_t next_id = 1, active_id = 0;
    uint64_t revision = 1;
    uint64_t clock_revision = 0;
    double clock_serial = -1;
    bool init();
    bool clone_from(const Workbook &other);
    Sheet *sheet(uint32_t id);
    const Sheet *sheet(uint32_t id) const;
    const Cell *get(uint32_t id, int row, int col) const;
    Cell *get(uint32_t id, int row, int col);
    bool set_input(uint32_t id, int row, int col, const char *input, bool literal = false);
    uint32_t find_sheet(const char *name) const;
    bool valid_pivot_source(uint32_t destination, uint32_t source) const;
    size_t cell_count() const;
    void invalidate();
};
bool valid_utf8(const char *text, size_t length);
bool valid_sheet_name(const char *name);
constexpr int LastDateSerial = 2958465; // 9999-12-31
constexpr int SecondsPerDay = 24 * 60 * 60;
struct DateParts { int year, month, day; };
int64_t date_serial(int year, int month, int day); // normalizes month and day offsets
bool split_date(double serial, DateParts &date);
bool split_time(double serial, int &hours, int &minutes, int &seconds);
Text format_value(const Value &value, const Style &style = Style{});
bool column_label(int col, char *buffer, size_t size);
bool parse_address(const char *text, int &row, int &col);
bool parse_cell_range(const char *text, Range &range);

struct Clipboard { uint32_t sheet = 0; Range range; Array<Cell> cells; bool cut = false; uint64_t revision = 0; };
enum class SplitResult { Failed, OverwriteRequired, Applied };
class Editor {
    struct History;
    History *history_ = nullptr;
    bool insert_sheet(const char *name, uint32_t source_id, const Array<Cell> *cells = nullptr,
                      const PivotDefinition *pivot = nullptr, Array<PivotOwnedCell> *owned = nullptr);
public:
    Workbook book;
    Text error;
    Progress progress = nullptr;
    void *progress_context = nullptr;
    Editor();
    ~Editor();
    Editor(const Editor &) = delete;
    Editor &operator=(const Editor &) = delete;
    bool set_cell(uint32_t sheet, int row, int col, const char *input, bool literal = false);
    bool style_range(uint32_t sheet, Range range, const Style &style);
    bool patch_style(uint32_t sheet, Range range, const Style &style, uint32_t mask);
    bool clear_range(uint32_t sheet, Range range, bool clear_formats = false);
    bool resize_axis(uint32_t sheet, bool rows, int first, int count, int pixels);
    bool set_view(uint32_t sheet, bool freeze_row, bool freeze_column, bool gridlines, int zoom);
    bool copy_range(uint32_t sheet, Range range, Clipboard &output, bool cut = false);
    bool paste(uint32_t sheet, int row, int col, Clipboard &clipboard, bool values_only = false);
    bool fill(uint32_t sheet, Range source, Range target);
    bool fill_series(uint32_t sheet, Range range, bool down, bool growth, double step);
    bool remove_duplicates(uint32_t sheet, Range range, const Array<int> &columns,
                           bool header, unsigned &removed);
    SplitResult split_text(uint32_t sheet, Range range, char delimiter, bool overwrite);
    bool insert_axis(uint32_t sheet, bool rows, int first, int count);
    bool delete_axis(uint32_t sheet, bool rows, int first, int count);
    bool merge(uint32_t sheet, Range range, bool remove = false, bool discard_other = false);
    bool sort(uint32_t sheet, Range range, int column, bool descending, bool header);
    bool set_filter(uint32_t sheet, Range range, int column, const char *query, uint8_t operation, bool header = true);
    bool clear_filter(uint32_t sheet);
    bool set_conditional_rules(uint32_t sheet, const Array<ConditionalRule> &rules);
    bool set_charts(uint32_t sheet, const Array<ChartDefinition> &charts);
    bool set_validation_rules(uint32_t sheet, const Array<ValidationRule> &rules);
    bool replace_all(uint32_t sheet, const char *find, const char *replacement, bool match_case, unsigned *count = nullptr);
    bool add_sheet(const char *name = nullptr);
    bool add_sheet_with_cells(const char *name, const Array<Cell> &cells);
    bool update_pivot(uint32_t sheet, PivotDefinition definition, const char *name = nullptr);
    bool duplicate_sheet(uint32_t sheet);
    bool rename_sheet(uint32_t sheet, const char *name);
    bool delete_sheet(uint32_t sheet);
    bool move_sheet(uint32_t sheet, int direction);
    bool undo();
    bool redo();
    bool can_undo() const;
    bool can_redo() const;
    void reset_history();
    bool replace_book(Workbook &&replacement); // successful open/import; clears history
};
}
#endif
