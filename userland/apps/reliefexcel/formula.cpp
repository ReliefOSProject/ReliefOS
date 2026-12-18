#include "formula.h"

#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace rx {
namespace {

struct Builder {
    char *bytes = nullptr;
    size_t size = 0, capacity = 0;
    bool good = true;

    ~Builder() { free(bytes); }
    bool append(const char *value, size_t length) {
        if (!good || length > SIZE_MAX - size - 1) return good = false;
        size_t needed = size + length + 1;
        if (needed > capacity) {
            size_t next = capacity ? capacity : 64;
            while (next < needed) {
                if (next > SIZE_MAX / 2) { next = needed; break; }
                next *= 2;
            }
            char *replacement = static_cast<char *>(realloc(bytes, next));
            if (!replacement) return good = false;
            bytes = replacement;
            capacity = next;
        }
        if (length) memcpy(bytes + size, value, length);
        size += length;
        bytes[size] = 0;
        return true;
    }
    bool append(const char *value) { return append(value, strlen(value)); }
    bool finish(Text &output) {
        if (!good) return false;
        if (!bytes) return output.set("", 0);
        return output.set(bytes, size);
    }
};

static bool ascii_alpha(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool ascii_digit(char c) { return c >= '0' && c <= '9'; }

static char ascii_upper(char c)
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static bool name_character(unsigned char c)
{
    return ascii_alpha(static_cast<char>(c)) || ascii_digit(static_cast<char>(c)) ||
        c == '_' || c == '.' || c >= 0x80;
}

static bool equal_name(const char *left, const char *right)
{
    if (!left || !right) return false;
    while (*left && *right) {
        if (ascii_lower(*left) != ascii_lower(*right)) return false;
        ++left;
        ++right;
    }
    return !*left && !*right;
}

static const char *function_alias(const char *name)
{
    if (!name) return "";
    const char *current = name;
    bool changed = true;
    while (changed) {
        changed = false;
        const char *prefixes[] = {"_xlfn.", "_xlws."};
        for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
            size_t j = 0;
            while (j < 6 && current[j] && ascii_lower(current[j]) == prefixes[i][j]) ++j;
            if (j == 6) {
                current += 6;
                changed = true;
                break;
            }
        }
    }
    return current;
}

static uint32_t lookup_sheet(const Workbook *book, const char *name)
{
    if (!book || !name) return 0;
    for (size_t i = 0; i < book->sheets.size(); ++i) {
        const Sheet &sheet = book->sheets[i];
        if (equal_name(sheet.name.c_str(), name)) return sheet.id;
    }
    return 0;
}

struct RefLex {
    size_t start = 0, end = 0;
    size_t prefix_start = 0, prefix_end = 0;
    size_t address_start = 0, address_end = 0;
    uint32_t sheet = 0;
    int row = 0, col = 0;
    bool qualified = false;
    bool row_absolute = false, col_absolute = false;
    bool valid = false;
    char name[256] = {};
};

static bool parse_reference(const char *source, size_t length, size_t &position,
                            uint32_t default_sheet, const Workbook *book,
                            RefLex &reference, bool require_boundary)
{
    size_t original = position;
    RefLex parsed;
    parsed.start = original;
    parsed.prefix_start = original;
    size_t cursor = original;

    if (cursor + 5 <= length && !memcmp(source + cursor, "#REF!", 5)) {
        parsed.end = cursor + 5;
        parsed.address_start = cursor;
        parsed.address_end = parsed.end;
        parsed.sheet = 0;
        parsed.valid = false;
        position = parsed.end;
        reference = parsed;
        return true;
    }

    bool qualified = false;
    char decoded_name[256];
    size_t decoded_size = 0;
    if (cursor < length && source[cursor] == '\'') {
        size_t p = cursor + 1;
        bool closed = false;
        while (p < length) {
            if (source[p] == '\'') {
                if (p + 1 < length && source[p + 1] == '\'') {
                    if (decoded_size + 1 >= sizeof(decoded_name)) return false;
                    decoded_name[decoded_size++] = '\'';
                    p += 2;
                    continue;
                }
                ++p;
                closed = true;
                break;
            }
            if (decoded_size + 1 >= sizeof(decoded_name)) return false;
            decoded_name[decoded_size++] = source[p++];
        }
        if (closed && p < length && source[p] == '!') {
            qualified = true;
            cursor = p + 1;
        } else {
            return false;
        }
    } else {
        size_t p = cursor;
        while (p < length && name_character(static_cast<unsigned char>(source[p]))) ++p;
        if (p > cursor && p < length && source[p] == '!') {
            size_t n = p - cursor;
            if (n >= sizeof(decoded_name)) return false;
            memcpy(decoded_name, source + cursor, n);
            decoded_size = n;
            qualified = true;
            cursor = p + 1;
        }
    }
    decoded_name[decoded_size] = 0;
    parsed.qualified = qualified;
    parsed.prefix_end = cursor;
    parsed.address_start = cursor;
    if (qualified) {
        memcpy(parsed.name, decoded_name, decoded_size + 1);
        parsed.sheet = lookup_sheet(book, parsed.name);
    } else {
        parsed.sheet = default_sheet;
    }

    if (cursor < length && source[cursor] == '$') {
        parsed.col_absolute = true;
        ++cursor;
    }
    int column = 0;
    unsigned column_letters = 0;
    while (cursor < length && ascii_alpha(source[cursor])) {
        unsigned letter = static_cast<unsigned>(ascii_upper(source[cursor]) - 'A' + 1);
        if (column > 1000000) return false;
        column = column * 26 + static_cast<int>(letter);
        ++column_letters;
        ++cursor;
    }
    if (!column_letters) return false;
    if (cursor < length && source[cursor] == '$') {
        parsed.row_absolute = true;
        ++cursor;
    }
    if (cursor >= length || !ascii_digit(source[cursor])) return false;
    unsigned long row = 0;
    while (cursor < length && ascii_digit(source[cursor])) {
        unsigned digit = static_cast<unsigned>(source[cursor] - '0');
        if (row > 100000000UL) return false;
        row = row * 10 + digit;
        ++cursor;
    }
    if (!row || row > static_cast<unsigned long>(INT_MAX)) return false;
    if (require_boundary && cursor < length &&
        (name_character(static_cast<unsigned char>(source[cursor])) || source[cursor] == '$'))
        return false;

    parsed.row = static_cast<int>(row - 1);
    parsed.col = column - 1;
    parsed.address_end = cursor;
    parsed.end = cursor;
    // A workbook-less caller is rewriting formula text, so it cannot resolve a
    // sheet name. Keep qualified references syntactically valid for that path;
    // evaluation still rejects names which do not resolve in its workbook.
    bool sheet_valid = qualified ? (parsed.sheet != 0 || !book) : (default_sheet != 0 || !book);
    parsed.valid = sheet_valid && parsed.row >= 0 && parsed.row < MaxRows &&
        parsed.col >= 0 && parsed.col < MaxCols;
    position = cursor;
    reference = parsed;
    return true;
}

static bool append_column(Builder &builder, int column)
{
    char reversed[16];
    size_t size = 0;
    unsigned value = static_cast<unsigned>(column + 1);
    if (column < 0) return false;
    while (value) {
        unsigned remainder = (value - 1) % 26;
        reversed[size++] = static_cast<char>('A' + remainder);
        value = (value - 1) / 26;
    }
    while (size) {
        char c = reversed[--size];
        if (!builder.append(&c, 1)) return false;
    }
    return true;
}

static bool append_address(Builder &builder, const RefLex &reference,
                           int row, int col)
{
    if (reference.col_absolute && !builder.append("$")) return false;
    if (!append_column(builder, col)) return false;
    if (reference.row_absolute && !builder.append("$")) return false;
    char digits[32];
    int written = snprintf(digits, sizeof(digits), "%d", row + 1);
    return written > 0 && static_cast<size_t>(written) < sizeof(digits) &&
        builder.append(digits, static_cast<size_t>(written));
}

static bool append_original_reference(Builder &builder, const char *source,
                                      const RefLex &reference, int row, int col,
                                      bool invalid)
{
    if (invalid) return builder.append("#REF!");
    if (!builder.append(source + reference.start,
                        reference.address_start - reference.start)) return false;
    if (!append_address(builder, reference, row, col)) return false;
    return true;
}

struct RefGroup {
    size_t start = 0, end = 0;
    RefLex first, last;
    bool range = false;
};

static bool parse_reference_group(const char *source, size_t length, size_t position,
                                  uint32_t default_sheet, const Workbook *book,
                                  RefGroup &group)
{
    size_t cursor = position;
    RefLex first;
    if (!parse_reference(source, length, cursor, default_sheet, book, first, true))
        return false;
    RefGroup parsed;
    parsed.start = position;
    parsed.first = first;
    parsed.last = first;
    parsed.end = cursor;
    if (cursor < length && source[cursor] == ':') {
        size_t second_position = cursor + 1;
        RefLex last;
        if (parse_reference(source, length, second_position,
                            first.qualified ? first.sheet : default_sheet,
                            book, last, true)) {
            parsed.range = true;
            parsed.last = last;
            parsed.end = second_position;
        }
    }
    group = parsed;
    return true;
}

static bool reference_is_function_name(const char *source, size_t length,
                                       const RefGroup &group)
{
    if (group.range || group.first.qualified) return false;
    size_t cursor = group.end;
    while (cursor < length && (source[cursor] == ' ' || source[cursor] == '\t' ||
                               source[cursor] == '\r' || source[cursor] == '\n')) ++cursor;
    return cursor < length && source[cursor] == '(';
}

static bool append_quoted_sheet(Builder &builder, const char *name)
{
    if (!builder.append("'")) return false;
    for (const char *p = name; *p; ++p) {
        if (*p == '\'' && !builder.append("'")) return false;
        if (!builder.append(p, 1)) return false;
    }
    return builder.append("'!");
}

static bool append_rewritten_name_ref(Builder &builder, const char *source,
                                      const RefLex &reference,
                                      const char *old_name, const char *new_name,
                                      bool deleting)
{
    if (!reference.qualified || !equal_name(reference.name, old_name))
        return builder.append(source + reference.start, reference.end - reference.start);
    if (deleting) return builder.append("#REF!");
    if (!append_quoted_sheet(builder, new_name)) return false;
    return builder.append(source + reference.address_start,
                          reference.address_end - reference.address_start);
}

static bool rewrite_formula_sheet_name(Text &output, const char *input,
                                       const char *old_name, const char *new_name)
{
    size_t length = strlen(input);
    Builder builder;
    size_t cursor = 0, copied = 0;
    bool deleting = new_name == nullptr;
    while (cursor < length) {
        if (input[cursor] == '"') {
            size_t end = cursor + 1;
            while (end < length) {
                if (input[end] == '"') {
                    if (end + 1 < length && input[end + 1] == '"') { end += 2; continue; }
                    ++end;
                    break;
                }
                ++end;
            }
            cursor = end;
            continue;
        }
        if (cursor && (name_character(static_cast<unsigned char>(input[cursor - 1])) ||
                       input[cursor - 1] == '!' || input[cursor - 1] == ']' ||
                       input[cursor - 1] == '[' || input[cursor - 1] == '$')) {
            ++cursor;
            continue;
        }
        RefGroup group;
        if (parse_reference_group(input, length, cursor, 0, nullptr, group)) {
            if (reference_is_function_name(input, length, group)) {
                cursor = group.end;
                continue;
            }
            if (!builder.append(input + copied, cursor - copied)) return false;
            bool first_match = group.first.qualified && equal_name(group.first.name, old_name);
            bool last_match = group.range && group.last.qualified &&
                equal_name(group.last.name, old_name);
            if (deleting && (first_match || last_match)) {
                if (!builder.append("#REF!")) return false;
            } else {
                if (!append_rewritten_name_ref(builder, input, group.first,
                                               old_name, new_name, deleting)) return false;
                if (group.range) {
                    if (!builder.append(":")) return false;
                    if (!append_rewritten_name_ref(builder, input, group.last,
                                                   old_name, new_name, deleting)) return false;
                }
            }
            cursor = group.end;
            copied = cursor;
            continue;
        }
        ++cursor;
    }
    if (!builder.append(input + copied, length - copied)) return false;
    return builder.finish(output);
}

static void translate_one(RefLex &reference, int row_delta, int col_delta,
                          int &row, int &col, bool &invalid)
{
    int64_t translated_row = static_cast<int64_t>(reference.row) +
        (reference.row_absolute ? 0 : static_cast<int64_t>(row_delta));
    int64_t translated_col = static_cast<int64_t>(reference.col) +
        (reference.col_absolute ? 0 : static_cast<int64_t>(col_delta));
    invalid = !reference.valid || translated_row < 0 || translated_row >= MaxRows ||
        translated_col < 0 || translated_col >= MaxCols;
    row = invalid ? reference.row : static_cast<int>(translated_row);
    col = invalid ? reference.col : static_cast<int>(translated_col);
}

static void transform_insert_interval(int &first, int &last, int at, int count)
{
    if (at <= first) {
        first += count;
        last += count;
    } else if (at <= last) {
        last += count;
    }
}

static bool transform_delete_interval(int &first, int &last, int at, int count)
{
    int end = at + count;
    int overlap_first = first > at ? first : at;
    int overlap_last = last < end - 1 ? last : end - 1;
    int removed = overlap_first <= overlap_last ? overlap_last - overlap_first + 1 : 0;
    int size = last - first + 1;
    if (removed >= size) return false;
    if (first >= end) first -= count;
    else if (first >= at) first = at;
    if (last >= end) last -= count;
    else if (last >= at) last = at - 1;
    return true;
}

static bool append_axis_group(Builder &builder, const char *source,
                              const RefGroup &group, uint32_t target_sheet,
                              bool rows, int first, int count, bool deleted,
                              uint32_t formula_sheet)
{
    uint32_t first_sheet = group.first.qualified ? group.first.sheet : formula_sheet;
    uint32_t last_sheet = group.last.qualified ? group.last.sheet :
        (group.first.qualified ? group.first.sheet : formula_sheet);
    bool first_target = first_sheet == target_sheet;
    bool last_target = group.range && last_sheet == target_sheet;
    if (!group.range || !first_target || !last_target) {
        int row = group.first.row, col = group.first.col;
        bool invalid = !group.first.valid;
        if (first_target) {
            if (rows) {
                if (deleted) {
                    if (row >= first && row < first + count) invalid = true;
                    else if (row >= first + count) row -= count;
                } else if (row >= first) row += count;
            } else {
                if (deleted) {
                    if (col >= first && col < first + count) invalid = true;
                    else if (col >= first + count) col -= count;
                } else if (col >= first) col += count;
            }
        }
        if (row < 0 || row >= MaxRows || col < 0 || col >= MaxCols) invalid = true;
        if (!append_original_reference(builder, source, group.first, row, col, invalid)) return false;
        if (group.range) {
            int last_row = group.last.row, last_col = group.last.col;
            bool last_invalid = !group.last.valid;
            if (last_target) {
                if (rows) {
                    if (deleted) {
                        if (last_row >= first && last_row < first + count) last_invalid = true;
                        else if (last_row >= first + count) last_row -= count;
                    } else if (last_row >= first) last_row += count;
                } else {
                    if (deleted) {
                        if (last_col >= first && last_col < first + count) last_invalid = true;
                        else if (last_col >= first + count) last_col -= count;
                    } else if (last_col >= first) last_col += count;
                }
            }
            if (last_row < 0 || last_row >= MaxRows || last_col < 0 || last_col >= MaxCols)
                last_invalid = true;
            if (!builder.append(":")) return false;
            if (!append_original_reference(builder, source, group.last,
                                           last_row, last_col, last_invalid)) return false;
        }
        return true;
    }

    int low = rows ? group.first.row : group.first.col;
    int high = rows ? group.last.row : group.last.col;
    if (low > high) {
        int swap = low; low = high; high = swap;
    }
    bool survive;
    if (deleted) survive = transform_delete_interval(low, high, first, count);
    else { transform_insert_interval(low, high, first, count); survive = true; }
    if (!survive) return builder.append("#REF!");
    int row1 = group.first.row, col1 = group.first.col;
    int row2 = group.last.row, col2 = group.last.col;
    if (rows) { row1 = low; row2 = high; }
    else { col1 = low; col2 = high; }
    if (row1 < 0 || row1 >= MaxRows || row2 < 0 || row2 >= MaxRows ||
        col1 < 0 || col1 >= MaxCols || col2 < 0 || col2 >= MaxCols)
        return builder.append("#REF!");
    if (!builder.append(source + group.first.start,
                        group.first.address_start - group.first.start)) return false;
    if (!append_address(builder, group.first, row1, col1) || !builder.append(":")) return false;
    if (!builder.append(source + group.last.start,
                        group.last.address_start - group.last.start)) return false;
    return append_address(builder, group.last, row2, col2);
}

static bool rewrite_formula_axis(Text &output, const char *input,
                                 uint32_t formula_sheet, uint32_t target_sheet,
                                 bool rows, int first, int count, bool deleted,
                                 const Workbook &book)
{
    size_t length = strlen(input);
    Builder builder;
    size_t cursor = 0, copied = 0;
    while (cursor < length) {
        if (input[cursor] == '"') {
            size_t end = cursor + 1;
            while (end < length) {
                if (input[end] == '"') {
                    if (end + 1 < length && input[end + 1] == '"') { end += 2; continue; }
                    ++end;
                    break;
                }
                ++end;
            }
            cursor = end;
            continue;
        }
        if (cursor && (name_character(static_cast<unsigned char>(input[cursor - 1])) ||
                       input[cursor - 1] == '!' || input[cursor - 1] == ']' ||
                       input[cursor - 1] == '[' || input[cursor - 1] == '$')) {
            ++cursor;
            continue;
        }
        RefGroup group;
        if (parse_reference_group(input, length, cursor, formula_sheet, &book, group)) {
            if (reference_is_function_name(input, length, group)) {
                cursor = group.end;
                continue;
            }
            if (!builder.append(input + copied, cursor - copied)) return false;
            if (!append_axis_group(builder, input, group, target_sheet, rows,
                                   first, count, deleted, formula_sheet)) return false;
            cursor = group.end;
            copied = cursor;
            continue;
        }
        ++cursor;
    }
    if (!builder.append(input + copied, length - copied)) return false;
    return builder.finish(output);
}

static bool append_move_address(Builder &builder, const RefLex &reference,
                                int row, int col, uint32_t referenced_sheet,
                                uint32_t output_sheet, const Workbook &book)
{
    if (reference.qualified || referenced_sheet != output_sheet) {
        const Sheet *sheet = book.sheet(referenced_sheet);
        if (!sheet || !append_quoted_sheet(builder, sheet->name.c_str())) return false;
    }
    return append_address(builder, reference, row, col);
}

static bool rewrite_formula_move(Text &output, const char *input,
                                 uint32_t formula_sheet, bool moving_formula,
                                 uint32_t source_sheet, Range source,
                                 uint32_t target_sheet, int target_row, int target_col,
                                 const Workbook &book, bool &changed, bool &unsupported)
{
    size_t length = strlen(input);
    Builder builder;
    size_t cursor = 0, copied = 0;
    const uint32_t output_sheet = moving_formula ? target_sheet : formula_sheet;
    while (cursor < length) {
        if (input[cursor] == '"') {
            size_t end = cursor + 1;
            while (end < length) {
                if (input[end] == '"') {
                    if (end + 1 < length && input[end + 1] == '"') { end += 2; continue; }
                    ++end;
                    break;
                }
                ++end;
            }
            cursor = end;
            continue;
        }
        if (cursor && (name_character(static_cast<unsigned char>(input[cursor - 1])) ||
                       input[cursor - 1] == '!' || input[cursor - 1] == ']' ||
                       input[cursor - 1] == '[' || input[cursor - 1] == '$')) {
            ++cursor;
            continue;
        }
        RefGroup group;
        if (!parse_reference_group(input, length, cursor, formula_sheet, &book, group)) {
            ++cursor;
            continue;
        }
        if (reference_is_function_name(input, length, group)) {
            cursor = group.end;
            continue;
        }

        Builder replacement;
        bool group_changed = false;
        uint32_t first_sheet = group.first.sheet;
        uint32_t last_sheet = group.range ? group.last.sheet : first_sheet;
        if (group.range && first_sheet != last_sheet &&
            (first_sheet == source_sheet || last_sheet == source_sheet)) {
            // Cross-sheet ranges do not have unambiguous move semantics in the
            // supported formula grammar. Fail the enclosing cut safely.
            unsupported = true;
            return true;
        }
        if (!group.range && first_sheet == source_sheet && group.first.valid &&
            source.contains(group.first.row, group.first.col)) {
            int moved_row = target_row + group.first.row - source.r1;
            int moved_col = target_col + group.first.col - source.c1;
            if (!append_move_address(replacement, group.first, moved_row, moved_col,
                                     target_sheet, output_sheet, book)) return false;
            group_changed = true;
        } else if (group.range && first_sheet == source_sheet && last_sheet == source_sheet &&
                   group.first.valid && group.last.valid) {
            const int min_row = group.first.row < group.last.row ? group.first.row : group.last.row;
            const int max_row = group.first.row > group.last.row ? group.first.row : group.last.row;
            const int min_col = group.first.col < group.last.col ? group.first.col : group.last.col;
            const int max_col = group.first.col > group.last.col ? group.first.col : group.last.col;
            const bool overlaps = min_row <= source.r2 && source.r1 <= max_row &&
                min_col <= source.c2 && source.c1 <= max_col;
            const bool contained = source.contains(group.first.row, group.first.col) &&
                source.contains(group.last.row, group.last.col);
            if (overlaps && !contained) {
                unsupported = true;
                return true;
            }
            if (contained) {
                const int first_row = target_row + group.first.row - source.r1;
                const int first_col = target_col + group.first.col - source.c1;
                const int last_row = target_row + group.last.row - source.r1;
                const int last_col = target_col + group.last.col - source.c1;
                if (!append_move_address(replacement, group.first, first_row, first_col,
                                         target_sheet, output_sheet, book) ||
                    !replacement.append(":") ||
                    !append_move_address(replacement, group.last, last_row, last_col,
                                         target_sheet, output_sheet, book)) return false;
                group_changed = true;
            } else if (moving_formula && source_sheet != target_sheet &&
                       (!group.first.qualified || !group.last.qualified)) {
                // An unqualified reference in a moved formula used to resolve
                // on the source sheet. Preserve that binding after the move.
                if (!append_move_address(replacement, group.first, group.first.row, group.first.col,
                                         source_sheet, output_sheet, book) ||
                    !replacement.append(":") ||
                    !append_move_address(replacement, group.last, group.last.row, group.last.col,
                                         source_sheet, output_sheet, book)) return false;
                group_changed = true;
            }
        } else if (!group.range && moving_formula && source_sheet != target_sheet &&
                   first_sheet == source_sheet && !group.first.qualified) {
            // Moving a formula to another sheet changes the meaning of its
            // unqualified references outside the moved block unless qualified.
            if (!append_move_address(replacement, group.first, group.first.row, group.first.col,
                                     source_sheet, output_sheet, book)) return false;
            group_changed = true;
        }

        if (group_changed) {
            if (!builder.append(input + copied, cursor - copied) ||
                !builder.append(replacement.bytes, replacement.size)) return false;
            changed = true;
            copied = group.end;
        }
        cursor = group.end;
    }
    if (!builder.append(input + copied, length - copied)) return false;
    return builder.finish(output);
}

enum NodeKind : uint8_t {
    NodeNumber, NodeText, NodeBoolean, NodeError, NodeReference, NodeRange, NodeMissing,
    NodeUnaryPlus, NodeUnaryMinus, NodePercent, NodeAdd, NodeSubtract, NodeMultiply,
    NodeDivide, NodePower, NodeConcat, NodeEqual, NodeNotEqual, NodeLess, NodeLessEqual,
    NodeGreater, NodeGreaterEqual, NodeFunction
};

enum FunctionKind : uint8_t {
    FunctionUnknown, FunctionSum, FunctionAverage, FunctionMin, FunctionMax,
    FunctionCount, FunctionCountA, FunctionCountBlank, FunctionProduct, FunctionCountIf,
    FunctionSumIf, FunctionIf, FunctionIfError, FunctionIfNA, FunctionAnd, FunctionOr,
    FunctionXor, FunctionConcat, FunctionMatch, FunctionIndex, FunctionVLookup,
    FunctionHLookup, FunctionXLookup, FunctionAbs, FunctionRound, FunctionRoundUp,
    FunctionRoundDown, FunctionInt, FunctionTrunc, FunctionMod, FunctionPower, FunctionSqrt,
    FunctionSign, FunctionPi, FunctionExp, FunctionLn, FunctionLog10, FunctionQuotient,
    FunctionLen, FunctionLeft, FunctionRight, FunctionMid, FunctionTrim, FunctionClean,
    FunctionExact, FunctionFind, FunctionRept, FunctionValue, FunctionIsBlank,
    FunctionIsNumber, FunctionIsText, FunctionIsLogical, FunctionIsError, FunctionIsErr,
    FunctionIsNA, FunctionNA, FunctionNot, FunctionPMT, FunctionPV, FunctionFV,
    FunctionNPV, FunctionCountIfs, FunctionSumIfs, FunctionAverageIf, FunctionAverageIfs,
    FunctionMinIfs, FunctionMaxIfs, FunctionDate, FunctionDateValue, FunctionYear,
    FunctionMonth, FunctionDay, FunctionDays, FunctionEDate, FunctionEOMonth, FunctionWeekday,
    FunctionTime, FunctionTimeValue, FunctionHour, FunctionMinute, FunctionSecond, FunctionToday, FunctionNow,
    FunctionEnd
};

struct FunctionSpec {
    FunctionInfo info;
    unsigned minimum, maximum;
};

// Enum order also determines the order in the Insert Function dialog.
static constexpr FunctionSpec functions[] = {
    {{"", "", ""}, 0, 0},
    {{"SUM", "SUM(number1, [number2], ...)", "=SUM(A1:A10)"}, 0, UINT_MAX},
    {{"AVERAGE", "AVERAGE(number1, [number2], ...)", "=AVERAGE(A1:A10)"}, 0, UINT_MAX},
    {{"MIN", "MIN(number1, [number2], ...)", "=MIN(A1:A10)"}, 0, UINT_MAX},
    {{"MAX", "MAX(number1, [number2], ...)", "=MAX(A1:A10)"}, 0, UINT_MAX},
    {{"COUNT", "COUNT(value1, [value2], ...)", "=COUNT(A1:A10)"}, 0, UINT_MAX},
    {{"COUNTA", "COUNTA(value1, [value2], ...)", "=COUNTA(A1:A10)"}, 0, UINT_MAX},
    {{"COUNTBLANK", "COUNTBLANK(range)", "=COUNTBLANK(A1:A10)"}, 1, 1},
    {{"PRODUCT", "PRODUCT(number1, [number2], ...)", "=PRODUCT(A1:A10)"}, 1, 255},
    {{"COUNTIF", "COUNTIF(range, criteria)", "=COUNTIF(A1:A10,\">0\")"}, 2, 2},
    {{"SUMIF", "SUMIF(range, criteria, [sum_range])", "=SUMIF(A1:A10,\">0\",B1:B10)"}, 2, 3},
    {{"IF", "IF(condition, value_if_true, [value_if_false])", "=IF(A1>0,A1,0)"}, 2, 3},
    {{"IFERROR", "IFERROR(value, value_if_error)", "=IFERROR(A1/B1,0)"}, 2, 2},
    {{"IFNA", "IFNA(value, value_if_na)", "=IFNA(MATCH(A1,B1:B10,0),0)"}, 2, 2},
    {{"AND", "AND(logical1, [logical2], ...)", "=AND(A1>0,B1>0)"}, 1, 255},
    {{"OR", "OR(logical1, [logical2], ...)", "=OR(A1>0,B1>0)"}, 1, 255},
    {{"XOR", "XOR(logical1, [logical2], ...)", "=XOR(A1>0,B1>0)"}, 1, 254},
    {{"CONCAT", "CONCAT(text1, [text2], ...)", "=CONCAT(A1,B1)"}, 1, 253},
    {{"MATCH", "MATCH(lookup_value, lookup_array, [match_type])", "=MATCH(A1,B1:B10,0)"}, 2, 3},
    {{"INDEX", "INDEX(array, row_num, [column_num])", "=INDEX(A1:D10,3,2)"}, 2, 3},
    {{"VLOOKUP", "VLOOKUP(lookup_value, table_array, col_index_num, [range_lookup])", "=VLOOKUP(A1,B1:D10,2,FALSE)"}, 3, 4},
    {{"HLOOKUP", "HLOOKUP(lookup_value, table_array, row_index_num, [range_lookup])", "=HLOOKUP(A1,B1:D10,2,FALSE)"}, 3, 4},
    {{"XLOOKUP", "XLOOKUP(lookup_value, lookup_array, return_array, [if_not_found], [match_mode], [search_mode])", "=XLOOKUP(A1,B1:B10,C1:C10,\"\")"}, 3, 6},
    {{"ABS", "ABS(number)", "=ABS(A1)"}, 1, 1},
    {{"ROUND", "ROUND(number, num_digits)", "=ROUND(A1,2)"}, 2, 2},
    {{"ROUNDUP", "ROUNDUP(number, num_digits)", "=ROUNDUP(A1,2)"}, 2, 2},
    {{"ROUNDDOWN", "ROUNDDOWN(number, num_digits)", "=ROUNDDOWN(A1,2)"}, 2, 2},
    {{"INT", "INT(number)", "=INT(A1)"}, 1, 1},
    {{"TRUNC", "TRUNC(number, [num_digits])", "=TRUNC(A1,2)"}, 1, 2},
    {{"MOD", "MOD(number, divisor)", "=MOD(A1,2)"}, 2, 2},
    {{"POWER", "POWER(number, power)", "=POWER(A1,2)"}, 2, 2},
    {{"SQRT", "SQRT(number)", "=SQRT(A1)"}, 1, 1},
    {{"SIGN", "SIGN(number)", "=SIGN(A1)"}, 1, 1},
    {{"PI", "PI()", "=PI()"}, 0, 0},
    {{"EXP", "EXP(number)", "=EXP(A1)"}, 1, 1},
    {{"LN", "LN(number)", "=LN(A1)"}, 1, 1},
    {{"LOG10", "LOG10(number)", "=LOG10(A1)"}, 1, 1},
    {{"QUOTIENT", "QUOTIENT(numerator, denominator)", "=QUOTIENT(A1,2)"}, 2, 2},
    {{"LEN", "LEN(text)", "=LEN(A1)"}, 1, 1},
    {{"LEFT", "LEFT(text, [num_chars])", "=LEFT(A1,2)"}, 1, 2},
    {{"RIGHT", "RIGHT(text, [num_chars])", "=RIGHT(A1,2)"}, 1, 2},
    {{"MID", "MID(text, start_num, num_chars)", "=MID(A1,2,3)"}, 3, 3},
    {{"TRIM", "TRIM(text)", "=TRIM(A1)"}, 1, 1},
    {{"CLEAN", "CLEAN(text)", "=CLEAN(A1)"}, 1, 1},
    {{"EXACT", "EXACT(text1, text2)", "=EXACT(A1,B1)"}, 2, 2},
    {{"FIND", "FIND(find_text, within_text, [start_num])", "=FIND(\"a\",A1)"}, 2, 3},
    {{"REPT", "REPT(text, number_times)", "=REPT(A1,3)"}, 2, 2},
    {{"VALUE", "VALUE(text)", "=VALUE(A1)"}, 1, 1},
    {{"ISBLANK", "ISBLANK(value)", "=ISBLANK(A1)"}, 1, 1},
    {{"ISNUMBER", "ISNUMBER(value)", "=ISNUMBER(A1)"}, 1, 1},
    {{"ISTEXT", "ISTEXT(value)", "=ISTEXT(A1)"}, 1, 1},
    {{"ISLOGICAL", "ISLOGICAL(value)", "=ISLOGICAL(A1)"}, 1, 1},
    {{"ISERROR", "ISERROR(value)", "=ISERROR(A1)"}, 1, 1},
    {{"ISERR", "ISERR(value)", "=ISERR(A1)"}, 1, 1},
    {{"ISNA", "ISNA(value)", "=ISNA(A1)"}, 1, 1},
    {{"NA", "NA()", "=NA()"}, 0, 0},
    {{"NOT", "NOT(logical)", "=NOT(A1)"}, 1, 1},
    {{"PMT", "PMT(rate, nper, pv, [fv], [type])", "=PMT(5%/12,360,200000)"}, 3, 5},
    {{"PV", "PV(rate, nper, pmt, [fv], [type])", "=PV(5%/12,360,-1000)"}, 3, 5},
    {{"FV", "FV(rate, nper, pmt, [pv], [type])", "=FV(5%/12,120,-100)"}, 3, 5},
    {{"NPV", "NPV(rate, value1, [value2], ...)", "=NPV(10%,A1:A10)"}, 2, 255},
    {{"COUNTIFS", "COUNTIFS(range1, criteria1, [range2, criteria2], ...)", "=COUNTIFS(A1:A10,\">0\",B1:B10,\"Paid\")"}, 2, 254},
    {{"SUMIFS", "SUMIFS(sum_range, range1, criteria1, [range2, criteria2], ...)", "=SUMIFS(C1:C10,A1:A10,\">0\",B1:B10,\"Paid\")"}, 3, 255},
    {{"AVERAGEIF", "AVERAGEIF(range, criteria, [average_range])", "=AVERAGEIF(A1:A10,\">0\",C1:C10)"}, 2, 3},
    {{"AVERAGEIFS", "AVERAGEIFS(average_range, range1, criteria1, [range2, criteria2], ...)", "=AVERAGEIFS(C1:C10,A1:A10,\">0\",B1:B10,\"Paid\")"}, 3, 255},
    {{"MINIFS", "MINIFS(min_range, range1, criteria1, [range2, criteria2], ...)", "=MINIFS(C1:C10,A1:A10,\">0\",B1:B10,\"Paid\")"}, 3, 255},
    {{"MAXIFS", "MAXIFS(max_range, range1, criteria1, [range2, criteria2], ...)", "=MAXIFS(C1:C10,A1:A10,\">0\",B1:B10,\"Paid\")"}, 3, 255},
    {{"DATE", "DATE(year, month, day)", "=DATE(2026,12,16)"}, 3, 3},
    {{"DATEVALUE", "DATEVALUE(date_text)", "=DATEVALUE(\"2026-12-16\")"}, 1, 1},
    {{"YEAR", "YEAR(serial_number)", "=YEAR(A1)"}, 1, 1},
    {{"MONTH", "MONTH(serial_number)", "=MONTH(A1)"}, 1, 1},
    {{"DAY", "DAY(serial_number)", "=DAY(A1)"}, 1, 1},
    {{"DAYS", "DAYS(end_date, start_date)", "=DAYS(B1,A1)"}, 2, 2},
    {{"EDATE", "EDATE(start_date, months)", "=EDATE(A1,3)"}, 2, 2},
    {{"EOMONTH", "EOMONTH(start_date, months)", "=EOMONTH(A1,0)"}, 2, 2},
    {{"WEEKDAY", "WEEKDAY(serial_number, [return_type])", "=WEEKDAY(A1,2)"}, 1, 2},
    {{"TIME", "TIME(hour, minute, second)", "=TIME(8,30,0)"}, 3, 3},
    {{"TIMEVALUE", "TIMEVALUE(time_text)", "=TIMEVALUE(\"08:30:00\")"}, 1, 1},
    {{"HOUR", "HOUR(serial_number)", "=HOUR(A1)"}, 1, 1},
    {{"MINUTE", "MINUTE(serial_number)", "=MINUTE(A1)"}, 1, 1},
    {{"SECOND", "SECOND(serial_number)", "=SECOND(A1)"}, 1, 1},
    {{"TODAY", "TODAY()", "=TODAY()"}, 0, 0},
    {{"NOW", "NOW()", "=NOW()"}, 0, 0},
};
static_assert(sizeof(functions) / sizeof(*functions) == FunctionEnd, "Formula catalog");

struct Node {
    NodeKind kind = NodeNumber;
    int left = -1, right = -1, next = -1, first_argument = -1;
    unsigned argument_count = 0;
    double number = 0;
    FunctionKind function = FunctionUnknown;
    RefLex reference;
    Text text;
};

class Parser {
    Workbook &book_;
    uint32_t sheet_;
    const char *source_;
    size_t length_, position_ = 0;
    unsigned nesting_ = 0;
    Array<Node> &nodes_;
    const char *error_ = nullptr;

    void spaces() { while (position_ < length_ &&
        (source_[position_] == ' ' || source_[position_] == '\t' ||
         source_[position_] == '\r' || source_[position_] == '\n')) ++position_; }

    int add(Node &&node)
    {
        if (nodes_.size() >= static_cast<size_t>(INT_MAX) || !nodes_.push(static_cast<Node &&>(node))) {
            error_ = "#NUM!";
            return -1;
        }
        return static_cast<int>(nodes_.size() - 1);
    }

    int binary(NodeKind kind, int left, int right)
    {
        Node node;
        node.kind = kind;
        node.left = left;
        node.right = right;
        return add(static_cast<Node &&>(node));
    }

    int parse_comparison()
    {
        int left = parse_concat();
        if (left < 0) return -1;
        while (!error_) {
            spaces();
            NodeKind kind;
            size_t consume = 0;
            if (position_ + 1 < length_ && source_[position_] == '<' && source_[position_ + 1] == '>')
                { kind = NodeNotEqual; consume = 2; }
            else if (position_ + 1 < length_ && source_[position_] == '<' && source_[position_ + 1] == '=')
                { kind = NodeLessEqual; consume = 2; }
            else if (position_ + 1 < length_ && source_[position_] == '>' && source_[position_ + 1] == '=')
                { kind = NodeGreaterEqual; consume = 2; }
            else if (position_ < length_ && source_[position_] == '=')
                { kind = NodeEqual; consume = 1; }
            else if (position_ < length_ && source_[position_] == '<')
                { kind = NodeLess; consume = 1; }
            else if (position_ < length_ && source_[position_] == '>')
                { kind = NodeGreater; consume = 1; }
            else break;
            position_ += consume;
            int right = parse_concat();
            if (right < 0) return -1;
            left = binary(kind, left, right);
            if (left < 0) return -1;
        }
        return left;
    }

    int parse_concat()
    {
        int left = parse_add();
        if (left < 0) return -1;
        while (!error_) {
            spaces();
            if (position_ >= length_ || source_[position_] != '&') break;
            ++position_;
            int right = parse_add();
            if (right < 0) return -1;
            left = binary(NodeConcat, left, right);
            if (left < 0) return -1;
        }
        return left;
    }

    int parse_add()
    {
        int left = parse_multiply();
        if (left < 0) return -1;
        while (!error_) {
            spaces();
            if (position_ >= length_ || (source_[position_] != '+' && source_[position_] != '-')) break;
            char operation = source_[position_++];
            int right = parse_multiply();
            if (right < 0) return -1;
            left = binary(operation == '+' ? NodeAdd : NodeSubtract, left, right);
            if (left < 0) return -1;
        }
        return left;
    }

    int parse_multiply()
    {
        int left = parse_power();
        if (left < 0) return -1;
        while (!error_) {
            spaces();
            if (position_ >= length_ || (source_[position_] != '*' && source_[position_] != '/')) break;
            char operation = source_[position_++];
            int right = parse_power();
            if (right < 0) return -1;
            left = binary(operation == '*' ? NodeMultiply : NodeDivide, left, right);
            if (left < 0) return -1;
        }
        return left;
    }

    int parse_power()
    {
        int left = parse_percent();
        while (left >= 0) {
            spaces();
            if (position_ >= length_ || source_[position_] != '^') break;
            ++position_;
            int right = parse_percent();
            if (right < 0) return -1;
            left = binary(NodePower, left, right);
        }
        return left;
    }

    int parse_percent()
    {
        int child = parse_unary();
        while (child >= 0) {
            spaces();
            if (position_ >= length_ || source_[position_] != '%') break;
            ++position_;
            Node node;
            node.kind = NodePercent;
            node.left = child;
            child = add(static_cast<Node &&>(node));
        }
        return child;
    }

    int parse_unary()
    {
        spaces();
        if (position_ < length_ && (source_[position_] == '+' || source_[position_] == '-')) {
            if (++nesting_ > 128) { error_ = "#VALUE!"; return -1; }
            char operation = source_[position_++];
            int child = parse_unary();
            --nesting_;
            if (child < 0) return -1;
            Node node;
            node.kind = operation == '+' ? NodeUnaryPlus : NodeUnaryMinus;
            node.left = child;
            return add(static_cast<Node &&>(node));
        }
        return parse_primary();
    }

    static FunctionKind find_function(const char *name)
    {
        for (unsigned i = 1; i < FunctionEnd; ++i)
            if (equal_name(name, functions[i].info.name)) return static_cast<FunctionKind>(i);
        return FunctionUnknown;
    }

    int parse_function(const char *name)
    {
        ++position_; // opening parenthesis
        if (++nesting_ > 128) { error_ = "#VALUE!"; return -1; }
        Node node;
        node.kind = NodeFunction;
        node.function = find_function(name);
        int function_index = add(static_cast<Node &&>(node));
        if (function_index < 0) { --nesting_; return -1; }
        spaces();
        if (position_ < length_ && source_[position_] == ')') {
            ++position_;
            --nesting_;
            return function_index;
        }
        int previous = -1;
        while (!error_) {
            FunctionKind kind = nodes_[static_cast<size_t>(function_index)].function;
            unsigned index = nodes_[static_cast<size_t>(function_index)].argument_count;
            bool optional = (kind == FunctionXLookup && index >= 3) ||
                            (kind == FunctionIndex && index >= 1) ||
                            (kind == FunctionWeekday && index == 1) ||
                            (kind >= FunctionPMT && kind <= FunctionFV && index >= 3);
            int argument;
            if (optional && position_ < length_ && (source_[position_] == ',' || source_[position_] == ')')) {
                Node empty;
                empty.kind = NodeMissing;
                argument = add(static_cast<Node &&>(empty));
            } else {
                argument = parse_comparison();
            }
            if (argument < 0) break;
            if (previous < 0) nodes_[static_cast<size_t>(function_index)].first_argument = argument;
            else nodes_[static_cast<size_t>(previous)].next = argument;
            previous = argument;
            ++nodes_[static_cast<size_t>(function_index)].argument_count;
            spaces();
            if (position_ >= length_) { error_ = "#VALUE!"; break; }
            if (source_[position_] == ')') { ++position_; break; }
            if (source_[position_] != ',') { error_ = "#VALUE!"; break; }
            ++position_;
            spaces();
            if (position_ >= length_) {
                error_ = "#VALUE!";
                break;
            }
        }
        --nesting_;
        return error_ ? -1 : function_index;
    }

    int parse_text()
    {
        ++position_;
        Builder builder;
        bool closed = false;
        while (position_ < length_) {
            if (source_[position_] == '"') {
                if (position_ + 1 < length_ && source_[position_ + 1] == '"') {
                    if (!builder.append("\"", 1)) { error_ = "#NUM!"; return -1; }
                    position_ += 2;
                    continue;
                }
                ++position_;
                closed = true;
                break;
            }
            if (!builder.append(source_ + position_, 1)) { error_ = "#NUM!"; return -1; }
            ++position_;
        }
        if (!closed) { error_ = "#VALUE!"; return -1; }
        Node node;
        node.kind = NodeText;
        if (!builder.finish(node.text)) { error_ = "#NUM!"; return -1; }
        return add(static_cast<Node &&>(node));
    }

    int parse_error_literal()
    {
        static const char *errors[] = { "#DIV/0!", "#VALUE!", "#NAME?", "#NUM!", "#N/A", "#CYCLE!" };
        for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
            size_t size = strlen(errors[i]);
            if (position_ + size <= length_ && !memcmp(source_ + position_, errors[i], size)) {
                Node node;
                node.kind = NodeError;
                if (!node.text.set(errors[i])) { error_ = "#NUM!"; return -1; }
                position_ += size;
                return add(static_cast<Node &&>(node));
            }
        }
        return -1;
    }

    int parse_primary()
    {
        spaces();
        if (position_ >= length_) { error_ = "#VALUE!"; return -1; }
        char c = source_[position_];
        if (c == '(') {
            if (++nesting_ > 128) { error_ = "#VALUE!"; return -1; }
            ++position_;
            int value = parse_comparison();
            spaces();
            if (value < 0 || position_ >= length_ || source_[position_] != ')') error_ = "#VALUE!";
            else ++position_;
            --nesting_;
            return error_ ? -1 : value;
        }
        if (c == '"') return parse_text();
        if (c == '#') {
            int error = parse_error_literal();
            if (error >= 0) return error;
        }
        if (ascii_digit(c) || (c == '.' && position_ + 1 < length_ && ascii_digit(source_[position_ + 1]))) {
            errno = 0;
            char *end = nullptr;
            double number = strtod(source_ + position_, &end);
            if (end == source_ + position_ || errno == ERANGE || !isfinite(number)) {
                error_ = "#NUM!";
                return -1;
            }
            position_ = static_cast<size_t>(end - source_);
            Node node;
            node.kind = NodeNumber;
            node.number = number;
            return add(static_cast<Node &&>(node));
        }

        // Function identifiers can look like out-of-grid A1-style addresses
        // (for example LOG10). Resolve the call syntax before reference syntax
        // so unsupported functions report #NAME? instead of #REF!.
        if (ascii_alpha(c) || c == '_' || static_cast<unsigned char>(c) >= 0x80) {
            size_t name_end = position_;
            while (name_end < length_ && name_character(static_cast<unsigned char>(source_[name_end])))
                ++name_end;
            size_t call = name_end;
            while (call < length_ && (source_[call] == ' ' || source_[call] == '\t' ||
                                      source_[call] == '\r' || source_[call] == '\n')) ++call;
            if (call < length_ && source_[call] == '(') {
                char name[128];
                size_t size = name_end - position_;
                if (size + 1 > sizeof(name)) { error_ = "#NAME?"; return -1; }
                memcpy(name, source_ + position_, size);
                name[size] = 0;
                position_ = call;
                return parse_function(function_alias(name));
            }
        }

        if (c == '[') { error_ = "#REF!"; return -1; }
        if (c == '\'' || c == '$' || c == '#' || ascii_alpha(c) ||
            static_cast<unsigned char>(c) >= 0x80) {
            size_t reference_end = position_;
            RefLex first;
            if (parse_reference(source_, length_, reference_end, sheet_, &book_, first, true)) {
                Node node;
                if (reference_end < length_ && source_[reference_end] == ':') {
                    size_t last_end = reference_end + 1;
                    RefLex last;
                    uint32_t inherited_sheet = first.qualified ? first.sheet : sheet_;
                    if (!parse_reference(source_, length_, last_end, inherited_sheet,
                                         &book_, last, true)) {
                        error_ = "#REF!";
                        return -1;
                    }
                    node.kind = NodeRange;
                    node.reference = first;
                    Node endpoint;
                    endpoint.kind = NodeReference;
                    endpoint.reference = last;
                    endpoint.next = -1;
                    int end_id = add(static_cast<Node &&>(endpoint));
                    if (end_id < 0) return -1;
                    node.left = end_id;
                    position_ = last_end;
                } else {
                    node.kind = NodeReference;
                    node.reference = first;
                    position_ = reference_end;
                }
                return add(static_cast<Node &&>(node));
            }
        }

        if (ascii_alpha(c) || c == '_' || static_cast<unsigned char>(c) >= 0x80) {
            char name[128];
            size_t size = 0;
            while (position_ < length_ && name_character(static_cast<unsigned char>(source_[position_]))) {
                if (size + 1 >= sizeof(name)) { error_ = "#NAME?"; return -1; }
                name[size++] = source_[position_++];
            }
            name[size] = 0;
            spaces();
            if (position_ < length_ && source_[position_] == '(')
                return parse_function(function_alias(name));
            if (equal_name(name, "TRUE") || equal_name(name, "FALSE")) {
                Node node;
                node.kind = NodeBoolean;
                node.number = equal_name(name, "TRUE") ? 1.0 : 0.0;
                return add(static_cast<Node &&>(node));
            }
            error_ = "#NAME?";
            return -1;
        }
        error_ = "#VALUE!";
        return -1;
    }

public:
    Parser(Workbook &book, uint32_t sheet, const char *source, Array<Node> &nodes)
        : book_(book), sheet_(sheet), source_(source), length_(strlen(source)), nodes_(nodes) {}

    int parse()
    {
        int root = parse_comparison();
        spaces();
        if (root < 0 || position_ != length_) {
            if (!error_) error_ = "#VALUE!";
            return -1;
        }
        return root;
    }
    const char *error() const { return error_ ? error_ : "#VALUE!"; }
};

struct EvalValue {
    Value value;
    bool is_range = false;
    bool from_reference = false;
    bool omitted = false;
    RefLex first, last;
};

static EvalValue scalar(Value value)
{
    EvalValue result;
    result.value = static_cast<Value &&>(value);
    return result;
}

static EvalValue failure(const char *message)
{
    Value value = Value::failure(message);
    if (value.kind != ValueKind::Error) value.kind = ValueKind::Error;
    return scalar(static_cast<Value &&>(value));
}

static bool is_error(const EvalValue &value)
{
    return !value.is_range && value.value.kind == ValueKind::Error;
}

static bool is_cycle(const Value &value)
{
    return value.kind == ValueKind::Error && value.text == "#CYCLE!";
}

static bool parse_text_number(const char *text, double &number)
{
    if (!text) return false;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') ++text;
    if (!*text) return false;
    errno = 0;
    char *end = nullptr;
    double parsed = strtod(text, &end);
    if (end == text || errno == ERANGE || !isfinite(parsed)) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    if (*end) return false;
    number = parsed;
    return true;
}

static bool number_value(const Value &value, double &number)
{
    switch (value.kind) {
    case ValueKind::Number: number = value.number; return true;
    case ValueKind::Boolean: number = equal_name(value.text.c_str(), "TRUE") ? 1.0 : 0.0; return true;
    case ValueKind::Empty: number = 0; return true;
    case ValueKind::Text: return parse_text_number(value.text.c_str(), number);
    case ValueKind::Error: return false;
    }
    return false;
}

static bool truth_value(const Value &value, bool &result)
{
    switch (value.kind) {
    case ValueKind::Empty: result = false; return true;
    case ValueKind::Number: result = value.number != 0.0; return true;
    case ValueKind::Boolean: result = equal_name(value.text.c_str(), "TRUE"); return true;
    case ValueKind::Text:
        if (equal_name(value.text.c_str(), "FALSE") || value.text == "0" || value.text.empty())
            result = false;
        else result = true;
        return true;
    case ValueKind::Error: return false;
    }
    return false;
}

static bool logical_value(const Value &value, bool &result)
{
    if (value.kind != ValueKind::Text) return truth_value(value, result);
    if (equal_name(value.text.c_str(), "TRUE")) { result = true; return true; }
    if (equal_name(value.text.c_str(), "FALSE")) { result = false; return true; }
    return false;
}

static EvalValue boolean_result(bool result)
{
    Value value = Value::boolean(result);
    return value.kind == ValueKind::Boolean ? scalar(static_cast<Value &&>(value)) : failure("#NUM!");
}

static EvalValue numeric_result(long double result)
{
    return isfinite(result) && fabsl(result) <= DBL_MAX ?
        scalar(Value::numeric(static_cast<double>(result))) : failure("#NUM!");
}

static bool append_value_text(Builder &builder, const Value &value)
{
    switch (value.kind) {
    case ValueKind::Empty: return true;
    case ValueKind::Text: return builder.append(value.text.c_str(), value.text.size());
    case ValueKind::Boolean: return builder.append(value.text.c_str());
    case ValueKind::Error: return builder.append(value.text.c_str(), value.text.size());
    case ValueKind::Number: {
        char digits[64];
        int written = snprintf(digits, sizeof(digits), "%.15g", value.number);
        return written > 0 && static_cast<size_t>(written) < sizeof(digits) &&
            builder.append(digits, static_cast<size_t>(written));
    }
    }
    return false;
}

static EvalValue text_result(const char *bytes, size_t size)
{
    Value value;
    value.kind = ValueKind::Text;
    if (size > MaxTextBytes || (size && !value.text.set(bytes, size))) return failure("#VALUE!");
    return scalar(static_cast<Value &&>(value));
}

static size_t next_character(const char *bytes, size_t size, size_t offset)
{
    if (offset < size) ++offset;
    while (offset < size && (static_cast<unsigned char>(bytes[offset]) & 0xc0) == 0x80)
        ++offset;
    return offset;
}

static size_t count_characters(const char *bytes, size_t size)
{
    size_t count = 0;
    for (size_t offset = 0; offset < size; offset = next_character(bytes, size, offset)) ++count;
    return count;
}

static size_t character_offset(const char *bytes, size_t size, size_t count)
{
    size_t offset = 0;
    while (offset < size && count) {
        offset = next_character(bytes, size, offset);
        --count;
    }
    return offset;
}

static int compare_bytes_case_insensitive(const char *left, const char *right)
{
    while (*left && *right) {
        int a = static_cast<unsigned char>(ascii_lower(*left));
        int b = static_cast<unsigned char>(ascii_lower(*right));
        if (a != b) return a < b ? -1 : 1;
        ++left;
        ++right;
    }
    if (*left) return 1;
    if (*right) return -1;
    return 0;
}

static int compare_values(const Value &left, const Value &right)
{
    double left_number, right_number;
    bool left_numeric = number_value(left, left_number);
    bool right_numeric = number_value(right, right_number);
    if (left_numeric && right_numeric)
        return left_number < right_number ? -1 : (left_number > right_number ? 1 : 0);
    if (left.kind == ValueKind::Text && right.kind == ValueKind::Text)
        return compare_bytes_case_insensitive(left.text.c_str(), right.text.c_str());
    static const int order[] = { 0, 1, 2, 3, 4 };
    int l = order[static_cast<unsigned>(left.kind)];
    int r = order[static_cast<unsigned>(right.kind)];
    if (l != r) return l < r ? -1 : 1;
    return 0;
}

static EvalValue apply_binary(NodeKind kind, const EvalValue &left, const EvalValue &right)
{
    if (left.is_range || right.is_range) return failure("#VALUE!");
    if (left.value.kind == ValueKind::Error) return left;
    if (right.value.kind == ValueKind::Error) return right;
    if (kind == NodeConcat) {
        Builder builder;
        if (!append_value_text(builder, left.value) || !append_value_text(builder, right.value))
            return failure("#NUM!");
        Text joined;
        if (!builder.finish(joined)) return failure("#NUM!");
        Value value = Value::string(joined.c_str());
        if (value.kind != ValueKind::Text) return failure("#NUM!");
        return scalar(static_cast<Value &&>(value));
    }
    if (kind == NodeEqual || kind == NodeNotEqual || kind == NodeLess ||
        kind == NodeLessEqual || kind == NodeGreater || kind == NodeGreaterEqual) {
        int compare = compare_values(left.value, right.value);
        bool result = kind == NodeEqual ? compare == 0 :
            kind == NodeNotEqual ? compare != 0 :
            kind == NodeLess ? compare < 0 :
            kind == NodeLessEqual ? compare <= 0 :
            kind == NodeGreater ? compare > 0 : compare >= 0;
        Value value = Value::boolean(result);
        if (value.kind != ValueKind::Boolean) return failure("#NUM!");
        return scalar(static_cast<Value &&>(value));
    }
    double a, b;
    if (!number_value(left.value, a) || !number_value(right.value, b)) return failure("#VALUE!");
    double result = 0;
    switch (kind) {
    case NodeAdd: result = a + b; break;
    case NodeSubtract: result = a - b; break;
    case NodeMultiply: result = a * b; break;
    case NodeDivide:
        if (b == 0.0) return failure("#DIV/0!");
        result = a / b;
        break;
    case NodePower:
        if (a == 0.0 && b < 0.0) return failure("#DIV/0!");
        if (a == 0.0 && b == 0.0) return failure("#NUM!");
        result = pow(a, b);
        break;
    default: return failure("#VALUE!");
    }
    if (!isfinite(result)) return failure("#NUM!");
    return scalar(Value::numeric(result));
}

static Value plain_cell_value(Cell &cell, uint64_t revision)
{
    if (cell.input.empty()) return Value{};
    if (cell.literal) {
        Value text = Value::string(cell.input.c_str());
        if (text.kind != ValueKind::Text) text.kind = ValueKind::Error;
        return text;
    }
    const char *input = cell.input.c_str();
    if (equal_name(input, "TRUE")) {
        Value value = Value::boolean(true);
        if (value.kind != ValueKind::Boolean) value.kind = ValueKind::Error;
        return value;
    }
    if (equal_name(input, "FALSE")) {
        Value value = Value::boolean(false);
        if (value.kind != ValueKind::Boolean) value.kind = ValueKind::Error;
        return value;
    }
    double number;
    if (parse_text_number(input, number)) return Value::numeric(number);
    (void)revision;
    Value text = Value::string(input);
    if (text.kind != ValueKind::Text) text.kind = ValueKind::Error;
    return text;
}

enum FrameKind : uint8_t { FrameCell, FrameExpression };

struct CellVector {
    uint32_t sheet = 0;
    int row = 0, column = 0, row_step = 0, column_step = 0;
    RefLex reference(int index) const
    {
        RefLex result;
        result.valid = true;
        result.sheet = sheet;
        result.row = row + index * row_step;
        result.col = column + index * column_step;
        return result;
    }
};

struct LookupState {
    CellVector search, result;
    Value best;
    int next = 0, length = 0, best_index = -1, direction = 1, mode = 0;
    int fallback_argument = -1;
};

enum LookupStage : uint8_t { LookupNext = 50, LookupProbe, LookupResult, LookupFallback };

struct Criterion {
    enum Operation : uint8_t { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual } operation = Equal;
    Value target;
    bool wildcard = false;
};

struct ArgumentGrid {
    uint32_t sheet = 0;
    int row = 0, column = 0, rows = 1, columns = 1;
    size_t argument = 0;

    RefLex reference(int index) const
    {
        RefLex result;
        result.valid = true;
        result.sheet = sheet;
        result.row = row + index / columns;
        result.col = column + index % columns;
        return result;
    }
};

struct ConditionalTest {
    ArgumentGrid grid;
    Criterion criterion;
};

struct ConditionalState {
    Array<ConditionalTest> tests;
    ArgumentGrid output;
    bool count_only = false;
    int position = 0, cells = 0;
    size_t test = 0;
    long double sum = 0;
    void next_cell() { ++position; test = 0; }
};

enum ConditionalStage : uint8_t { ConditionalNext = 30, ConditionalCompare, ConditionalOutput };

struct EvalFrame {
    FrameKind kind = FrameExpression;
    int node = -1;
    Cell *cell = nullptr;
    bool waiting = false;
    uint8_t stage = 0;
    EvalValue first, second;
    Array<EvalValue> arguments;
    int next_argument = -1;
    size_t argument_index = 0;
    int range_row = 0, range_col = 0;
    int range_last_row = -1, range_last_col = -1;
    bool range_active = false;
    double aggregate_sum = 0, aggregate_min = 0, aggregate_max = 0;
    uint64_t aggregate_count = 0;
    bool aggregate_has_value = false;
    long double discount_per_period = 1, cashflow_discount = 1, discounted_sum = 0;
    Array<char> aggregate_text;
    ConditionalState conditional;
    LookupState lookup;
};

struct PendingInput {
    Cell *cell = nullptr;
    Text input;
};

enum RequestKind : uint8_t { RequestReady, RequestPushed };

static bool append_frame(Array<EvalFrame> &frames, EvalFrame &&frame)
{
    return frames.push(static_cast<EvalFrame &&>(frame));
}

static RequestKind request_reference(Workbook &book, const RefLex &reference,
                                     Array<Node> &nodes, Array<EvalFrame> &frames,
                                     EvalValue &ready)
{
    if (!reference.valid || !reference.sheet || reference.row < 0 ||
        reference.row >= MaxRows || reference.col < 0 || reference.col >= MaxCols) {
        ready = failure("#REF!");
        return RequestReady;
    }
    Sheet *sheet = book.sheet(reference.sheet);
    if (!sheet) {
        ready = failure("#REF!");
        return RequestReady;
    }
    Cell *cell = sheet->get(reference.row, reference.col);
    if (!cell) {
        ready = scalar(Value{});
        return RequestReady;
    }
    if (cell->evaluating) {
        ready = failure("#CYCLE!");
        return RequestReady;
    }
    if (cell->calculated == book.revision) {
        ready = scalar(cell->result);
        return RequestReady;
    }
    if (cell->literal || cell->input.empty() || cell->input.c_str()[0] != '=') {
        cell->result = plain_cell_value(*cell, book.revision);
        cell->calculated = book.revision;
        ready = scalar(cell->result);
        return RequestReady;
    }

    Parser parser(book, sheet->id, cell->input.c_str() + 1, nodes);
    int root = parser.parse();
    if (root < 0) {
        cell->result = Value::failure(parser.error());
        if (cell->result.kind != ValueKind::Error) cell->result.kind = ValueKind::Error;
        cell->calculated = book.revision;
        ready = scalar(cell->result);
        return RequestReady;
    }
    cell->evaluating = 1;
    EvalFrame cell_frame;
    cell_frame.kind = FrameCell;
    cell_frame.cell = cell;
    cell_frame.waiting = true;
    if (!append_frame(frames, static_cast<EvalFrame &&>(cell_frame))) {
        cell->evaluating = 0;
        ready = failure("#NUM!");
        return RequestReady;
    }
    EvalFrame expression;
    expression.kind = FrameExpression;
    expression.node = root;
    if (!append_frame(frames, static_cast<EvalFrame &&>(expression))) {
        frames.erase(frames.size() - 1);
        cell->evaluating = 0;
        ready = failure("#NUM!");
        return RequestReady;
    }
    return RequestPushed;
}

static bool range_bounds(const EvalValue &value, RefLex &first, RefLex &last)
{
    if (!value.is_range || !value.first.valid || !value.last.valid ||
        value.first.sheet != value.last.sheet || value.first.sheet == 0) return false;
    first = value.first;
    last = value.last;
    if (first.row > last.row) { int swap = first.row; first.row = last.row; last.row = swap; }
    if (first.col > last.col) { int swap = first.col; first.col = last.col; last.col = swap; }
    return true;
}

static bool glob_match(const char *pattern, const char *text)
{
    const char *p = pattern, *s = text;
    const char *star = nullptr, *retry = nullptr;
    size_t size = strlen(text);
    while (*s) {
        if (*p == '?') {
            ++p;
            s = text + next_character(text, size, static_cast<size_t>(s - text));
            continue;
        }
        if (*p == '*') {
            star = p++;
            retry = s;
            continue;
        }
        const char *literal = p;
        if (*p == '~' && (p[1] == '*' || p[1] == '?' || p[1] == '~')) ++literal;
        if (ascii_lower(*literal) == ascii_lower(*s)) { p = literal + 1; ++s; continue; }
        if (star) {
            p = star + 1;
            retry = text + next_character(text, size, static_cast<size_t>(retry - text));
            s = retry;
            continue;
        }
        return false;
    }
    while (*p == '*') ++p;
    return !*p;
}

static bool make_criterion(const Value &value, Criterion &criterion)
{
    if (value.kind == ValueKind::Error) return false;
    if (value.kind == ValueKind::Number || value.kind == ValueKind::Boolean || value.kind == ValueKind::Empty) {
        criterion.target = value;
        return true;
    }
    const char *text = value.text.c_str();
    const char *body = text;
    if (!strncmp(text, ">=", 2)) { criterion.operation = Criterion::GreaterEqual; body += 2; }
    else if (!strncmp(text, "<=", 2)) { criterion.operation = Criterion::LessEqual; body += 2; }
    else if (!strncmp(text, "<>", 2)) { criterion.operation = Criterion::NotEqual; body += 2; }
    else if (*text == '>') { criterion.operation = Criterion::Greater; ++body; }
    else if (*text == '<') { criterion.operation = Criterion::Less; ++body; }
    else if (*text == '=') { criterion.operation = Criterion::Equal; ++body; }
    double number;
    if (parse_text_number(body, number)) criterion.target = Value::numeric(number);
    else {
        criterion.target = Value::string(body);
        if (criterion.target.kind != ValueKind::Text) return false;
    }
    for (const char *p = body; *p; ++p)
        if (*p == '*' || *p == '?' || *p == '~') criterion.wildcard = true;
    return true;
}

static bool criterion_matches(const Value &candidate, const Criterion &criterion)
{
    if (candidate.kind == ValueKind::Error) return false;
    if (criterion.operation == Criterion::Equal || criterion.operation == Criterion::NotEqual) {
        const bool equal = criterion.operation == Criterion::Equal;
        if (criterion.wildcard) {
            const bool matches = candidate.kind == ValueKind::Text &&
                glob_match(criterion.target.text.c_str(), candidate.text.c_str());
            return matches == equal;
        }
        if (criterion.target.kind == ValueKind::Text && criterion.target.text.empty()) {
            const bool blank = candidate.kind == ValueKind::Empty ||
                (candidate.kind == ValueKind::Text && candidate.text.empty());
            return blank == equal;
        }
    }
    if (criterion.target.kind == ValueKind::Number && candidate.kind == ValueKind::Text) {
        double parsed;
        if (!parse_text_number(candidate.text.c_str(), parsed)) return false;
        Value numeric_candidate = Value::numeric(parsed);
        int numeric_compare = compare_values(numeric_candidate, criterion.target);
        switch (criterion.operation) {
        case Criterion::Equal: return numeric_compare == 0;
        case Criterion::NotEqual: return numeric_compare != 0;
        case Criterion::Less: return numeric_compare < 0;
        case Criterion::LessEqual: return numeric_compare <= 0;
        case Criterion::Greater: return numeric_compare > 0;
        case Criterion::GreaterEqual: return numeric_compare >= 0;
        }
    }
    const int comparison = compare_values(candidate, criterion.target);
    switch (criterion.operation) {
    case Criterion::Equal: return comparison == 0;
    case Criterion::NotEqual: return comparison != 0;
    case Criterion::Less: return comparison < 0;
    case Criterion::LessEqual: return comparison <= 0;
    case Criterion::Greater: return comparison > 0;
    case Criterion::GreaterEqual: return comparison >= 0;
    }
    return false;
}

static bool aggregate_feed(EvalFrame &frame, FunctionKind function,
                           const Value &value, bool from_range, EvalValue &error)
{
    if (function == FunctionCountBlank) {
        if (is_cycle(value)) { error = scalar(value); return false; }
        if (value.kind == ValueKind::Empty ||
            (value.kind == ValueKind::Text && value.text.empty())) ++frame.aggregate_count;
        return true;
    }
    if (function == FunctionCountA) {
        if (value.kind != ValueKind::Empty) ++frame.aggregate_count;
        return true;
    }
    if (function == FunctionCount) {
        if (value.kind == ValueKind::Number) ++frame.aggregate_count;
        return true;
    }
    if (function == FunctionNPV) {
        if (is_cycle(value) || (!from_range && value.kind == ValueKind::Error && value.text == "#REF!")) {
            error = scalar(value);
            return false;
        }
        if (value.kind != ValueKind::Number) return true;
        frame.cashflow_discount *= frame.discount_per_period;
        if (value.number) frame.discounted_sum += value.number * frame.cashflow_discount;
        if (!isfinite(frame.discounted_sum)) { error = failure("#NUM!"); return false; }
        return true;
    }
    if (value.kind == ValueKind::Error) { error = scalar(value); return false; }
    if (function == FunctionAnd || function == FunctionOr || function == FunctionXor) {
        if (value.kind == ValueKind::Empty || (from_range && value.kind == ValueKind::Text))
            return true;
        bool logical;
        if (!logical_value(value, logical)) { error = failure("#VALUE!"); return false; }
        frame.aggregate_has_value = true;
        ++frame.aggregate_count;
        if (logical) frame.aggregate_sum += 1;
        return true;
    }
    if (function == FunctionConcat) {
        Builder text;
        if (!append_value_text(text, value)) { error = failure("#NUM!"); return false; }
        size_t previous = frame.aggregate_text.size();
        if (text.size > MaxTextBytes - previous) { error = failure("#VALUE!"); return false; }
        if (text.size && !frame.aggregate_text.resize(previous + text.size)) {
            error = failure("#NUM!");
            return false;
        }
        if (text.size) memcpy(frame.aggregate_text.data() + previous, text.bytes, text.size);
        return true;
    }
    if (value.kind == ValueKind::Empty || value.kind == ValueKind::Text) return true;
    double number;
    if (value.kind == ValueKind::Boolean) {
        if (from_range) return true;
        number = value.number != 0 ? 1.0 : 0.0;
    } else if (value.kind == ValueKind::Number) number = value.number;
    else return true;
    if (function == FunctionProduct) {
        frame.aggregate_sum = frame.aggregate_has_value ? frame.aggregate_sum * number : number;
    } else {
        frame.aggregate_sum += number;
    }
    if (!frame.aggregate_has_value) {
        frame.aggregate_min = frame.aggregate_max = number;
        frame.aggregate_has_value = true;
    } else {
        if (number < frame.aggregate_min) frame.aggregate_min = number;
        if (number > frame.aggregate_max) frame.aggregate_max = number;
    }
    ++frame.aggregate_count;
    if (!isfinite(frame.aggregate_sum)) { error = failure("#NUM!"); return false; }
    return true;
}

static EvalValue finish_aggregate(const EvalFrame &frame, FunctionKind function)
{
    switch (function) {
    case FunctionSum: case FunctionProduct: return scalar(Value::numeric(frame.aggregate_sum));
    case FunctionNPV: return numeric_result(frame.discounted_sum);
    case FunctionAverage:
        if (!frame.aggregate_count) return failure("#DIV/0!");
        return scalar(Value::numeric(frame.aggregate_sum / static_cast<double>(frame.aggregate_count)));
    case FunctionMin: return scalar(Value::numeric(frame.aggregate_has_value ? frame.aggregate_min : 0));
    case FunctionMax: return scalar(Value::numeric(frame.aggregate_has_value ? frame.aggregate_max : 0));
    case FunctionCount: case FunctionCountA: case FunctionCountBlank:
        return scalar(Value::numeric(static_cast<double>(frame.aggregate_count)));
    case FunctionAnd: case FunctionOr: case FunctionXor: {
        if (!frame.aggregate_count) return failure("#VALUE!");
        auto true_count = static_cast<uint64_t>(frame.aggregate_sum);
        return boolean_result(function == FunctionAnd ? true_count == frame.aggregate_count :
                              function == FunctionOr ? true_count != 0 : true_count % 2 != 0);
    }
    case FunctionConcat: return text_result(frame.aggregate_text.data(), frame.aggregate_text.size());
    default: return failure("#VALUE!");
    }
}

static bool next_range_position(int &row, int &col, int first_col,
                                int last_row, int last_col)
{
    if (col < last_col) { ++col; return true; }
    if (row < last_row) { ++row; col = first_col; return true; }
    return false;
}

static EvalValue unary_result(NodeKind kind, const EvalValue &child)
{
    if (child.is_range) return failure("#VALUE!");
    if (child.value.kind == ValueKind::Error) return child;
    double number;
    if (!number_value(child.value, number)) return failure("#VALUE!");
    if (kind == NodeUnaryMinus) number = -number;
    if (kind == NodePercent) number /= 100;
    return isfinite(number) ? scalar(Value::numeric(number)) : failure("#NUM!");
}

static EvalValue round_number(FunctionKind function, double number, double places)
{
    places = trunc(places);
    if (places < -308 || places > 308) return failure("#NUM!");
    double scale = pow(10.0, places);
    double scaled = fabs(number) * scale;
    // Rounding finer than the representable precision leaves the value unchanged.
    if (scaled >= 0x1p52) return scalar(Value::numeric(number));
    if (!scaled && number && function == FunctionRoundUp)
        return numeric_result(copysign(1 / scale, number));
    double result;
    if (function == FunctionRoundUp || function == FunctionRoundDown || function == FunctionTrunc) {
        double nearest = round(scaled);
        if (nearest && nextafter(scaled, nearest) == nearest) scaled = nearest;
        result = function == FunctionRoundUp ? ceil(scaled) : floor(scaled);
    } else {
        // A decimal half can land one representable double below the tie.
        double next = nextafter(scaled, INFINITY);
        if (scaled - floor(scaled) < 0.5 && next - floor(scaled) == 0.5)
            scaled = next;
        result = round(scaled);
    }
    return numeric_result(copysign(result / scale, number));
}

static EvalValue call_numeric_function(FunctionKind function, const Array<EvalValue> &arguments)
{
    if (function == FunctionPi) return scalar(Value::numeric(acos(-1.0)));
    double first, second = 0;
    if (!number_value(arguments[0].value, first) ||
        (arguments.size() == 2 && !number_value(arguments[1].value, second))) return failure("#VALUE!");
    switch (function) {
    case FunctionAbs: return scalar(Value::numeric(fabs(first)));
    case FunctionRound: case FunctionRoundUp: case FunctionRoundDown: case FunctionTrunc:
        return round_number(function, first, second);
    case FunctionInt: return scalar(Value::numeric(floor(first)));
    case FunctionMod: {
        if (!second) return failure("#DIV/0!");
        double remainder = fmod(first, second);
        if (remainder && signbit(remainder) != signbit(second)) remainder += second;
        return numeric_result(remainder);
    }
    case FunctionPower: return apply_binary(NodePower, arguments[0], arguments[1]);
    case FunctionSqrt: return numeric_result(sqrt(first));
    case FunctionSign: return scalar(Value::numeric(first < 0 ? -1 : first > 0 ? 1 : 0));
    case FunctionExp: return numeric_result(exp(first));
    case FunctionLn: return numeric_result(log(first));
    case FunctionLog10: return numeric_result(log10(first));
    case FunctionQuotient:
        if (!second) return failure("#DIV/0!");
        return numeric_result(trunc(first / second));
    default: return failure("#VALUE!");
    }
}

static EvalValue call_annuity_function(FunctionKind function, const Array<EvalValue> &arguments)
{
    double inputs[5] = {};
    for (size_t i = 0; i < arguments.size(); ++i)
        if (!number_value(arguments[i].value, inputs[i])) return failure("#VALUE!");
    const long double rate = inputs[0], periods = inputs[1];
    const long double amount = inputs[2], balance = inputs[3], timing = inputs[4];
    if (rate <= -1 || periods < 0 || (timing != 0 && timing != 1)) return failure("#NUM!");
    if (!periods) return function == FunctionPMT ? failure("#DIV/0!") : numeric_result(-balance);

    // Use expm1 to keep the annuity factor accurate at rates near zero.
    // PMT uses the form whose exponential is at most one.
    const long double exponent = periods * log1pl(rate);
    const long double adjustment = 1 + rate * timing;
    const bool present = function == FunctionPV || (function == FunctionPMT && exponent >= 0);
    const long double growth_exponent = present ? -exponent : exponent;
    const long double growth = expl(growth_exponent);
    if (growth_exponent > 1 && amount && balance) {
        // Combine the coefficients before applying large growth. An exact
        // interest-only payment leaves the same balance for every period.
        const long double fixed = (present ? -amount : amount) * adjustment / rate;
        const long double coefficient = balance + fixed;
        return numeric_result(coefficient ? fmal(-coefficient, growth, fixed) : fixed);
    }
    const long double annuity = !rate ? periods :
        (present ? -expm1l(growth_exponent) : expm1l(growth_exponent)) / rate * adjustment;
    if (function == FunctionPMT) {
        const long double total = present ? amount + balance * growth : balance + amount * growth;
        return numeric_result(-total / annuity);
    }
    const long double payments = amount ? amount * annuity : 0;
    const long double terminal = balance ? balance * growth : 0;
    return numeric_result(-payments - terminal);
}

static bool text_count(const Value &value, size_t &count)
{
    double number;
    if (!number_value(value, number) || number < 0) return false;
    static constexpr size_t maximum = SIZE_MAX / 2;
    count = number > static_cast<double>(maximum) ? maximum : static_cast<size_t>(number);
    return true;
}

static EvalValue call_text_function(FunctionKind function, const Array<EvalValue> &arguments)
{
    if (function == FunctionValue) {
        double number;
        return number_value(arguments[0].value, number) ?
            scalar(Value::numeric(number)) : failure("#VALUE!");
    }
    Builder first;
    if (!append_value_text(first, arguments[0].value)) return failure("#NUM!");
    const char *bytes = first.bytes ? first.bytes : "";
    size_t size = first.size;
    if (function == FunctionLen) return scalar(Value::numeric(count_characters(bytes, size)));
    if (function == FunctionLeft || function == FunctionRight || function == FunctionMid) {
        size_t count = 1, start = 0;
        if (function == FunctionMid) {
            if (!text_count(arguments[1].value, start) || !start ||
                !text_count(arguments[2].value, count)) return failure("#VALUE!");
            --start;
        } else {
            if (arguments.size() == 2 && !text_count(arguments[1].value, count))
                return failure("#VALUE!");
            if (function == FunctionRight) {
                size_t length = count_characters(bytes, size);
                start = length > count ? length - count : 0;
            }
        }
        size_t from = character_offset(bytes, size, start);
        size_t length = character_offset(bytes + from, size - from, count);
        return text_result(bytes + from, length);
    }
    if (function == FunctionExact || function == FunctionFind) {
        Builder second;
        if (!append_value_text(second, arguments[1].value)) return failure("#NUM!");
        const char *other = second.bytes ? second.bytes : "";
        if (function == FunctionExact) return boolean_result(!strcmp(bytes, other));
        size_t start = 1;
        if (arguments.size() == 3 && (!text_count(arguments[2].value, start) || !start))
            return failure("#VALUE!");
        if (start > count_characters(other, second.size) + (first.size == 0 ? 1 : 0))
            return failure("#VALUE!");
        size_t offset = character_offset(other, second.size, start - 1);
        const char *match = strstr(other + offset, bytes);
        if (!match) return failure("#VALUE!");
        return scalar(Value::numeric(1 + count_characters(other, static_cast<size_t>(match - other))));
    }
    if (function == FunctionRept) {
        size_t count;
        if (!text_count(arguments[1].value, count)) return failure("#VALUE!");
        if (!size || !count) return text_result("", 0);
        if (count > MaxTextBytes / size) return failure("#VALUE!");
        Builder repeat;
        for (size_t i = 0; i < count; ++i)
            if (!repeat.append(bytes, size)) return failure("#NUM!");
        return text_result(repeat.bytes, repeat.size);
    }
    if (function == FunctionTrim || function == FunctionClean) {
        Builder output;
        bool space = false;
        for (size_t i = 0; i < size; ++i) {
            if (function == FunctionClean && static_cast<unsigned char>(bytes[i]) < 32) continue;
            if (function == FunctionTrim && bytes[i] == ' ') {
                space = output.size != 0;
                continue;
            }
            if (space && !output.append(" ", 1)) return failure("#NUM!");
            if (!output.append(bytes + i, 1)) return failure("#NUM!");
            space = false;
        }
        return text_result(output.bytes, output.size);
    }
    return failure("#VALUE!");
}

static bool parse_iso_date(const Value &value, double &serial)
{
    const char *text = value.text.c_str();
    if (value.kind != ValueKind::Text || value.text.size() != 10 || text[4] != '-' || text[7] != '-')
        return false;
    for (int index = 0; index < 10; ++index)
        if (index != 4 && index != 7 && (text[index] < '0' || text[index] > '9')) return false;
    const int year = (text[0] - '0') * 1000 + (text[1] - '0') * 100 +
                     (text[2] - '0') * 10 + text[3] - '0';
    const int month = (text[5] - '0') * 10 + text[6] - '0';
    const int day = (text[8] - '0') * 10 + text[9] - '0';
    if (year < 1900 || month < 1 || month > 12 || day < 1 || day > 31) return false;
    serial = static_cast<double>(date_serial(year, month, day));
    DateParts decoded{};
    return split_date(serial, decoded) && decoded.year == year && decoded.month == month && decoded.day == day;
}

static bool date_value(const Value &value, double &serial)
{
    return number_value(value, serial) || parse_iso_date(value, serial);
}

static bool parse_time_value(const Value &value, double &serial)
{
    const size_t size = value.text.size();
    const char *text = value.text.c_str();
    if (value.kind != ValueKind::Text || (size != 5 && size != 8) ||
        text[2] != ':' || (size == 8 && text[5] != ':')) return false;
    int fields[3] = {};
    for (size_t offset = 0; offset < size; offset += 3) {
        const int tens = text[offset] - '0', ones = text[offset + 1] - '0';
        if (tens < 0 || tens > 9 || ones < 0 || ones > 9) return false;
        fields[offset / 3] = tens * 10 + ones;
    }
    if (fields[0] >= 24 || fields[1] >= 60 || fields[2] >= 60) return false;
    const int seconds = fields[0] * 3600 + fields[1] * 60 + fields[2];
    serial = static_cast<double>(seconds) / SecondsPerDay;
    return true;
}

static EvalValue date_result(int64_t serial)
{
    if (serial < 0 || serial > LastDateSerial) return failure("#NUM!");
    return numeric_result(serial);
}

static EvalValue current_date_time(Workbook &book, bool date_only)
{
    if (book.clock_revision != book.revision) {
        book.clock_revision = book.revision;
        book.clock_serial = -1;
        const time_t now = time(nullptr);
        tm parts{};
        if (now != static_cast<time_t>(-1) && localtime_r(&now, &parts)) {
            const int64_t days = date_serial(parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday);
            const int seconds = parts.tm_hour * 3600 + parts.tm_min * 60 + (parts.tm_sec > 59 ? 59 : parts.tm_sec);
            if (days >= 0 && days <= LastDateSerial)
                book.clock_serial = static_cast<double>(days) + static_cast<double>(seconds) / SecondsPerDay;
        }
    }
    if (book.clock_serial < 0) return failure("#NUM!");
    return numeric_result(date_only ? floor(book.clock_serial) : book.clock_serial);
}

static EvalValue call_calendar_function(Workbook &book, FunctionKind function, const Array<EvalValue> &arguments)
{
    if (function == FunctionToday || function == FunctionNow)
        return current_date_time(book, function == FunctionToday);
    if (function == FunctionDateValue) {
        double parsed;
        return parse_iso_date(arguments[0].value, parsed) ? numeric_result(parsed) : failure("#VALUE!");
    }
    if (function == FunctionTimeValue) {
        double parsed;
        return parse_time_value(arguments[0].value, parsed) ? numeric_result(parsed) : failure("#VALUE!");
    }
    if (function == FunctionDate || function == FunctionTime) {
        int fields[3];
        for (size_t i = 0; i < 3; ++i) {
            double number;
            if (!number_value(arguments[i].value, number)) return failure("#VALUE!");
            number = trunc(number);
            if (number < INT_MIN || number > INT_MAX) return failure("#NUM!");
            fields[i] = static_cast<int>(number);
        }
        if (function == FunctionDate) {
            int year = fields[0];
            if (year < 0 || year > 9999) return failure("#NUM!");
            if (year < 1900) year += 1900;
            return date_result(date_serial(year, fields[1], fields[2]));
        }
        for (int field : fields)
            if (field < 0 || field > 32767) return failure("#NUM!");
        const int seconds = fields[0] * 3600 + fields[1] * 60 + fields[2];
        return numeric_result(static_cast<double>(seconds % SecondsPerDay) / SecondsPerDay);
    }

    double serial;
    if (function == FunctionHour || function == FunctionMinute || function == FunctionSecond) {
        const Value &value = arguments[0].value;
        if (!date_value(value, serial) && !parse_time_value(value, serial)) return failure("#VALUE!");
        int hours, minutes, seconds;
        if (!split_time(serial, hours, minutes, seconds)) return failure("#NUM!");
        if (function == FunctionHour) return numeric_result(hours);
        if (function == FunctionMinute) return numeric_result(minutes);
        return numeric_result(seconds);
    }
    if (!date_value(arguments[0].value, serial)) return failure("#VALUE!");
    DateParts date{};
    if (!split_date(serial, date)) return failure("#NUM!");
    if (function == FunctionYear) return numeric_result(date.year);
    if (function == FunctionMonth) return numeric_result(date.month);
    if (function == FunctionDay) return numeric_result(date.day);
    if (function == FunctionDays) {
        double start;
        if (!date_value(arguments[1].value, start)) return failure("#VALUE!");
        if (!split_date(start, date)) return failure("#NUM!");
        return numeric_result(serial - start);
    }

    double second = 1;
    if (arguments.size() > 1 && !arguments[1].omitted && !number_value(arguments[1].value, second))
        return failure("#VALUE!");
    second = trunc(second);
    if (function == FunctionWeekday) {
        const int sunday_based = (static_cast<int>(serial) + 6) % 7;
        if (second == 1) return numeric_result(sunday_based + 1);
        if (second == 2 || second == 3) return numeric_result((sunday_based + 6) % 7 + (second == 2));
        if (second >= 11 && second <= 17)
            return numeric_result((sunday_based + 17 - static_cast<int>(second)) % 7 + 1);
        return failure("#NUM!");
    }

    // More than 10,000 years in either direction is outside the supported date range.
    if (second < -120000 || second > 120000) return failure("#NUM!");
    const int target_month = date.month + static_cast<int>(second);
    const int64_t first = date_serial(date.year, target_month, 1);
    const int64_t last = date_serial(date.year, target_month + 1, 1) - 1;
    if (function == FunctionEOMonth) return date_result(last);
    const int64_t requested = first + (date.day > 0 ? date.day - 1 : 0);
    return date_result(requested < last ? requested : last);
}

static EvalValue call_scalar_function(Workbook &book, FunctionKind function, const Array<EvalValue> &arguments)
{
    if (function == FunctionNA) return failure("#N/A");
    if (function >= FunctionIsBlank && function <= FunctionIsNA) {
        const EvalValue &first = arguments[0];
        if (is_cycle(first.value)) return first;
        if (first.is_range) return failure("#VALUE!");
        ValueKind kind = first.value.kind;
        const bool na = kind == ValueKind::Error && first.value.text == "#N/A";
        switch (function) {
        case FunctionIsBlank: return boolean_result(kind == ValueKind::Empty);
        case FunctionIsNumber: return boolean_result(kind == ValueKind::Number);
        case FunctionIsText: return boolean_result(kind == ValueKind::Text);
        case FunctionIsLogical: return boolean_result(kind == ValueKind::Boolean);
        case FunctionIsError: return boolean_result(kind == ValueKind::Error);
        case FunctionIsErr: return boolean_result(kind == ValueKind::Error && !na);
        case FunctionIsNA: return boolean_result(na);
        default: return failure("#VALUE!");
        }
    }
    for (size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i].is_range) return failure("#VALUE!");
        if (is_error(arguments[i])) return arguments[i];
    }
    if (function == FunctionNot) {
        bool logical;
        return logical_value(arguments[0].value, logical) ? boolean_result(!logical) : failure("#VALUE!");
    }
    if (function >= FunctionLen && function <= FunctionValue)
        return call_text_function(function, arguments);
    if (function >= FunctionPMT && function <= FunctionFV)
        return call_annuity_function(function, arguments);
    if (function >= FunctionDate)
        return call_calendar_function(book, function, arguments);
    return call_numeric_function(function, arguments);
}

static bool valid_function_arity(FunctionKind function, unsigned count)
{
    const FunctionSpec &spec = functions[function];
    if (count < spec.minimum || count > spec.maximum) return false;
    switch (function) {
    case FunctionCountIfs: return count % 2 == 0;
    case FunctionSumIfs: case FunctionAverageIfs: case FunctionMinIfs: case FunctionMaxIfs:
        return count % 2 == 1;
    default: return true;
    }
}

static bool conditional_function(FunctionKind function)
{
    return function == FunctionCountIf || function == FunctionSumIf ||
        (function >= FunctionCountIfs && function <= FunctionMaxIfs);
}

static bool single_criterion(FunctionKind function)
{
    return function == FunctionCountIf || function == FunctionSumIf || function == FunctionAverageIf;
}

static bool conditional_range_argument(FunctionKind function, size_t index)
{
    if (single_criterion(function)) return index != 1;
    if (function == FunctionCountIfs) return index % 2 == 0;
    return index == 0 || index % 2 == 1;
}

static const char *conditional_grid(const EvalValue &argument, bool allow_scalar, ArgumentGrid &grid)
{
    if (!argument.is_range) return allow_scalar ? nullptr : "#VALUE!";
    RefLex first, last;
    if (!range_bounds(argument, first, last)) return "#REF!";
    grid.sheet = first.sheet;
    grid.row = first.row;
    grid.column = first.col;
    grid.rows = last.row - first.row + 1;
    grid.columns = last.col - first.col + 1;
    return nullptr;
}

static bool prepare_conditional(FunctionKind function, EvalFrame &frame, EvalValue &error)
{
    const auto &args = frame.arguments;
    auto &state = frame.conditional;
    const bool single = single_criterion(function);
    const bool allow_scalar = function == FunctionCountIf || function == FunctionSumIf;
    state.count_only = function == FunctionCountIf || function == FunctionCountIfs;
    const size_t first_pair = single || state.count_only ? 0 : 1;
    const size_t pair_end = single ? 2 : args.size();
    auto fail = [&](const char *reason) { error = failure(reason); return false; };
    auto load_grid = [&](size_t index, ArgumentGrid &grid) {
        grid.argument = index;
        if (is_error(args[index])) { error = args[index]; return false; }
        if (const char *reason = conditional_grid(args[index], allow_scalar, grid)) return fail(reason);
        return true;
    };
    for (size_t i = first_pair; i < pair_end; i += 2) {
        ConditionalTest test;
        if (!load_grid(i, test.grid)) return false;
        const EvalValue &criterion = args[i + 1];
        if (criterion.is_range) return fail("#VALUE!");
        if (is_error(criterion)) { error = criterion; return false; }
        if (!make_criterion(criterion.value, test.criterion)) return fail("#NUM!");
        if (!state.tests.empty() && (test.grid.rows != state.tests[0].grid.rows ||
            test.grid.columns != state.tests[0].grid.columns)) return fail("#VALUE!");
        if (!state.tests.push(static_cast<ConditionalTest &&>(test))) return fail("#NUM!");
    }
    const ArgumentGrid &shape = state.tests[0].grid;
    const uint64_t cells = uint64_t(shape.rows) * shape.columns;
    if (cells > MaxDenseRange) { error = failure("#NUM!"); return false; }
    state.cells = static_cast<int>(cells);
    if (!state.count_only) {
        const size_t output = single && args.size() == 3 ? 2 : 0;
        if (!load_grid(output, state.output)) return false;
        if (function == FunctionAverageIf && output != first_pair) {
            if (state.output.row + shape.rows > MaxRows || state.output.column + shape.columns > MaxCols)
                return fail("#REF!");
            // The optional average range supplies its top-left cell. Its
            // effective size follows the criteria range.
            state.output.rows = shape.rows;
            state.output.columns = shape.columns;
        } else if (state.output.rows != shape.rows || state.output.columns != shape.columns) {
            return fail("#VALUE!");
        }
    }
    return true;
}

static void add_conditional_value(FunctionKind function, EvalFrame &frame, const Value &value)
{
    double number;
    if (function == FunctionSumIf) {
        if (!number_value(value, number)) return;
    } else if (value.kind == ValueKind::Number ||
               ((function == FunctionSumIfs || function == FunctionAverageIfs) &&
                value.kind == ValueKind::Boolean)) {
        number = value.number;
    } else {
        return;
    }
    if (function == FunctionMinIfs) {
        if (!frame.aggregate_count || number < frame.aggregate_min) frame.aggregate_min = number;
    } else if (function == FunctionMaxIfs) {
        if (!frame.aggregate_count || number > frame.aggregate_max) frame.aggregate_max = number;
    } else {
        frame.conditional.sum += number;
    }
    ++frame.aggregate_count;
}

static EvalValue finish_conditional(FunctionKind function, const EvalFrame &frame)
{
    switch (function) {
    case FunctionCountIf: case FunctionCountIfs: return numeric_result(frame.aggregate_count);
    case FunctionMinIfs: return numeric_result(frame.aggregate_min);
    case FunctionMaxIfs: return numeric_result(frame.aggregate_max);
    case FunctionAverageIf: case FunctionAverageIfs:
        if (!frame.aggregate_count) return failure("#DIV/0!");
        return numeric_result(frame.conditional.sum / frame.aggregate_count);
    default: return numeric_result(frame.conditional.sum);
    }
}

static bool lookup_range(const EvalValue &value, RefLex &first, RefLex &last)
{
    if (value.is_range) return range_bounds(value, first, last);
    if (!value.from_reference || !value.first.valid) return false;
    first = last = value.first;
    return true;
}

static bool lookup_integer(const EvalValue &value, int minimum, int maximum, int &result)
{
    double number;
    if (value.is_range || !number_value(value.value, number) ||
        number < minimum || number > maximum || trunc(number) != number) return false;
    result = static_cast<int>(number);
    return true;
}

static bool prepare_lookup(FunctionKind function, EvalFrame &frame, EvalValue &error)
{
    const Array<EvalValue> &args = frame.arguments;
    LookupState &lookup = frame.lookup;
    auto fail = [&](const char *reason) { error = failure(reason); return false; };
    for (size_t i = 0; i < args.size(); ++i) {
        if (is_error(args[i])) { error = args[i]; return false; }
    }
    RefLex first, last;
    if (!lookup_range(args[function == FunctionIndex ? 0 : 1], first, last))
        return fail("#VALUE!");
    int rows = last.row - first.row + 1, columns = last.col - first.col + 1;
    lookup.search = {first.sheet, first.row, first.col, 0, 0};
    lookup.result = lookup.search;
    if (function == FunctionIndex) {
        int row = 1, column = 1;
        if (args.size() == 2 && rows == 1) {
            if (!lookup_integer(args[1], 0, INT_MAX, column)) return fail("#VALUE!");
        } else {
            if (!args[1].omitted && !lookup_integer(args[1], 0, INT_MAX, row))
                return fail("#VALUE!");
            if (args.size() == 3 && !args[2].omitted &&
                !lookup_integer(args[2], 0, INT_MAX, column)) return fail("#VALUE!");
            if ((args[1].omitted && rows != 1) ||
                ((args.size() == 2 || args[2].omitted) && columns != 1)) return fail("#VALUE!");
        }
        if (!row || !column) return fail("#VALUE!");
        if (row > rows || column > columns) return fail("#REF!");
        lookup.result.row += row - 1;
        lookup.result.column += column - 1;
        lookup.best_index = 0;
        return true;
    }
    if (args[0].is_range) return fail("#VALUE!");

    bool horizontal = function == FunctionHLookup ||
        ((function == FunctionMatch || function == FunctionXLookup) && rows == 1 && columns != 1);
    bool vector = function == FunctionMatch || function == FunctionXLookup;
    if (vector && rows > 1 && columns > 1) return fail("#VALUE!");
    lookup.length = horizontal ? columns : rows;
    lookup.search.row_step = horizontal ? 0 : 1;
    lookup.search.column_step = horizontal ? 1 : 0;
    lookup.result = lookup.search;

    if (function == FunctionMatch) {
        int match = 1;
        if (args.size() == 3 && !lookup_integer(args[2], -1, 1, match)) return fail("#VALUE!");
        // MATCH uses 1 for next smaller and -1 for next larger.
        lookup.mode = match == 0 ? 2 : -match;
    } else if (function == FunctionXLookup) {
        RefLex result_first, result_last;
        if (!lookup_range(args[2], result_first, result_last) ||
            result_last.row - result_first.row + 1 != rows ||
            result_last.col - result_first.col + 1 != columns) return fail("#VALUE!");
        lookup.result.sheet = result_first.sheet;
        lookup.result.row = result_first.row;
        lookup.result.column = result_first.col;
        if (args.size() > 4 && !args[4].omitted && !lookup_integer(args[4], -1, 2, lookup.mode))
            return fail("#VALUE!");
        if (args.size() > 5 && !args[5].omitted &&
            (!lookup_integer(args[5], -1, 1, lookup.direction) || !lookup.direction))
            return fail("#VALUE!");
        if (lookup.direction < 0) lookup.next = lookup.length - 1;
    } else {
        int index;
        if (!lookup_integer(args[2], 1, INT_MAX, index)) return fail("#VALUE!");
        if (index > (horizontal ? rows : columns)) return fail("#REF!");
        if (horizontal) lookup.result.row += index - 1;
        else lookup.result.column += index - 1;
        bool approximate = true;
        if (args.size() == 4 && (args[3].is_range || !logical_value(args[3].value, approximate)))
            return fail("#VALUE!");
        lookup.mode = approximate ? -1 : 2;
    }
    return true;
}

static int compare_lookup_values(const Value &left, const Value &right)
{
    if (left.kind == ValueKind::Text)
        return compare_bytes_case_insensitive(left.text.c_str(), right.text.c_str());
    return left.number < right.number ? -1 : left.number > right.number ? 1 : 0;
}

static void consider_lookup_value(FunctionKind kind, EvalFrame &frame, const Value &candidate)
{
    LookupState &lookup = frame.lookup;
    const Value &wanted = frame.arguments[0].value;
    if (candidate.kind != wanted.kind || candidate.kind == ValueKind::Error) return;
    int index = lookup.next - lookup.direction;
    int compared = compare_lookup_values(candidate, wanted);
    if (lookup.mode == 0 || lookup.mode == 2) {
        bool match = lookup.mode == 2 && wanted.kind == ValueKind::Text ?
            glob_match(wanted.text.c_str(), candidate.text.c_str()) : compared == 0;
        if (match) {
            lookup.best_index = index;
            lookup.next = lookup.length;
        }
        return;
    }
    if ((lookup.mode < 0 && compared > 0) || (lookup.mode > 0 && compared < 0)) return;
    if (lookup.best_index >= 0) {
        int best = compare_lookup_values(candidate, lookup.best);
        if ((lookup.mode < 0 && best < 0) || (lookup.mode > 0 && best > 0) ||
            (kind == FunctionXLookup && best == 0)) return;
    }
    lookup.best_index = index;
    lookup.best = candidate;
    if (!compared && kind == FunctionXLookup) lookup.next = lookup.length;
}

static bool begin_range_iteration(EvalValue &value, int &row, int &col,
                                  int &last_row, int &last_col)
{
    RefLex first, last;
    if (!range_bounds(value, first, last)) return false;
    row = first.row;
    col = first.col;
    last_row = last.row;
    last_col = last.col;
    return true;
}

static void clean_evaluating(Array<EvalFrame> &frames)
{
    for (size_t i = 0; i < frames.size(); ++i)
        if (frames[i].kind == FrameCell && frames[i].cell) frames[i].cell->evaluating = 0;
}

static bool push_expression(Array<EvalFrame> &frames, int node)
{
    EvalFrame frame;
    frame.kind = FrameExpression;
    frame.node = node;
    return append_frame(frames, static_cast<EvalFrame &&>(frame));
}

static bool push_function_argument(EvalFrame &frame, Array<EvalFrame> &frames,
                                   int node, uint8_t wait_stage)
{
    frame.stage = wait_stage;
    frame.waiting = true;
    return push_expression(frames, node);
}

static EvalValue evaluate_root(Workbook &book, uint32_t sheet_id, int row, int col)
{
    Array<Node> nodes;
    Array<EvalFrame> frames;
    RefLex reference;
    reference.sheet = sheet_id;
    reference.row = row;
    reference.col = col;
    reference.valid = row >= 0 && row < MaxRows && col >= 0 && col < MaxCols && book.sheet(sheet_id);
    EvalValue immediate;
    RequestKind request = request_reference(book, reference, nodes, frames, immediate);
    if (request == RequestReady) return immediate;

    EvalValue returned;
    bool has_returned = false;
    while (!frames.empty()) {
        size_t top = frames.size() - 1;
        if (frames[top].waiting) {
            if (!has_returned) {
                clean_evaluating(frames);
                return failure("#VALUE!");
            }
            EvalValue child = static_cast<EvalValue &&>(returned);
            has_returned = false;
            frames[top].waiting = false;
            EvalFrame &waiting = frames[top];
            if (waiting.kind == FrameCell) {
                if (child.is_range) child = failure("#VALUE!");
                waiting.cell->result = child.value;
                waiting.cell->calculated = book.revision;
                waiting.cell->evaluating = 0;
                frames.erase(top);
                returned = static_cast<EvalValue &&>(child);
                has_returned = true;
                continue;
            }
            switch (waiting.stage) {
            case 1: waiting.first = static_cast<EvalValue &&>(child); break;
            case 2: waiting.second = static_cast<EvalValue &&>(child); break;
            case 3: waiting.first = static_cast<EvalValue &&>(child); break;
            case 10:
                if (!waiting.arguments.push(static_cast<EvalValue &&>(child))) {
                    returned = failure("#NUM!");
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                break;
            case 21:
                waiting.first = static_cast<EvalValue &&>(child);
                break;
            case ConditionalCompare:
            case ConditionalOutput:
            case 40:
            case LookupProbe:
            case LookupResult:
            case LookupFallback:
                waiting.first = static_cast<EvalValue &&>(child);
                break;
            default:
                returned = failure("#VALUE!");
                frames.erase(top);
                has_returned = true;
                continue;
            }
        }

        EvalFrame &frame = frames[top];
        if (frame.kind == FrameCell) {
            returned = failure("#VALUE!");
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (frame.node < 0 || static_cast<size_t>(frame.node) >= nodes.size()) {
            returned = failure("#VALUE!");
            frames.erase(top);
            has_returned = true;
            continue;
        }
        const Node &node = nodes[static_cast<size_t>(frame.node)];

        if (node.kind == NodeMissing) {
            returned = EvalValue{};
            returned.omitted = true;
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeNumber) {
            returned = scalar(Value::numeric(node.number));
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeText) {
            Value value = Value::string(node.text.c_str());
            returned = value.kind == ValueKind::Text ? scalar(static_cast<Value &&>(value)) : failure("#NUM!");
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeBoolean) {
            Value value = Value::boolean(node.number != 0);
            returned = value.kind == ValueKind::Boolean ? scalar(static_cast<Value &&>(value)) : failure("#NUM!");
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeError) {
            returned = failure(node.text.c_str());
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeReference) {
            if (frame.stage == 40) {
                returned = static_cast<EvalValue &&>(frame.first);
                returned.from_reference = true;
                returned.first = node.reference;
                frames.erase(top);
                has_returned = true;
                continue;
            }
            EvalValue value;
            RefLex reference = node.reference;
            frame.waiting = true;
            frame.stage = 40;
            if (request_reference(book, reference, nodes, frames, value) == RequestPushed) {
                continue;
            }
            value.from_reference = true;
            value.first = reference;
            returned = static_cast<EvalValue &&>(value);
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeRange) {
            EvalValue value;
            value.is_range = true;
            value.first = node.reference;
            if (node.left < 0 || static_cast<size_t>(node.left) >= nodes.size()) {
                returned = failure("#REF!");
            } else {
                value.last = nodes[static_cast<size_t>(node.left)].reference;
                RefLex first, last;
                if (!range_bounds(value, first, last)) returned = failure("#REF!");
                else returned = static_cast<EvalValue &&>(value);
            }
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeUnaryPlus || node.kind == NodeUnaryMinus || node.kind == NodePercent) {
            if (frame.stage == 0) {
                if (node.left < 0 || !push_function_argument(frame, frames, node.left, 1)) {
                    returned = failure("#NUM!");
                    frames.erase(top);
                    has_returned = true;
                }
                continue;
            }
            returned = unary_result(node.kind, frame.first);
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind >= NodeAdd && node.kind <= NodeGreaterEqual) {
            if (frame.stage == 0) {
                if (node.left < 0 || !push_function_argument(frame, frames, node.left, 1)) {
                    returned = failure("#NUM!");
                    frames.erase(top);
                    has_returned = true;
                }
                continue;
            }
            if (frame.stage == 1) {
                if (is_error(frame.first)) {
                    returned = static_cast<EvalValue &&>(frame.first);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                if (node.right < 0 || !push_function_argument(frame, frames, node.right, 2)) {
                    returned = failure("#NUM!");
                    frames.erase(top);
                    has_returned = true;
                }
                continue;
            }
            returned = apply_binary(node.kind, frame.first, frame.second);
            frames.erase(top);
            has_returned = true;
            continue;
        }
        if (node.kind == NodeFunction) {
            if (node.function == FunctionUnknown) {
                returned = failure("#NAME?");
                frames.erase(top);
                has_returned = true;
                continue;
            }
            if (!valid_function_arity(node.function, node.argument_count)) {
                returned = failure("#VALUE!");
                frames.erase(top);
                has_returned = true;
                continue;
            }
            if (node.function == FunctionIf || node.function == FunctionIfError || node.function == FunctionIfNA) {
                if (frame.stage == 0) {
                    int first_arg = node.first_argument;
                    if (first_arg < 0 || !push_function_argument(frame, frames, first_arg, 1)) {
                        returned = failure("#NUM!");
                        frames.erase(top);
                        has_returned = true;
                    }
                    continue;
                }
                if (frame.stage == 1) {
                    if (node.function != FunctionIf) {
                        bool recover = is_error(frame.first) && !is_cycle(frame.first.value) &&
                            (node.function == FunctionIfError || frame.first.value.text == "#N/A");
                        if (recover) {
                            int fallback = nodes[static_cast<size_t>(node.first_argument)].next;
                            if (push_function_argument(frame, frames, fallback, 3)) continue;
                            returned = failure("#NUM!");
                        } else {
                            returned = frame.first.is_range ? failure("#VALUE!") :
                                static_cast<EvalValue &&>(frame.first);
                        }
                        frames.erase(top);
                        has_returned = true;
                        continue;
                    }
                    if (is_error(frame.first)) {
                        returned = static_cast<EvalValue &&>(frame.first);
                        frames.erase(top);
                        has_returned = true;
                        continue;
                    }
                    bool condition = false;
                    if (frame.first.is_range || !truth_value(frame.first.value, condition)) {
                        returned = failure("#VALUE!");
                        frames.erase(top);
                        has_returned = true;
                        continue;
                    }
                    int branch = nodes[static_cast<size_t>(node.first_argument)].next;
                    if (!condition && node.argument_count == 3)
                        branch = nodes[static_cast<size_t>(branch)].next;
                    if (!condition && node.argument_count == 2) {
                        returned = scalar(Value::numeric(0));
                        frames.erase(top);
                        has_returned = true;
                        continue;
                    }
                    if (branch < 0 || !push_function_argument(frame, frames, branch, 3)) {
                        returned = failure("#NUM!");
                        frames.erase(top);
                        has_returned = true;
                    }
                    continue;
                }
                returned = static_cast<EvalValue &&>(frame.first);
                frames.erase(top);
                has_returned = true;
                continue;
            }
            if (frame.stage == 0) {
                frame.next_argument = node.first_argument;
                frame.stage = 10;
            }
            if (frame.stage == 10) {
                if (frame.next_argument >= 0) {
                    int argument = frame.next_argument;
                    const Node &argument_node = nodes[static_cast<size_t>(argument)];
                    frame.next_argument = argument_node.next;
                    size_t index = frame.arguments.size();
                    bool array_argument = node.function == FunctionIndex ? index == 0 :
                        (node.function >= FunctionMatch && node.function <= FunctionXLookup &&
                         (index == 1 || (node.function == FunctionXLookup && index == 2)));
                    if (conditional_function(node.function))
                        array_argument = conditional_range_argument(node.function, index);
                    bool fallback = node.function == FunctionXLookup && index == 3;
                    if (fallback || (array_argument && argument_node.kind == NodeReference)) {
                        EvalValue value;
                        if (fallback && argument_node.kind != NodeMissing) {
                            frame.lookup.fallback_argument = argument;
                        } else if (array_argument) {
                            if (!argument_node.reference.valid) value = failure("#REF!");
                            else {
                                value.is_range = true;
                                value.first = value.last = argument_node.reference;
                            }
                        }
                        if (!frame.arguments.push(static_cast<EvalValue &&>(value))) {
                            returned = failure("#NUM!");
                            frames.erase(top);
                            has_returned = true;
                        }
                        continue;
                    }
                    frame.waiting = true;
                    if (!push_expression(frames, argument)) {
                        returned = failure("#NUM!");
                        frames.erase(top);
                        has_returned = true;
                    }
                    continue;
                }
                if (node.function == FunctionNPV) {
                    const EvalValue &rate_value = frame.arguments[0];
                    double rate;
                    if (is_error(rate_value)) returned = rate_value;
                    else if (rate_value.is_range || !number_value(rate_value.value, rate))
                        returned = failure("#VALUE!");
                    else if (rate == -1) returned = failure("#DIV/0!");
                    else {
                        frame.discount_per_period = 1 / (1 + static_cast<long double>(rate));
                        frame.argument_index = 1;
                        frame.stage = 20;
                        continue;
                    }
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                if (conditional_function(node.function)) {
                    if (prepare_conditional(node.function, frame, returned)) {
                        frame.stage = ConditionalNext;
                    } else {
                        frames.erase(top);
                        has_returned = true;
                    }
                    continue;
                }
                if (node.function >= FunctionAbs) {
                    returned = call_scalar_function(book, node.function, frame.arguments);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                if (node.function >= FunctionMatch && node.function <= FunctionXLookup) {
                    EvalValue error;
                    if (prepare_lookup(node.function, frame, error)) {
                        frame.stage = LookupNext;
                    } else {
                        returned = static_cast<EvalValue &&>(error);
                        frames.erase(top);
                        has_returned = true;
                    }
                    continue;
                }
                frame.stage = 20;
                frame.argument_index = 0;
                continue;
            }
            if (frame.stage == 20) {
                if (frame.argument_index >= frame.arguments.size()) {
                    returned = finish_aggregate(frame, node.function);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                EvalValue &argument = frame.arguments[frame.argument_index];
                if (argument.is_range) {
                    if (!frame.range_active) {
                        if (!begin_range_iteration(argument, frame.range_row, frame.range_col,
                                                   frame.range_last_row, frame.range_last_col)) {
                            returned = failure("#REF!");
                            frames.erase(top);
                            has_returned = true;
                            continue;
                        }
                        const Range range{frame.range_row, frame.range_col,
                                          frame.range_last_row, frame.range_last_col};
                        if (range.area() > MaxDenseRange) {
                            returned = failure("#NUM!");
                            frames.erase(top);
                            has_returned = true;
                            continue;
                        }
                        frame.range_active = true;
                    }
                    RefLex reference = argument.first;
                    reference.row = frame.range_row;
                    reference.col = frame.range_col;
                    if (!next_range_position(frame.range_row, frame.range_col,
                                             argument.first.col < argument.last.col ?
                                             argument.first.col : argument.last.col,
                                             frame.range_last_row, frame.range_last_col)) {
                        frame.range_active = false;
                        ++frame.argument_index;
                    }
                    EvalValue child;
                    frame.waiting = true;
                    frame.stage = 21;
                    if (request_reference(book, reference, nodes, frames, child) == RequestPushed) {
                        continue;
                    }
                    frame.waiting = false;
                    frame.stage = 20;
                    EvalValue aggregate_error;
                    if (!aggregate_feed(frame, node.function, child.value, true, aggregate_error)) {
                        returned = static_cast<EvalValue &&>(aggregate_error);
                        frames.erase(top);
                        has_returned = true;
                    }
                    continue;
                }
                EvalValue aggregate_error;
                bool from_reference = argument.from_reference &&
                    (node.function == FunctionAnd || node.function == FunctionOr ||
                     node.function == FunctionXor || node.function == FunctionProduct ||
                     (node.function == FunctionNPV && argument.first.valid));
                if (!aggregate_feed(frame, node.function, argument.value, from_reference, aggregate_error)) {
                    returned = static_cast<EvalValue &&>(aggregate_error);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                ++frame.argument_index;
                continue;
            }
            if (frame.stage == 21) {
                EvalValue aggregate_error;
                if (!aggregate_feed(frame, node.function, frame.first.value, true, aggregate_error)) {
                    returned = static_cast<EvalValue &&>(aggregate_error);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                frame.stage = 20;
                continue;
            }
            if (frame.stage >= LookupNext && frame.stage <= LookupFallback) {
                FunctionKind function = node.function;
                if (frame.stage == LookupNext && frame.lookup.next >= 0 && frame.lookup.next < frame.lookup.length) {
                    RefLex probe = frame.lookup.search.reference(frame.lookup.next);
                    frame.lookup.next += frame.lookup.direction;
                    frame.stage = LookupProbe;
                    frame.waiting = true;
                    if (request_reference(book, probe, nodes, frames, returned) == RequestPushed) continue;
                    frames[top].waiting = false;
                    frames[top].first = static_cast<EvalValue &&>(returned);
                    continue;
                }
                if (frame.stage == LookupProbe) {
                    if (!is_cycle(frame.first.value)) {
                        consider_lookup_value(function, frame, frame.first.value);
                        frame.stage = LookupNext;
                        continue;
                    }
                    returned = static_cast<EvalValue &&>(frame.first);
                } else if (frame.stage == LookupResult || frame.stage == LookupFallback) {
                    returned = static_cast<EvalValue &&>(frame.first);
                    if (frame.stage == LookupResult && returned.value.kind == ValueKind::Empty)
                        returned = scalar(Value::numeric(0));
                } else if (frame.lookup.best_index < 0) {
                    if (frame.lookup.fallback_argument >= 0) {
                        if (push_function_argument(frame, frames, frame.lookup.fallback_argument, LookupFallback)) continue;
                        returned = failure("#NUM!");
                    } else {
                        returned = failure("#N/A");
                    }
                } else if (function == FunctionMatch) {
                    returned = scalar(Value::numeric(frame.lookup.best_index + 1));
                } else {
                    RefLex output = frame.lookup.result.reference(frame.lookup.best_index);
                    frame.stage = LookupResult;
                    frame.waiting = true;
                    if (request_reference(book, output, nodes, frames, returned) == RequestPushed) continue;
                    if (returned.value.kind == ValueKind::Empty) returned = scalar(Value::numeric(0));
                }
                frames.erase(top);
                has_returned = true;
                continue;
            }
            if (frame.stage == ConditionalNext) {
                ConditionalState &state = frame.conditional;
                if (state.position == state.cells) {
                    returned = finish_conditional(node.function, frame);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                const bool checking = state.test < state.tests.size();
                if (!checking && state.count_only) {
                    ++frame.aggregate_count;
                    state.next_cell();
                    continue;
                }
                const ArgumentGrid &grid = checking ? state.tests[state.test].grid : state.output;
                frame.stage = checking ? ConditionalCompare : ConditionalOutput;
                if (grid.sheet) {
                    const RefLex reference = grid.reference(state.position);
                    EvalValue value;
                    frame.waiting = true;
                    if (request_reference(book, reference, nodes, frames, value) == RequestPushed)
                        continue;
                    frames[top].waiting = false;
                    frames[top].first = static_cast<EvalValue &&>(value);
                } else {
                    frame.first = frame.arguments[grid.argument];
                }
                continue;
            }
            if (frame.stage == ConditionalCompare || frame.stage == ConditionalOutput) {
                ConditionalState &state = frame.conditional;
                const Value &value = frame.first.value;
                const bool checking = frame.stage == ConditionalCompare;
                if (is_cycle(value) || (!checking && value.kind == ValueKind::Error)) {
                    returned = static_cast<EvalValue &&>(frame.first);
                    frames.erase(top);
                    has_returned = true;
                    continue;
                }
                const bool ignored_boolean = node.function == FunctionAverageIf &&
                    value.kind == ValueKind::Boolean;
                if (checking && !ignored_boolean && criterion_matches(value, state.tests[state.test].criterion)) {
                    ++state.test;
                } else {
                    if (!checking) add_conditional_value(node.function, frame, value);
                    state.next_cell();
                }
                frame.stage = ConditionalNext;
                continue;
            }
        }
        returned = failure("#VALUE!");
        frames.erase(top);
        has_returned = true;
    }
    if (!has_returned) return scalar(Value{});
    return returned;
}


} // namespace

size_t function_count() { return FunctionEnd - 1; }
const FunctionInfo &function_info(size_t index) { return functions[index + 1].info; }

Value evaluate(Workbook &book, uint32_t sheet, int row, int column)
{
    EvalValue result = evaluate_root(book, sheet, row, column);
    if (result.is_range) return Value::failure("#VALUE!");
    return result.value;
}

bool recalculate(Workbook &book, Progress progress, void *context)
{
    unsigned total = 0;
    for (size_t sheet_index = 0; sheet_index < book.sheets.size(); ++sheet_index) {
        const Sheet &sheet = book.sheets[sheet_index];
        for (size_t cell_index = 0; cell_index < sheet.cells.size(); ++cell_index) {
            const Cell &cell = sheet.cells[cell_index];
            if (!cell.literal && !cell.input.empty() && cell.input.c_str()[0] == '=') ++total;
        }
    }
    unsigned completed = 0;
    for (size_t sheet_index = 0; sheet_index < book.sheets.size(); ++sheet_index) {
        const Sheet &sheet = book.sheets[sheet_index];
        for (size_t cell_index = 0; cell_index < sheet.cells.size(); ++cell_index) {
            const Cell &cell = sheet.cells[cell_index];
            if (cell.literal || cell.input.empty() || cell.input.c_str()[0] != '=') continue;
            (void)evaluate(book, sheet.id, cell.row, cell.col);
            ++completed;
            if (progress && !progress(context, completed, total)) return false;
        }
    }
    return true;
}

bool translate_formula(Text &output, const char *input, int row_delta, int column_delta)
{
    if (!input) return false;
    size_t length = strlen(input);
    Builder builder;
    size_t cursor = 0, copied = 0;
    while (cursor < length) {
        if (input[cursor] == '"') {
            size_t end = cursor + 1;
            while (end < length) {
                if (input[end] == '"') {
                    if (end + 1 < length && input[end + 1] == '"') { end += 2; continue; }
                    ++end;
                    break;
                }
                ++end;
            }
            cursor = end;
            continue;
        }
        if (cursor && (name_character(static_cast<unsigned char>(input[cursor - 1])) ||
                       input[cursor - 1] == '!' || input[cursor - 1] == ']' ||
                       input[cursor - 1] == '[' || input[cursor - 1] == '$')) {
            ++cursor;
            continue;
        }
        RefGroup group;
        if (parse_reference_group(input, length, cursor, 0, nullptr, group)) {
            if (reference_is_function_name(input, length, group)) {
                cursor = group.end;
                continue;
            }
            if (!builder.append(input + copied, cursor - copied)) return false;
            int row1, col1, row2, col2;
            bool invalid1, invalid2;
            translate_one(group.first, row_delta, column_delta, row1, col1, invalid1);
            if (group.range) {
                translate_one(group.last, row_delta, column_delta, row2, col2, invalid2);
                if (!append_original_reference(builder, input, group.first,
                                               row1, col1, invalid1)) return false;
                if (!builder.append(":")) return false;
                if (!append_original_reference(builder, input, group.last,
                                               row2, col2, invalid2)) return false;
            } else if (!append_original_reference(builder, input, group.first,
                                                  row1, col1, invalid1)) return false;
            cursor = group.end;
            copied = cursor;
            continue;
        }
        ++cursor;
    }
    if (!builder.append(input + copied, length - copied)) return false;
    return builder.finish(output);
}

bool rewrite_axis(Workbook &book, uint32_t sheet_id, bool rows, int first,
                  int count, bool deleted)
{
    if (!book.sheet(sheet_id) || first < 0 || count <= 0 ||
        first >= (rows ? MaxRows : MaxCols) ||
        count > (rows ? MaxRows : MaxCols) - first) return false;
    Array<PendingInput> pending;
    for (size_t sheet_index = 0; sheet_index < book.sheets.size(); ++sheet_index) {
        Sheet &sheet = book.sheets[sheet_index];
        for (size_t cell_index = 0; cell_index < sheet.cells.size(); ++cell_index) {
            Cell &cell = sheet.cells[cell_index];
            if (cell.literal || cell.input.empty() || cell.input.c_str()[0] != '=') continue;
            Text rewritten;
            if (!rewrite_formula_axis(rewritten, cell.input.c_str(), sheet.id, sheet_id,
                                      rows, first, count, deleted, book)) return false;
            if (!(rewritten == cell.input)) {
                PendingInput update;
                update.cell = &cell;
                update.input = static_cast<Text &&>(rewritten);
                if (!pending.push(static_cast<PendingInput &&>(update))) return false;
            }
        }
    }
    for (size_t i = 0; i < pending.size(); ++i)
        pending[i].cell->input = static_cast<Text &&>(pending[i].input);
    book.invalidate();
    return true;
}

bool rewrite_sheet_name(Workbook &book, const char *old_name, const char *new_name)
{
    if (!old_name || !*old_name || (new_name && !*new_name)) return false;
    Array<PendingInput> pending;
    for (size_t sheet_index = 0; sheet_index < book.sheets.size(); ++sheet_index) {
        Sheet &sheet = book.sheets[sheet_index];
        for (size_t cell_index = 0; cell_index < sheet.cells.size(); ++cell_index) {
            Cell &cell = sheet.cells[cell_index];
            if (cell.literal || cell.input.empty() || cell.input.c_str()[0] != '=') continue;
            Text rewritten;
            if (!rewrite_formula_sheet_name(rewritten, cell.input.c_str(), old_name, new_name))
                return false;
            if (!(rewritten == cell.input)) {
                PendingInput update;
                update.cell = &cell;
                update.input = static_cast<Text &&>(rewritten);
                if (!pending.push(static_cast<PendingInput &&>(update))) return false;
            }
        }
    }
    for (size_t i = 0; i < pending.size(); ++i)
        pending[i].cell->input = static_cast<Text &&>(pending[i].input);
    book.invalidate();
    return true;
}

bool rewrite_move_references(Workbook &book, uint32_t source_sheet_id, Range source,
                             uint32_t target_sheet_id, int target_row, int target_col,
                             bool &unsupported, Progress progress, void *context)
{
    unsupported = false;
    const Sheet *source_sheet = book.sheet(source_sheet_id);
    const Sheet *target_sheet = book.sheet(target_sheet_id);
    const int height = source.r2 - source.r1 + 1;
    const int width = source.c2 - source.c1 + 1;
    if (!source_sheet || !target_sheet || !source.valid() || target_row < 0 || target_col < 0 ||
        target_row > MaxRows - height || target_col > MaxCols - width) return false;
    if (source_sheet_id == target_sheet_id && target_row == source.r1 && target_col == source.c1) return true;

    Range destination{target_row, target_col, target_row + height - 1, target_col + width - 1};
    unsigned total = 0;
    for (size_t sheet_index = 0; sheet_index < book.sheets.size(); ++sheet_index) {
        const Sheet &sheet = book.sheets[sheet_index];
        for (size_t cell_index = 0; cell_index < sheet.cells.size(); ++cell_index) {
            const Cell &cell = sheet.cells[cell_index];
            bool moving_formula = sheet.id == source_sheet_id && source.contains(cell.row, cell.col);
            bool overwritten = sheet.id == target_sheet_id && destination.contains(cell.row, cell.col) && !moving_formula;
            if (overwritten || cell.literal || cell.input.empty() || cell.input.c_str()[0] != '=') continue;
            ++total;
        }
    }
    if (progress && !progress(context, 0, total)) return false;

    Array<PendingInput> pending;
    unsigned completed = 0;
    for (size_t sheet_index = 0; sheet_index < book.sheets.size(); ++sheet_index) {
        Sheet &sheet = book.sheets[sheet_index];
        for (size_t cell_index = 0; cell_index < sheet.cells.size(); ++cell_index) {
            Cell &cell = sheet.cells[cell_index];
            bool moving_formula = sheet.id == source_sheet_id && source.contains(cell.row, cell.col);
            bool overwritten = sheet.id == target_sheet_id && destination.contains(cell.row, cell.col) && !moving_formula;
            if (overwritten || cell.literal || cell.input.empty() || cell.input.c_str()[0] != '=') continue;
            Text rewritten;
            bool changed = false;
            if (!rewrite_formula_move(rewritten, cell.input.c_str(), sheet.id, moving_formula,
                                      source_sheet_id, source, target_sheet_id, target_row, target_col,
                                      book, changed, unsupported)) return false;
            if (unsupported) return true;
            if (changed && !(rewritten == cell.input)) {
                PendingInput update;
                update.cell = &cell;
                update.input = static_cast<Text &&>(rewritten);
                if (!pending.push(static_cast<PendingInput &&>(update))) return false;
            }
            if ((++completed & 255u) == 0 && progress && !progress(context, completed, total)) return false;
        }
    }
    if (progress && !progress(context, completed, total)) return false;
    for (size_t i = 0; i < pending.size(); ++i)
        pending[i].cell->input = static_cast<Text &&>(pending[i].input);
    if (!pending.empty()) book.invalidate();
    return true;
}

} // namespace rx
