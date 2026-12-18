#include "xlsx.h"

#include "document.h"
#include "formula.h"

#include <libxml/parser.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace rx {
namespace {

using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;

constexpr const char *MainNamespace = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
constexpr const char *StrictNamespace = "http://purl.oclc.org/ooxml/spreadsheetml/main";
constexpr const char *PackageRelationships = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr size_t MaxOoxmlStyles = 4096;
constexpr size_t MaxOoxmlSharedStrings = MaxCells;
constexpr size_t MaxOoxmlAggregateText = 128u * 1024u * 1024u;

bool fail(Text &error, const char *message) {
    if (!error.set(message)) error.clear();
    return false;
}

bool fail_xml(Text &error, const char *message) {
    char detail[256]{};
    snprintf(detail, sizeof(detail), "%s", message && *message ? message : "Invalid OOXML part");
    return fail(error, detail);
}

bool name_is(const xmlNode *node, const char *name) {
    return node && node->type == XML_ELEMENT_NODE && xmlStrEqual(node->name, BAD_CAST name);
}

bool namespace_is(const xmlNode *node, const char *uri) {
    return node && node->ns && xmlStrEqual(node->ns->href, BAD_CAST uri);
}

bool spreadsheet_root(const xmlNode *node, const char *name) {
    return name_is(node, name) &&
        (namespace_is(node, MainNamespace) || namespace_is(node, StrictNamespace));
}

xmlNodePtr child_named(xmlNodePtr parent, const char *name) {
    if (!parent) return nullptr;
    for (xmlNodePtr child = parent->children; child; child = child->next)
        if (name_is(child, name)) return child;
    return nullptr;
}

bool property(xmlNodePtr node, const char *name, Text &value, bool required = false) {
    if (!node || !name) return !required;
    for (xmlAttrPtr attr = node->properties; attr; attr = attr->next) {
        if (!xmlStrEqual(attr->name, BAD_CAST name)) continue;
        xmlChar *raw = xmlNodeListGetString(node->doc, attr->children, 1);
        if (!raw) return value.set("");
        bool ok = value.set(reinterpret_cast<const char *>(raw));
        xmlFree(raw);
        return ok;
    }
    return !required;
}

bool property_uint(xmlNodePtr node, const char *name, unsigned &value, bool required = false) {
    Text text;
    if (!property(node, name, text, required)) return false;
    if (text.empty()) return !required;
    for (size_t i = 0; i < text.size(); ++i)
        if (text.c_str()[i] < '0' || text.c_str()[i] > '9') return false;
    char *end = nullptr;
    unsigned long parsed = strtoul(text.c_str(), &end, 10);
    if (end == text.c_str() || *end || parsed > UINT32_MAX) return false;
    value = static_cast<unsigned>(parsed);
    return true;
}

bool content(xmlNodePtr node, Text &value) {
    if (!node) return false;
    xmlChar *raw = xmlNodeGetContent(node);
    if (!raw) return value.set("");
    bool ok = value.set(reinterpret_cast<const char *>(raw));
    xmlFree(raw);
    return ok;
}

xmlDocPtr parse_part(const Package &package, const char *name, Text &error, bool optional = false) {
    size_t size = 0;
    const unsigned char *bytes = package.find(name, size);
    if (!bytes) {
        if (optional) return nullptr;
        fail(error, "OOXML package is missing a required part");
        return nullptr;
    }
    char detail[256]{};
    xmlDocPtr document = reliefos::ooxml::parse_xml(bytes, size, detail, sizeof(detail));
    if (!document) fail_xml(error, detail);
    return document;
}

struct DocumentGuard {
    xmlDocPtr value = nullptr;
    ~DocumentGuard() { if (value) xmlFreeDoc(value); }
};

struct Relationship {
    Text id, type, target;
    bool external = false;
};

bool type_ends_with(const Text &type, const char *suffix) {
    const size_t type_size = type.size(), suffix_size = strlen(suffix);
    const char *prefix = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
    const char *strict_prefix = "http://purl.oclc.org/ooxml/officeDocument/relationships";
    return ((type_size == strlen(prefix) + suffix_size && !memcmp(type.c_str(), prefix, strlen(prefix))) ||
            (type_size == strlen(strict_prefix) + suffix_size && !memcmp(type.c_str(), strict_prefix, strlen(strict_prefix)))) &&
        !memcmp(type.c_str() + type_size - suffix_size, suffix, suffix_size);
}

bool parse_relationships(const Package &package, const char *part_name,
                         Array<Relationship> &relationships, Text &error) {
    DocumentGuard document{parse_part(package, part_name, error)};
    if (!document.value) return false;
    xmlNodePtr root = xmlDocGetRootElement(document.value);
    if (!name_is(root, "Relationships") || !namespace_is(root, PackageRelationships))
        return fail(error, "Invalid OOXML relationships part");
    for (xmlNodePtr node = root->children; node; node = node->next) {
        if (!name_is(node, "Relationship")) continue;
        if (relationships.size() >= reliefos::ooxml::MaxPackageParts)
            return fail(error, "OOXML relationships exceed the package part limit");
        Relationship relation;
        Text target_mode;
        if (!property(node, "Id", relation.id, true) || relation.id.empty() ||
            !property(node, "Type", relation.type, true) || relation.type.empty() ||
            !property(node, "Target", relation.target, true) || relation.target.empty() ||
            !property(node, "TargetMode", target_mode))
            return fail(error, "Invalid OOXML relationship entry");
        relation.external = target_mode == "External";
        if (!target_mode.empty() && !(target_mode == "External") && !(target_mode == "Internal"))
            return fail(error, "Invalid OOXML relationship target mode");
        for (size_t i = 0; i < relationships.size(); ++i)
            if (relationships[i].id == relation.id) return fail(error, "Duplicate OOXML relationship identifier");
        if (!relationships.push(static_cast<Relationship &&>(relation)))
            return fail(error, "Not enough memory to read OOXML relationships");
    }
    return true;
}

const Relationship *find_relation(const Array<Relationship> &relationships, const Text &id) {
    for (size_t i = 0; i < relationships.size(); ++i)
        if (relationships[i].id == id) return &relationships[i];
    return nullptr;
}

bool resolve_relation(const Relationship &relation, const char *source,
                      char *path, size_t path_size, Text &error) {
    if (relation.external || !reliefos::ooxml::relationship_target(source, relation.target.c_str(), path, path_size))
        return fail(error, "OOXML relationship points outside the package");
    return true;
}

bool validate_content_type(const Package &package, const char *part_path, Text &error) {
    DocumentGuard document{parse_part(package, "[Content_Types].xml", error)};
    if (!document.value) return false;
    xmlNodePtr root = xmlDocGetRootElement(document.value);
    if (!name_is(root, "Types") ||
        !namespace_is(root, "http://schemas.openxmlformats.org/package/2006/content-types"))
        return fail(error, "Invalid OOXML content type table");
    bool found = false;
    for (xmlNodePtr node = root->children; node; node = node->next) {
        if (!name_is(node, "Override")) continue;
        Text name, type;
        if (!property(node, "PartName", name, true) || !property(node, "ContentType", type, true))
            return fail(error, "Invalid OOXML content type entry");
        if (name.empty() || name.c_str()[0] != '/' || strcmp(name.c_str() + 1, part_path)) continue;
        if (found) return fail(error, "Duplicate OOXML workbook content type");
        found = true;
        if (!(type == "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml") &&
            !(type == "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml"))
            return fail(error, "Unsupported OOXML workbook type or macro-enabled workbook");
    }
    return found || fail(error, "OOXML workbook content type is missing");
}

bool xml_text_valid(const char *value, size_t length) {
    if (!valid_utf8(value, length)) return false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char byte = static_cast<unsigned char>(value[i]);
        if (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r') return false;
        if (i + 2 < length && byte == 0xef &&
            static_cast<unsigned char>(value[i + 1]) == 0xbf &&
            (static_cast<unsigned char>(value[i + 2]) == 0xbe ||
             static_cast<unsigned char>(value[i + 2]) == 0xbf)) return false;
    }
    return true;
}

bool append_node_text(xmlNodePtr node, Bytes &bytes, size_t &length) {
    if (!node) return true;
    if (node->type == XML_ELEMENT_NODE) {
        if (name_is(node, "rPh") || name_is(node, "phoneticPr")) return true;
        if (name_is(node, "t")) {
            Text value;
            if (!content(node, value) || !valid_utf8(value.c_str(), value.size()) ||
                value.size() > MaxTextBytes - length ||
                !bytes.append(value.c_str(), value.size())) return false;
            length += value.size();
            return true;
        }
    }
    for (xmlNodePtr child = node->children; child; child = child->next)
        if (!append_node_text(child, bytes, length)) return false;
    return true;
}

bool escape_code_point(Bytes &output, uint32_t code_point) {
    if (code_point < 0x80) return output.character(static_cast<char>(code_point));
    if (code_point < 0x800) {
        return output.character(static_cast<char>(0xc0 | (code_point >> 6))) &&
            output.character(static_cast<char>(0x80 | (code_point & 0x3f)));
    }
    if (code_point < 0x10000) {
        return output.character(static_cast<char>(0xe0 | (code_point >> 12))) &&
            output.character(static_cast<char>(0x80 | ((code_point >> 6) & 0x3f))) &&
            output.character(static_cast<char>(0x80 | (code_point & 0x3f)));
    }
    return output.character(static_cast<char>(0xf0 | (code_point >> 18))) &&
        output.character(static_cast<char>(0x80 | ((code_point >> 12) & 0x3f))) &&
        output.character(static_cast<char>(0x80 | ((code_point >> 6) & 0x3f))) &&
        output.character(static_cast<char>(0x80 | (code_point & 0x3f)));
}

bool decode_spreadsheet_text(Text &output, const char *input, size_t length) {
    Bytes decoded;
    for (size_t i = 0; i < length;) {
        if (i + 7 <= length && input[i] == '_' && input[i + 1] == 'x' && input[i + 6] == '_') {
            uint32_t first = 0;
            bool escaped = true;
            for (size_t digit = 0; digit < 4; ++digit) {
                const char c = input[i + 2 + digit];
                unsigned value;
                if (c >= '0' && c <= '9') value = static_cast<unsigned>(c - '0');
                else if (c >= 'a' && c <= 'f') value = static_cast<unsigned>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') value = static_cast<unsigned>(c - 'A' + 10);
                else { escaped = false; break; }
                first = (first << 4) | value;
            }
            if (escaped) {
                if (first == '_' && i + 13 <= length && input[i + 7] == 'x' && input[i + 12] == '_') {
                    bool protected_escape = true;
                    for (size_t digit = 0; digit < 4; ++digit) {
                        const char c = input[i + 8 + digit];
                        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                              (c >= 'A' && c <= 'F'))) { protected_escape = false; break; }
                    }
                    if (protected_escape) {
                        if (!decoded.character('_') || !decoded.append(input + i + 7, 6)) return false;
                        i += 13;
                        continue;
                    }
                }
                uint32_t code_point = first;
                size_t consumed = 7;
                if (first >= 0xd800 && first <= 0xdbff) {
                    const size_t next = i + 7;
                    if (next + 7 > length || input[next] != '_' || input[next + 1] != 'x' ||
                        input[next + 6] != '_') return false;
                    uint32_t second = 0;
                    for (size_t digit = 0; digit < 4; ++digit) {
                        const char c = input[next + 2 + digit];
                        unsigned value;
                        if (c >= '0' && c <= '9') value = static_cast<unsigned>(c - '0');
                        else if (c >= 'a' && c <= 'f') value = static_cast<unsigned>(c - 'a' + 10);
                        else if (c >= 'A' && c <= 'F') value = static_cast<unsigned>(c - 'A' + 10);
                        else return false;
                        second = (second << 4) | value;
                    }
                    if (second < 0xdc00 || second > 0xdfff) return false;
                    code_point = 0x10000 + ((first - 0xd800) << 10) + (second - 0xdc00);
                    consumed += 7;
                } else if (first >= 0xdc00 && first <= 0xdfff) return false;
                if (!code_point || !escape_code_point(decoded, code_point)) return false;
                i += consumed;
                continue;
            }
        }
        if (!decoded.character(input[i++])) return false;
        if (decoded.size > MaxTextBytes) return false;
    }
    return output.set(decoded.size ? reinterpret_cast<const char *>(decoded.data) : "", decoded.size);
}

bool collect_text(xmlNodePtr node, Text &value, size_t &aggregate) {
    Bytes raw;
    size_t raw_length = 0;
    if (!append_node_text(node, raw, raw_length)) return false;
    Text decoded;
    if (!decode_spreadsheet_text(decoded,
            raw.size ? reinterpret_cast<const char *>(raw.data) : "", raw.size) ||
        decoded.size() > MaxOoxmlAggregateText - aggregate) return false;
    aggregate += decoded.size();
    value = static_cast<Text &&>(decoded);
    return true;
}

struct SharedFormula {
    unsigned index = 0;
    int row = 0, column = 0;
    Text formula;
};

struct SharedFormulas {
    Array<SharedFormula> entries;
    Array<size_t> slots;

    const SharedFormula *find(unsigned index) const {
        if (slots.empty()) return nullptr;
        size_t slot = static_cast<size_t>(index * 2654435761u) & (slots.size() - 1);
        while (slots[slot]) {
            const SharedFormula &entry = entries[slots[slot] - 1];
            if (entry.index == index) return &entry;
            slot = (slot + 1) & (slots.size() - 1);
        }
        return nullptr;
    }

    bool add(SharedFormula &&entry) {
        if ((entries.size() + 1) * 2 > slots.size()) {
            Array<size_t> next;
            if (!next.resize(slots.empty() ? 16 : slots.size() * 2)) return false;
            for (size_t i = 0; i < entries.size(); ++i) {
                size_t slot = static_cast<size_t>(entries[i].index * 2654435761u) & (next.size() - 1);
                while (next[slot]) slot = (slot + 1) & (next.size() - 1);
                next[slot] = i + 1;
            }
            slots.swap(next);
        }
        size_t slot = static_cast<size_t>(entry.index * 2654435761u) & (slots.size() - 1);
        while (slots[slot]) slot = (slot + 1) & (slots.size() - 1);
        if (!entries.push(static_cast<SharedFormula &&>(entry))) return false;
        slots[slot] = entries.size();
        return true;
    }
};

struct SharedTextValue { Text value; };
struct NumFormat { unsigned id = 0; Text code; };

struct FontStyle {
    uint16_t size = 14;
    uint8_t bold = 0, italic = 0;
    uint32_t foreground = 0x202520;
};

uint32_t parse_color(xmlNodePtr color, uint32_t fallback) {
    if (!color) return fallback;
    Text rgb;
    if (!property(color, "rgb", rgb) || rgb.empty()) return fallback;
    const char *digits = rgb.c_str();
    if (rgb.size() == 8) digits += 2;
    else if (rgb.size() != 6) return fallback;
    uint32_t result = 0;
    for (unsigned i = 0; i < 6; ++i) {
        const char c = digits[i];
        unsigned value;
        if (c >= '0' && c <= '9') value = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') value = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') value = static_cast<unsigned>(c - 'A' + 10);
        else return fallback;
        result = (result << 4) | value;
    }
    return result;
}

NumberFormat classify_format(unsigned id, const char *code) {
    if (id == 9 || id == 10) return NumberFormat::Percent;
    if (id >= 5 && id <= 8) return NumberFormat::Currency;
    if (id == 14 || (id >= 15 && id <= 17) || id == 22) return NumberFormat::Date;
    if ((id >= 18 && id <= 21) || (id >= 45 && id <= 47)) return NumberFormat::Time;
    if (id == 37 || id == 38 || id == 39 || id == 40 || id == 41 || id == 42 || id == 43 || id == 44)
        return NumberFormat::Number;
    if (id == 0 || id == 49) return NumberFormat::General;
    if (!code || !*code) return NumberFormat::Number;
    bool date = false, time = false, percent = false, currency = false;
    bool quoted = false;
    for (size_t i = 0; code[i]; ++i) {
        const char c = code[i];
        if (c == '"') { quoted = !quoted; continue; }
        if (quoted) continue;
        if (c == '\\' || c == '_' || c == '*') { if (code[i + 1]) ++i; continue; }
        if (c == '%' ) percent = true;
        if (c == '$') currency = true;
        const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
        if (lower == 'y' || lower == 'd') date = true;
        if (lower == 'h' || lower == 's') time = true;
    }
    if (date) return NumberFormat::Date;
    if (time) return NumberFormat::Time;
    if (percent) return NumberFormat::Percent;
    if (currency) return NumberFormat::Currency;
    return NumberFormat::Number;
}

bool parse_styles(const Package &package, const char *part_name, Array<Style> &styles, Text &error) {
    DocumentGuard document{parse_part(package, part_name, error)};
    if (!document.value) return false;
    xmlNodePtr root = xmlDocGetRootElement(document.value);
    if (!spreadsheet_root(root, "styleSheet")) return fail(error, "Invalid OOXML styles part");

    Array<FontStyle> fonts;
    FontStyle default_font;
    if (!fonts.push(default_font)) return fail(error, "Not enough memory to read OOXML styles");
    xmlNodePtr fonts_node = child_named(root, "fonts");
    if (fonts_node) {
        fonts.clear();
        for (xmlNodePtr node = fonts_node->children; node; node = node->next) {
            if (!name_is(node, "font")) continue;
            if (fonts.size() >= MaxOoxmlStyles) return fail(error, "OOXML font table exceeds the supported limit");
            FontStyle font;
            for (xmlNodePtr item = node->children; item; item = item->next) {
                if (name_is(item, "b") || name_is(item, "i")) {
                    Text enabled;
                    if (!property(item, "val", enabled) ||
                        (!enabled.empty() && !(enabled == "0") && !(enabled == "1") &&
                         !(enabled == "true") && !(enabled == "false")))
                        return fail(error, "Invalid OOXML font flag");
                    const bool flag = enabled.empty() || enabled == "1" || enabled == "true";
                    if (name_is(item, "b")) font.bold = flag;
                    else font.italic = flag;
                }
                else if (name_is(item, "sz")) {
                    Text value;
                    if (!property(item, "val", value, true)) return fail(error, "Invalid OOXML font size");
                    char *end = nullptr;
                    double points = strtod(value.c_str(), &end);
                    if (end == value.c_str() || *end || !isfinite(points) || points < 6 || points > 96)
                        return fail(error, "OOXML font size is outside the supported range");
                    font.size = static_cast<uint16_t>(points + 0.5);
                } else if (name_is(item, "color")) {
                    font.foreground = parse_color(item, font.foreground);
                }
            }
            if (!fonts.push(font)) return fail(error, "Not enough memory to read OOXML fonts");
        }
    }

    Array<uint32_t> fills;
    if (!fills.push(0xffffff)) return fail(error, "Not enough memory to read OOXML styles");
    xmlNodePtr fills_node = child_named(root, "fills");
    if (fills_node) {
        fills.clear();
        for (xmlNodePtr node = fills_node->children; node; node = node->next) {
            if (!name_is(node, "fill")) continue;
            if (fills.size() >= MaxOoxmlStyles) return fail(error, "OOXML fill table exceeds the supported limit");
            uint32_t background = 0xffffff;
            xmlNodePtr pattern = child_named(node, "patternFill");
            Text pattern_type;
            if (pattern && property(pattern, "patternType", pattern_type) && pattern_type == "solid") {
                xmlNodePtr foreground = child_named(pattern, "fgColor");
                xmlNodePtr background_node = child_named(pattern, "bgColor");
                background = parse_color(foreground ? foreground : background_node, background);
            }
            if (!fills.push(background)) return fail(error, "Not enough memory to read OOXML fills");
        }
    }

    Array<uint8_t> borders;
    if (!borders.push(0)) return fail(error, "Not enough memory to read OOXML styles");
    xmlNodePtr borders_node = child_named(root, "borders");
    if (borders_node) {
        borders.clear();
        for (xmlNodePtr node = borders_node->children; node; node = node->next) {
            if (!name_is(node, "border")) continue;
            if (borders.size() >= MaxOoxmlStyles) return fail(error, "OOXML border table exceeds the supported limit");
            uint8_t flags = 0;
            const char *names[] = {"top", "right", "bottom", "left"};
            for (unsigned side = 0; side < 4; ++side) {
                xmlNodePtr edge = child_named(node, names[side]);
                Text style;
                if (edge && property(edge, "style", style) && !style.empty() && !(style == "none"))
                    flags |= static_cast<uint8_t>(1u << side);
            }
            if (!borders.push(flags)) return fail(error, "Not enough memory to read OOXML borders");
        }
    }

    Array<NumFormat> custom_formats;
    xmlNodePtr formats_node = child_named(root, "numFmts");
    if (formats_node) {
        for (xmlNodePtr node = formats_node->children; node; node = node->next) {
            if (!name_is(node, "numFmt")) continue;
            if (custom_formats.size() >= MaxOoxmlStyles) return fail(error, "OOXML number format table exceeds the supported limit");
            NumFormat format;
            if (!property_uint(node, "numFmtId", format.id, true) ||
                !property(node, "formatCode", format.code, true) || format.code.empty() ||
                !custom_formats.push(static_cast<NumFormat &&>(format)))
                return fail(error, "Invalid OOXML number format entry");
        }
    }

    xmlNodePtr xfs = child_named(root, "cellXfs");
    if (!xfs) return fail(error, "OOXML styles part has no cell format table");
    for (xmlNodePtr node = xfs->children; node; node = node->next) {
        if (!name_is(node, "xf")) continue;
        if (styles.size() >= MaxOoxmlStyles) return fail(error, "OOXML cell style table exceeds the supported limit");
        unsigned font_id = 0, fill_id = 0, border_id = 0, format_id = 0;
        if (!property_uint(node, "fontId", font_id) || !property_uint(node, "fillId", fill_id) ||
            !property_uint(node, "borderId", border_id) || !property_uint(node, "numFmtId", format_id) ||
            font_id >= fonts.size() || fill_id >= fills.size() || border_id >= borders.size())
            return fail(error, "OOXML cell style refers to a missing style resource");
        Style style;
        style.size = fonts[font_id].size;
        style.bold = fonts[font_id].bold;
        style.italic = fonts[font_id].italic;
        style.foreground = fonts[font_id].foreground;
        style.background = fills[fill_id];
        style.borders = borders[border_id];
        const char *format_code = nullptr;
        for (size_t i = 0; i < custom_formats.size(); ++i)
            if (custom_formats[i].id == format_id) { format_code = custom_formats[i].code.c_str(); break; }
        style.format = classify_format(format_id, format_code);
        xmlNodePtr alignment = child_named(node, "alignment");
        if (alignment) {
            Text horizontal, wrap;
            if (!property(alignment, "horizontal", horizontal) || !property(alignment, "wrapText", wrap))
                return fail(error, "Invalid OOXML cell alignment");
            if (horizontal == "left" || horizontal == "distributed" || horizontal == "fill")
                style.alignment = Alignment::Left;
            else if (horizontal == "center" || horizontal == "centerContinuous")
                style.alignment = Alignment::Center;
            else if (horizontal == "right") style.alignment = Alignment::Right;
            style.wrap = wrap == "1" || wrap == "true";
        }
        if (!styles.push(style)) return fail(error, "Not enough memory to read OOXML cell styles");
    }
    if (styles.empty()) return fail(error, "OOXML styles part has no cell styles");
    return true;
}

bool parse_shared_strings(const Package &package, const char *part_name,
                          Array<SharedTextValue> &strings, Text &error) {
    DocumentGuard document{parse_part(package, part_name, error)};
    if (!document.value) return false;
    xmlNodePtr root = xmlDocGetRootElement(document.value);
    if (!spreadsheet_root(root, "sst")) return fail(error, "Invalid OOXML shared string part");
    size_t aggregate = 0;
    for (xmlNodePtr node = root->children; node; node = node->next) {
        if (!name_is(node, "si")) continue;
        if (strings.size() >= MaxOoxmlSharedStrings)
            return fail(error, "OOXML shared string table exceeds the worksheet cell limit");
        SharedTextValue item;
        if (!collect_text(node, item.value, aggregate))
            return fail(error, "OOXML shared string exceeds supported text limits");
        if (!strings.push(static_cast<SharedTextValue &&>(item)))
            return fail(error, "Not enough memory to read OOXML shared strings");
    }
    return true;
}

bool parse_cell_style(const char *value, const Array<Style> &styles, Style &style) {
    if (!value || !*value) { style = styles.empty() ? Style{} : styles[0]; return true; }
    char *end = nullptr;
    unsigned long index = strtoul(value, &end, 10);
    if (end == value || *end || index >= styles.size()) return false;
    style = styles[static_cast<size_t>(index)];
    return true;
}

bool number_text(const Text &text, double &value) {
    if (text.empty()) return false;
    char *end = nullptr;
    value = strtod(text.c_str(), &end);
    return end != text.c_str() && !*end && isfinite(value);
}

bool parse_shared_formula_masters(xmlNodePtr sheet_data, SharedFormulas &shared,
                                  Text &error) {
    for (xmlNodePtr row = sheet_data ? sheet_data->children : nullptr; row; row = row->next) {
        if (!name_is(row, "row")) continue;
        for (xmlNodePtr cell = row->children; cell; cell = cell->next) {
            if (!name_is(cell, "c")) continue;
            xmlNodePtr formula_node = child_named(cell, "f");
            if (!formula_node) continue;
            Text formula_type;
            if (!property(formula_node, "t", formula_type)) return fail(error, "Invalid shared formula type");
            if (!(formula_type == "shared")) continue;
            Text body;
            if (!content(formula_node, body)) return fail(error, "Invalid shared formula text");
            if (body.empty()) continue;
            if (body.size() + 1 > MaxTextBytes || shared.entries.size() >= MaxCells)
                return fail(error, "Shared formula exceeds the supported limits");
            unsigned index;
            if (!property_uint(formula_node, "si", index, true)) return fail(error, "Invalid shared formula index");
            Text address;
            int row_index, column_index;
            if (!property(cell, "r", address, true) || !parse_address(address.c_str(), row_index, column_index))
                return fail(error, "Shared formula has an invalid cell address");
            if (shared.find(index)) return fail(error, "Duplicate shared formula master");
            SharedFormula master;
            master.index = index;
            master.row = row_index;
            master.column = column_index;
            master.formula = static_cast<Text &&>(body);
            if (!shared.add(static_cast<SharedFormula &&>(master)))
                return fail(error, "Not enough memory to read shared formulas");
        }
    }
    return true;
}

bool formula_input(const Text &formula, Text &input) {
    if (formula.empty() || formula.size() >= MaxTextBytes ||
        !xml_text_valid(formula.c_str(), formula.size())) return false;
    Bytes bytes;
    return bytes.character('=') && bytes.append(formula.c_str(), formula.size()) &&
        input.set(reinterpret_cast<const char *>(bytes.data), bytes.size);
}

bool fixed_digits(const char *text, size_t offset, size_t count, unsigned &number) {
    number = 0;
    for (size_t i = 0; i < count; ++i) {
        const char c = text[offset + i];
        if (c < '0' || c > '9') return false;
        number = number * 10 + static_cast<unsigned>(c - '0');
    }
    return true;
}

bool iso_date_number(const Text &value, double &serial) {
    const char *text = value.c_str();
    if (value.size() < 10 || text[4] != '-' || text[7] != '-') return false;
    unsigned year, month, day;
    if (!fixed_digits(text, 0, 4, year) || !fixed_digits(text, 5, 2, month) ||
        !fixed_digits(text, 8, 2, day) || year < 1 || month < 1 || month > 12) return false;
    const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = !(year % 4) && ((year % 100) || !(year % 400));
    if (day < 1 || day > days[month - 1] + (month == 2 && leap ? 1u : 0u)) return false;
    serial = static_cast<double>(date_serial(static_cast<int>(year), static_cast<int>(month), static_cast<int>(day)));
    if (value.size() == 10) return true;
    if (value.size() < 19 || text[10] != 'T' || text[13] != ':' || text[16] != ':') return false;
    unsigned hour, minute, second;
    if (!fixed_digits(text, 11, 2, hour) || !fixed_digits(text, 14, 2, minute) ||
        !fixed_digits(text, 17, 2, second) || hour > 23 || minute > 59 || second > 59) return false;
    double seconds = hour * 3600.0 + minute * 60.0 + second;
    size_t cursor = 19;
    if (cursor < value.size() && text[cursor] == '.') {
        ++cursor;
        const size_t start = cursor;
        double scale = 0.1;
        while (cursor < value.size() && text[cursor] >= '0' && text[cursor] <= '9') {
            seconds += (text[cursor++] - '0') * scale;
            scale *= 0.1;
        }
        if (cursor == start) return false;
    }
    if (cursor < value.size() && text[cursor] == 'Z') ++cursor;
    else if (cursor < value.size() && (text[cursor] == '+' || text[cursor] == '-')) {
        const bool positive = text[cursor] == '+';
        unsigned zone_hour, zone_minute;
        if (value.size() - cursor != 6 || text[cursor + 3] != ':' ||
            !fixed_digits(text, cursor + 1, 2, zone_hour) ||
            !fixed_digits(text, cursor + 4, 2, zone_minute) ||
            zone_hour > 14 || zone_minute > 59 || (zone_hour == 14 && zone_minute)) return false;
        const double offset = zone_hour * 3600.0 + zone_minute * 60.0;
        seconds += positive ? -offset : offset;
        cursor += 6;
    }
    if (cursor != value.size()) return false;
    serial += seconds / 86400.0;
    return isfinite(serial);
}

bool parse_sheet(const Package &package, const char *part_name, const Array<Style> &styles,
                 const Array<SharedTextValue> &shared_strings,
                 Sheet &sheet, size_t &total_cells, Text &error) {
    DocumentGuard document{parse_part(package, part_name, error)};
    if (!document.value) return false;
    xmlNodePtr root = xmlDocGetRootElement(document.value);
    if (!spreadsheet_root(root, "worksheet")) return fail(error, "Invalid OOXML worksheet part");

    xmlNodePtr views = child_named(root, "sheetViews");
    xmlNodePtr view = child_named(views, "sheetView");
    if (view) {
        Text show_grid, zoom;
        if (!property(view, "showGridLines", show_grid) || !property(view, "zoomScale", zoom))
            return fail(error, "Invalid OOXML worksheet view");
        if (show_grid == "0" || show_grid == "false") sheet.gridlines = false;
        if (!zoom.empty()) {
            char *end = nullptr;
            long value = strtol(zoom.c_str(), &end, 10);
            if (end == zoom.c_str() || *end || value < 25 || value > 400)
                return fail(error, "OOXML worksheet zoom is outside the supported range");
            sheet.zoom = static_cast<int>(value);
        }
        xmlNodePtr pane = child_named(view, "pane");
        if (pane) {
            Text xsplit, ysplit;
            if (!property(pane, "xSplit", xsplit) || !property(pane, "ySplit", ysplit))
                return fail(error, "Invalid OOXML frozen pane");
            Text state;
            if (!property(pane, "state", state)) return fail(error, "Invalid OOXML pane state");
            if (state == "frozen" || state == "frozenSplit") {
                sheet.freeze_column = !xsplit.empty() && !(xsplit == "0");
                sheet.freeze_row = !ysplit.empty() && !(ysplit == "0");
            }
        }
    }

    xmlNodePtr sheet_data = child_named(root, "sheetData");
    SharedFormulas shared_formulas;
    if (!parse_shared_formula_masters(sheet_data, shared_formulas, error)) return false;
    int previous_row = -1, previous_column = -1;
    for (xmlNodePtr row = sheet_data ? sheet_data->children : nullptr; row; row = row->next) {
        if (!name_is(row, "row")) continue;
        Text row_number;
        unsigned row_index = 0;
        if (property(row, "r", row_number) && !row_number.empty()) {
            if (!property_uint(row, "r", row_index, true) || !row_index || row_index > MaxRows)
                return fail(error, "OOXML worksheet row is outside supported bounds");
        }
        Text height;
        if (!property(row, "ht", height)) return fail(error, "Invalid OOXML row height");
        if (!height.empty()) {
            double points;
            if (!row_index || !number_text(height, points) || points < 0 || points > 3072)
                return fail(error, "OOXML row height is outside supported bounds");
            if (sheet.row_heights.size() < row_index && !sheet.row_heights.resize(row_index))
                return fail(error, "Not enough memory to import OOXML row heights");
            sheet.row_heights[row_index - 1] = static_cast<int>(points / 0.75 + 0.5);
        }
        for (xmlNodePtr cell = row->children; cell; cell = cell->next) {
            if (!name_is(cell, "c")) continue;
            if (total_cells >= MaxCells) return fail(error, "OOXML workbook exceeds the cell limit");
            Text address, type, style_attribute;
            int cell_row = 0, cell_column = 0;
            if (!property(cell, "r", address, true) || !parse_address(address.c_str(), cell_row, cell_column) ||
                !property(cell, "t", type) || !property(cell, "s", style_attribute))
                return fail(error, "OOXML cell has invalid attributes or coordinates");
            if (row_index && static_cast<unsigned>(cell_row + 1) != row_index)
                return fail(error, "OOXML cell address does not match its row");
            if (cell_row < previous_row || (cell_row == previous_row && cell_column <= previous_column))
                return fail(error, "OOXML worksheet cells are duplicated or out of order");
            previous_row = cell_row;
            previous_column = cell_column;
            Style style;
            if (!parse_cell_style(style_attribute.c_str(), styles, style))
                return fail(error, "OOXML cell refers to an unsupported style");

            xmlNodePtr formula_node = child_named(cell, "f");
            xmlNodePtr value_node = child_named(cell, "v");
            Text input;
            bool literal = false;
            if (formula_node) {
                Text formula, formula_type;
                if (!content(formula_node, formula) || !property(formula_node, "t", formula_type))
                    return fail(error, "Invalid OOXML formula");
                if (formula_type == "array" || formula_type == "dataTable")
                    return fail(error, "Array and data-table formulas are not supported");
                if (formula_type == "shared") {
                    if (formula.empty()) {
                        unsigned index;
                        if (!property_uint(formula_node, "si", index, true))
                            return fail(error, "Invalid shared formula reference");
                        const SharedFormula *master = shared_formulas.find(index);
                        if (!master) return fail(error, "Shared formula master is missing");
                        if (!translate_formula(formula, master->formula.c_str(),
                                               cell_row - master->row, cell_column - master->column))
                            return fail(error, "Could not expand shared formula");
                    }
                } else if (formula.empty()) return fail(error, "OOXML formula is empty");
                if (!formula_input(formula, input)) return fail(error, "Not enough memory to read OOXML formula");
            } else if (type == "inlineStr") {
                xmlNodePtr inline_string = child_named(cell, "is");
                size_t aggregate = 0;
                if (!inline_string || !collect_text(inline_string, input, aggregate))
                    return fail(error, "Invalid inline OOXML string");
                literal = true;
            } else if (!value_node) {
                input.clear();
            } else {
                Text value;
                if (!content(value_node, value) || value.size() > MaxTextBytes ||
                    !xml_text_valid(value.c_str(), value.size()))
                    return fail(error, "OOXML cell value exceeds supported text limits");
                if (type == "s") {
                    char *end = nullptr;
                    unsigned long index = strtoul(value.c_str(), &end, 10);
                    if (end == value.c_str() || *end || index >= shared_strings.size())
                        return fail(error, "OOXML cell refers to a missing shared string");
                    input = shared_strings[static_cast<size_t>(index)].value;
                    literal = true;
                } else if (type == "str") {
                    if (!decode_spreadsheet_text(input, value.c_str(), value.size()))
                        return fail(error, "Invalid escaped OOXML string value");
                    literal = true;
                } else if (type == "b") {
                    if (value == "0") { if (!input.set("FALSE")) return fail(error, "Not enough memory to import OOXML boolean"); }
                    else if (value == "1") { if (!input.set("TRUE")) return fail(error, "Not enough memory to import OOXML boolean"); }
                    else return fail(error, "Invalid OOXML boolean cell value");
                } else if (type == "e") {
                    if (!decode_spreadsheet_text(input, value.c_str(), value.size()))
                        return fail(error, "Invalid escaped OOXML error value");
                    literal = true;
                } else if (type == "d") {
                    double date;
                    if (!iso_date_number(value, date))
                        return fail(error, "Invalid ISO date in OOXML cell");
                    char serial[64];
                    snprintf(serial, sizeof(serial), "%.17g", date);
                    if (!input.set(serial)) return fail(error, "Not enough memory to import OOXML date");
                    style.format = NumberFormat::Date;
                } else if (type.empty() || type == "n") {
                    double number;
                    if (!number_text(value, number)) return fail(error, "Invalid numeric OOXML cell value");
                    input = static_cast<Text &&>(value);
                } else return fail(error, "OOXML cell uses an unsupported value type");
            }

            if (!input.empty() && !sheet.set_input(cell_row, cell_column, input.c_str(), literal))
                return fail(error, "Could not store OOXML worksheet cell");
            if (!(style == Style{}) && !sheet.set_style(cell_row, cell_column, style))
                return fail(error, "Could not store OOXML cell formatting");
            ++total_cells;
        }
    }

    xmlNodePtr merges = child_named(root, "mergeCells");
    for (xmlNodePtr node = merges ? merges->children : nullptr; node; node = node->next) {
        if (!name_is(node, "mergeCell")) continue;
        Text reference;
        Range range;
        if (!property(node, "ref", reference, true) || !parse_cell_range(reference.c_str(), range) ||
            range.area() == 1 || sheet.merges.size() >= MaxCells || !sheet.merges.push(range))
            return fail(error, "Invalid or excessive OOXML merged range");
    }

    xmlNodePtr columns = child_named(root, "cols");
    for (xmlNodePtr node = columns ? columns->children : nullptr; node; node = node->next) {
        if (!name_is(node, "col")) continue;
        unsigned first = 0, last = 0;
        if (!property_uint(node, "min", first, true) || !property_uint(node, "max", last, true) ||
            !first || last < first || last > MaxCols) return fail(error, "Invalid OOXML column range");
        Text width;
        if (!property(node, "width", width)) return fail(error, "Invalid OOXML column width");
        if (width.empty()) continue;
        char *end = nullptr;
        double characters = strtod(width.c_str(), &end);
        if (end == width.c_str() || *end || !isfinite(characters) || characters < 0 || characters > 585)
            return fail(error, "OOXML column width is outside supported bounds");
        int pixels = static_cast<int>((characters < 1.0 ? characters * 12.0 : characters * 7.0 + 5.0) + 0.5);
        if (pixels > 4096) return fail(error, "OOXML column width exceeds the supported pixel size");
        size_t needed = last;
        if (sheet.column_widths.size() < needed && !sheet.column_widths.resize(needed))
            return fail(error, "Not enough memory to import OOXML column widths");
        for (unsigned column = first; column <= last; ++column) sheet.column_widths[column - 1] = pixels;
    }

    return true;
}

bool parse_workbook(const Package &package, Workbook &candidate, Text &error) {
    Array<Relationship> root_relationships;
    if (!parse_relationships(package, "_rels/.rels", root_relationships, error)) return false;
    const Relationship *office_document = nullptr;
    for (size_t i = 0; i < root_relationships.size(); ++i) {
        if (type_ends_with(root_relationships[i].type, "/officeDocument")) {
            if (office_document) return fail(error, "OOXML package has multiple office document relationships");
            office_document = &root_relationships[i];
        }
    }
    if (!office_document) return fail(error, "OOXML package has no office document relationship");
    char workbook_path[2048];
    if (!resolve_relation(*office_document, "", workbook_path, sizeof(workbook_path), error)) return false;
    if (!validate_content_type(package, workbook_path, error)) return false;

    Array<Relationship> workbook_relationships;
    char relationships_path[2048];
    if (!reliefos::ooxml::relationship_part_name(workbook_path, relationships_path, sizeof(relationships_path)) ||
        !parse_relationships(package, relationships_path, workbook_relationships, error))
        return fail(error, "Could not read OOXML workbook relationships");
    DocumentGuard workbook_document{parse_part(package, workbook_path, error)};
    if (!workbook_document.value) return false;
    xmlNodePtr workbook = xmlDocGetRootElement(workbook_document.value);
    if (!spreadsheet_root(workbook, "workbook")) return fail(error, "Invalid OOXML workbook part");

    bool date_1904 = false;
    xmlNodePtr properties = child_named(workbook, "workbookPr");
    if (properties) {
        Text date_system;
        if (!property(properties, "date1904", date_system)) return fail(error, "Invalid OOXML date system");
        date_1904 = date_system == "1" || date_system == "true";
    }
    if (date_1904) return fail(error, "The 1904 workbook date system is not supported");

    char styles_path[2048]{};
    char shared_strings_path[2048]{};
    bool has_styles = false, has_shared_strings = false;
    for (size_t i = 0; i < workbook_relationships.size(); ++i) {
        const Relationship &relation = workbook_relationships[i];
        if (type_ends_with(relation.type, "/styles")) {
            if (has_styles || !resolve_relation(relation, workbook_path, styles_path, sizeof(styles_path), error))
                return fail(error, "Invalid OOXML styles relationship");
            has_styles = true;
        } else if (type_ends_with(relation.type, "/sharedStrings")) {
            if (has_shared_strings || !resolve_relation(relation, workbook_path, shared_strings_path,
                                                        sizeof(shared_strings_path), error))
                return fail(error, "Invalid OOXML shared strings relationship");
            has_shared_strings = true;
        }
    }

    Array<Style> styles;
    Style default_style;
    if (has_styles) {
        if (!parse_styles(package, styles_path, styles, error)) return false;
    } else if (!styles.push(default_style)) return fail(error, "Not enough memory to initialize OOXML styles");
    Array<SharedTextValue> shared_strings;
    if (has_shared_strings && !parse_shared_strings(package, shared_strings_path, shared_strings, error)) return false;

    xmlNodePtr sheets_node = child_named(workbook, "sheets");
    if (!sheets_node) return fail(error, "OOXML workbook has no worksheet list");
    candidate.sheets.clear();
    candidate.next_id = 1;
    candidate.active_id = 0;
    unsigned active_tab = 0;
    xmlNodePtr book_views = child_named(workbook, "bookViews");
    xmlNodePtr workbook_view = child_named(book_views, "workbookView");
    if (workbook_view && !property_uint(workbook_view, "activeTab", active_tab))
        return fail(error, "Invalid active worksheet index");
    size_t sheet_count = 0;
    size_t total_cells = 0;
    size_t sheet_index = 0;
    for (xmlNodePtr node = sheets_node->children; node; node = node->next) {
        if (!name_is(node, "sheet")) continue;
        if (sheet_count >= MaxSheets) return fail(error, "OOXML workbook exceeds the worksheet limit");
        Text name, relationship_id;
        if (!property(node, "name", name, true) || name.empty() ||
            !property(node, "id", relationship_id, true) || relationship_id.empty() ||
            !valid_sheet_name(name.c_str())) return fail(error, "Invalid OOXML worksheet name or relationship");
        uint32_t identifier = static_cast<uint32_t>(sheet_index + 1);
        for (size_t i = 0; i < candidate.sheets.size(); ++i)
            if (!strcasecmp(candidate.sheets[i].name.c_str(), name.c_str()))
                return fail(error, "OOXML workbook contains duplicate worksheet names");
        const Relationship *relation = find_relation(workbook_relationships, relationship_id);
        if (!relation || !type_ends_with(relation->type, "/worksheet"))
            return fail(error, "OOXML worksheet relationship is missing or invalid");
        char sheet_path[2048];
        if (!resolve_relation(*relation, workbook_path, sheet_path, sizeof(sheet_path), error)) return false;
        Sheet sheet;
        sheet.id = identifier;
        sheet.name = static_cast<Text &&>(name);
        if (!parse_sheet(package, sheet_path, styles, shared_strings, sheet, total_cells, error)) return false;
        if (!candidate.sheets.push(static_cast<Sheet &&>(sheet)))
            return fail(error, "Not enough memory to import OOXML worksheet");
        if (sheet_index == active_tab) candidate.active_id = identifier;
        ++sheet_count;
        ++sheet_index;
    }
    if (!sheet_count || active_tab >= sheet_count) return fail(error, "OOXML workbook active worksheet is invalid");
    candidate.next_id = static_cast<uint32_t>(sheet_count + 1);
    candidate.revision = 1;
    if (!validate_workbook_for_save(candidate, error)) return false;
    if (!recalculate(candidate)) return fail(error, "Could not calculate imported OOXML workbook");
    return true;
}

bool append_xml(Bytes &bytes, const char *value) {
    return bytes.text(value);
}

bool append_xml_text(Bytes &bytes, const char *value, size_t length) {
    return xml_text_valid(value, length) && bytes.xml_text(value, length);
}

bool append_spreadsheet_text(Bytes &bytes, const char *value, size_t length) {
    if (!valid_utf8(value, length)) return false;
    size_t start = 0;
    for (size_t i = 0; i < length;) {
        const unsigned char first = static_cast<unsigned char>(value[i]);
        size_t width = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
        uint32_t code_point;
        if (width == 1) code_point = first;
        else if (width == 2) code_point = ((first & 0x1f) << 6) |
            (static_cast<unsigned char>(value[i + 1]) & 0x3f);
        else if (width == 3) code_point = ((first & 0x0f) << 12) |
            ((static_cast<unsigned char>(value[i + 1]) & 0x3f) << 6) |
            (static_cast<unsigned char>(value[i + 2]) & 0x3f);
        else code_point = ((first & 0x07) << 18) |
            ((static_cast<unsigned char>(value[i + 1]) & 0x3f) << 12) |
            ((static_cast<unsigned char>(value[i + 2]) & 0x3f) << 6) |
            (static_cast<unsigned char>(value[i + 3]) & 0x3f);
        bool escaped_sequence = false;
        if (code_point == '_' && i + 7 <= length && value[i + 1] == 'x' && value[i + 6] == '_') {
            escaped_sequence = true;
            for (size_t digit = 0; digit < 4; ++digit) {
                const char c = value[i + 2 + digit];
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                      (c >= 'A' && c <= 'F'))) { escaped_sequence = false; break; }
            }
        }
        const bool xml_forbidden = (code_point < 0x20 && code_point != 0x09 &&
                                    code_point != 0x0a && code_point != 0x0d) ||
                                   code_point == 0xfffe || code_point == 0xffff;
        if (escaped_sequence || xml_forbidden) {
            if (!bytes.xml_text(value + start, i - start)) return false;
            if (escaped_sequence) {
                if (!bytes.text("_x005F_") || !bytes.xml_text(value + i + 1, 6)) return false;
                i += 7;
            } else {
                char escape[16];
                const int count = snprintf(escape, sizeof(escape), "_x%04X_", static_cast<unsigned>(code_point));
                if (count != 7 || !bytes.append(escape, static_cast<size_t>(count))) return false;
                i += width;
            }
            start = i;
            continue;
        }
        i += width;
    }
    return bytes.xml_text(value + start, length - start);
}

bool add_xml_part(Package &package, const char *name, const Bytes &bytes, Text &error) {
    char detail[256]{};
    if (!package.add(name, bytes.data, bytes.size, detail, sizeof(detail))) return fail_xml(error, detail);
    return true;
}

bool append_format(Bytes &bytes, const char *format, unsigned value) {
    char buffer[64];
    int length = snprintf(buffer, sizeof(buffer), format, value);
    return length > 0 && static_cast<size_t>(length) < sizeof(buffer) && bytes.append(buffer, static_cast<size_t>(length));
}

struct StyleTable {
    Style styles[MaxOoxmlStyles]{};
    size_t count = 0;
    size_t slots[MaxOoxmlStyles * 2]{};

    static uint64_t hash(const Style &style) {
        uint64_t value = 1469598103934665603ULL;
        const uint32_t fields[] = {style.foreground, style.background, style.size,
            style.bold, style.italic, style.wrap, style.borders,
            static_cast<uint32_t>(style.alignment), static_cast<uint32_t>(style.format)};
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            uint32_t field = fields[i];
            for (unsigned byte = 0; byte < 4; ++byte) {
                value ^= static_cast<unsigned char>(field >> (byte * 8));
                value *= 1099511628211ULL;
            }
        }
        return value;
    }

    bool add(const Style &style, unsigned &index) {
        size_t slot = static_cast<size_t>(hash(style)) & (MaxOoxmlStyles * 2 - 1);
        for (size_t attempts = 0; attempts < MaxOoxmlStyles * 2; ++attempts) {
            if (!slots[slot]) {
                if (count >= MaxOoxmlStyles) return false;
                styles[count] = style;
                index = static_cast<unsigned>(count);
                slots[slot] = count + 1;
                ++count;
                return true;
            }
            size_t found = slots[slot] - 1;
            if (styles[found] == style) { index = static_cast<unsigned>(found); return true; }
            slot = (slot + 1) & (MaxOoxmlStyles * 2 - 1);
        }
        return false;
    }
};

bool style_index(const StyleTable &table, const Style &style, unsigned &index) {
    if (style == Style{}) { index = 0; return true; }
    size_t slot = static_cast<size_t>(StyleTable::hash(style)) & (MaxOoxmlStyles * 2 - 1);
    for (size_t attempts = 0; attempts < MaxOoxmlStyles * 2; ++attempts) {
        if (!table.slots[slot]) return false;
        size_t found = table.slots[slot] - 1;
        if (table.styles[found] == style) { index = static_cast<unsigned>(found); return true; }
        slot = (slot + 1) & (MaxOoxmlStyles * 2 - 1);
    }
    return false;
}

bool collect_styles(const Workbook &book, StyleTable &styles, Text &error) {
    unsigned index = 0;
    if (!styles.add(Style{}, index) || index != 0) return fail(error, "Could not initialize OOXML style table");
    for (size_t i = 0; i < book.sheets.size(); ++i) {
        const Sheet &sheet = book.sheets[i];
        for (size_t j = 0; j < sheet.cells.size(); ++j)
            if (!styles.add(sheet.cells[j].style, index))
                return fail(error, "Workbook uses more cell styles than XLSX export supports");
    }
    return true;
}

unsigned output_format_id(NumberFormat format) {
    switch (format) {
    case NumberFormat::Number: return 4;
    case NumberFormat::Percent: return 10;
    case NumberFormat::Currency: return 164;
    case NumberFormat::Date: return 14;
    case NumberFormat::Time: return 20;
    case NumberFormat::General: return 0;
    }
    return 0;
}

bool output_style_xml(const StyleTable &styles, Bytes &xml) {
    const size_t count = styles.count;
    if (!append_xml(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">") ||
        !append_xml(xml, "<numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"$#,##0.00\"/></numFmts><fonts count=\"") ||
        !append_format(xml, "%u", static_cast<unsigned>(count)) || !append_xml(xml, "\">")) return false;
    for (size_t i = 0; i < count; ++i) {
        const Style &style = styles.styles[i];
        char rgb[16];
        snprintf(rgb, sizeof(rgb), "FF%06X", style.foreground & 0xffffff);
        if (!append_xml(xml, "<font><name val=\"Calibri\"/>")) return false;
        if (style.bold && !append_xml(xml, "<b/>")) return false;
        if (style.italic && !append_xml(xml, "<i/>")) return false;
        if (!append_xml(xml, "<color rgb=\"") || !xml.xml_text(rgb, strlen(rgb)) ||
            !append_xml(xml, "\"/><sz val=\"") || !append_format(xml, "%u", style.size) ||
            !append_xml(xml, "\"/></font>")) return false;
    }
    if (!append_xml(xml, "</fonts><fills count=\"") || !append_format(xml, "%u", static_cast<unsigned>(count + 2)) ||
        !append_xml(xml, "\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>")) return false;
    for (size_t i = 0; i < count; ++i) {
        char rgb[16];
        snprintf(rgb, sizeof(rgb), "FF%06X", styles.styles[i].background & 0xffffff);
        if (!append_xml(xml, "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"") ||
            !xml.xml_text(rgb, strlen(rgb)) || !append_xml(xml, "\"/><bgColor indexed=\"64\"/></patternFill></fill>")) return false;
    }
    if (!append_xml(xml, "</fills><borders count=\"") || !append_format(xml, "%u", static_cast<unsigned>(count)) ||
        !append_xml(xml, "\">")) return false;
    const char *side_names[] = {"left", "right", "top", "bottom"};
    const unsigned side_flags[] = {3, 1, 0, 2};
    for (size_t i = 0; i < count; ++i) {
        const uint8_t flags = styles.styles[i].borders;
        if (!append_xml(xml, "<border>")) return false;
        for (unsigned side = 0; side < 4; ++side) {
            if (!append_xml(xml, "<") || !append_xml(xml, side_names[side])) return false;
            if (flags & (1u << side_flags[side])) {
                if (!append_xml(xml, " style=\"thin\"><color auto=\"1\"/></" ) ||
                    !append_xml(xml, side_names[side]) || !append_xml(xml, ">")) return false;
            } else if (!append_xml(xml, "/>")) return false;
        }
        if (!append_xml(xml, "<diagonal/></border>")) return false;
    }
    if (!append_xml(xml, "</borders><cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"") ||
        !append_format(xml, "%u", static_cast<unsigned>(count)) || !append_xml(xml, "\">")) return false;
    for (size_t i = 0; i < count; ++i) {
        const Style &style = styles.styles[i];
        if (!append_xml(xml, "<xf numFmtId=\"") || !append_format(xml, "%u", output_format_id(style.format)) ||
            !append_xml(xml, "\" fontId=\"") || !append_format(xml, "%u", static_cast<unsigned>(i)) ||
            !append_xml(xml, "\" fillId=\"") || !append_format(xml, "%u", static_cast<unsigned>(i + 2)) ||
            !append_xml(xml, "\" borderId=\"") || !append_format(xml, "%u", static_cast<unsigned>(i)) ||
            !append_xml(xml, "\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\" applyNumberFormat=\"1\">")) return false;
        if (style.alignment != Alignment::Auto || style.wrap) {
            if (!append_xml(xml, "<alignment")) return false;
            if (style.alignment == Alignment::Left && !append_xml(xml, " horizontal=\"left\"")) return false;
            if (style.alignment == Alignment::Center && !append_xml(xml, " horizontal=\"center\"")) return false;
            if (style.alignment == Alignment::Right && !append_xml(xml, " horizontal=\"right\"")) return false;
            if (style.wrap && !append_xml(xml, " wrapText=\"1\"")) return false;
            if (!append_xml(xml, "/>")) return false;
        }
        if (!append_xml(xml, "</xf>")) return false;
    }
    return append_xml(xml, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>");
}

bool append_cell_reference(Bytes &xml, int row, int column) {
    char label[8], digits[32];
    if (!column_label(column, label, sizeof(label))) return false;
    int length = snprintf(digits, sizeof(digits), "%d", row + 1);
    return length > 0 && static_cast<size_t>(length) < sizeof(digits) &&
        xml.text(label) && xml.append(digits, static_cast<size_t>(length));
}

bool append_range_reference(Bytes &xml, const Range &range) {
    return append_cell_reference(xml, range.r1, range.c1) && xml.character(':') &&
        append_cell_reference(xml, range.r2, range.c2);
}

bool append_cell_xml(Bytes &xml, const Cell &cell, const StyleTable &styles) {
    unsigned style = 0;
    if (!style_index(styles, cell.style, style) || !append_xml(xml, "<c r=\"") ||
        !append_cell_reference(xml, cell.row, cell.col) || !append_xml(xml, "\"")) return false;
    if (style && (!append_xml(xml, " s=\"") || !append_format(xml, "%u", style) || !append_xml(xml, "\""))) return false;
    const char *input = cell.input.c_str();
    if (!cell.literal && input[0] == '=') {
        if (!append_xml(xml, "><f>") || !append_xml_text(xml, input + 1, strlen(input + 1)) || !append_xml(xml, "</f></c>")) return false;
        return true;
    }
    if (cell.literal) {
        if (!append_xml(xml, " t=\"inlineStr\"><is><t xml:space=\"preserve\">")) return false;
        if (!append_spreadsheet_text(xml, input, cell.input.size())) return false;
        return append_xml(xml, "</t></is></c>");
    }
    if (!strcmp(input, "TRUE") || !strcmp(input, "FALSE"))
        return append_xml(xml, " t=\"b\"><v>") && append_xml(xml, input[0] == 'T' ? "1" : "0") && append_xml(xml, "</v></c>");
    double number;
    if (number_text(cell.input, number))
        return append_xml(xml, "><v>") && append_xml_text(xml, input, cell.input.size()) && append_xml(xml, "</v></c>");
    if (cell.input.empty()) return append_xml(xml, "/>");
    if (!append_xml(xml, " t=\"inlineStr\"><is><t xml:space=\"preserve\">")) return false;
    return append_spreadsheet_text(xml, input, cell.input.size()) && append_xml(xml, "</t></is></c>");
}

bool output_sheet_xml(const Sheet &sheet, const StyleTable &styles, Bytes &xml) {
    if (!append_xml(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetViews><sheetView workbookViewId=\"0\"")) return false;
    if (!sheet.gridlines && !append_xml(xml, " showGridLines=\"0\"")) return false;
    if (sheet.zoom != 100 && (!append_xml(xml, " zoomScale=\"") || !append_format(xml, "%u", static_cast<unsigned>(sheet.zoom)) || !append_xml(xml, "\""))) return false;
    if (!append_xml(xml, ">")) return false;
    if (sheet.freeze_row || sheet.freeze_column) {
        const unsigned xsplit = sheet.freeze_column ? 1 : 0;
        const unsigned ysplit = sheet.freeze_row ? 1 : 0;
        char top_left[16];
        const char *column = sheet.freeze_column ? "B" : "A";
        const char *row = sheet.freeze_row ? "2" : "1";
        snprintf(top_left, sizeof(top_left), "%s%s", column, row);
        if (!append_xml(xml, "<pane") || (xsplit && !append_xml(xml, " xSplit=\"1\"")) ||
            (ysplit && !append_xml(xml, " ySplit=\"1\"")) || !append_xml(xml, " topLeftCell=\"") ||
            !append_xml(xml, top_left) || !append_xml(xml, "\" activePane=\"") ||
            !append_xml(xml, xsplit && ysplit ? "bottomRight" : xsplit ? "topRight" : "bottomLeft") ||
            !append_xml(xml, "\" state=\"frozen\"/>")) return false;
    }
    if (!append_xml(xml, "</sheetView></sheetViews>")) return false;
    bool has_columns = false;
    for (size_t i = 0; i < sheet.column_widths.size(); ++i) if (sheet.column_widths[i] > 0) has_columns = true;
    if (has_columns) {
        if (!append_xml(xml, "<cols>")) return false;
        for (size_t i = 0; i < sheet.column_widths.size(); ++i) {
            if (sheet.column_widths[i] <= 0) continue;
            char width[64];
            const double pixels = sheet.column_widths[i];
            snprintf(width, sizeof(width), "%.8f", pixels < 12.0 ? pixels / 12.0 : (pixels - 5.0) / 7.0);
            if (!append_xml(xml, "<col min=\"") || !append_format(xml, "%u", static_cast<unsigned>(i + 1)) ||
                !append_xml(xml, "\" max=\"") || !append_format(xml, "%u", static_cast<unsigned>(i + 1)) ||
                !append_xml(xml, "\" width=\"") || !append_xml(xml, width) ||
                !append_xml(xml, "\" customWidth=\"1\"/>")) return false;
        }
        if (!append_xml(xml, "</cols>")) return false;
    }
    if (!append_xml(xml, "<sheetData>")) return false;
    size_t cell_index = 0;
    size_t row_height_index = 0;
    while (cell_index < sheet.cells.size() || row_height_index < sheet.row_heights.size()) {
        while (row_height_index < sheet.row_heights.size() && sheet.row_heights[row_height_index] <= 0)
            ++row_height_index;
        int cell_row = cell_index < sheet.cells.size() ? sheet.cells[cell_index].row : MaxRows;
        int height_row = row_height_index < sheet.row_heights.size() ? static_cast<int>(row_height_index) : MaxRows;
        int row = cell_row < height_row ? cell_row : height_row;
        if (row >= MaxRows) break;
        if (!append_xml(xml, "<row r=\"") || !append_format(xml, "%u", static_cast<unsigned>(row + 1)) || !append_xml(xml, "\"")) return false;
        if (height_row == row && sheet.row_heights[row_height_index] > 0) {
            char points[64];
            snprintf(points, sizeof(points), "%.2f", sheet.row_heights[row_height_index] * 0.75);
            if (!append_xml(xml, " ht=\"") || !append_xml(xml, points) || !append_xml(xml, "\" customHeight=\"1\"")) return false;
        }
        if (!append_xml(xml, ">")) return false;
        while (cell_index < sheet.cells.size() && sheet.cells[cell_index].row == row) {
            if (!append_cell_xml(xml, sheet.cells[cell_index], styles)) return false;
            ++cell_index;
        }
        if (!append_xml(xml, "</row>")) return false;
        if (height_row == row) ++row_height_index;
    }
    if (!append_xml(xml, "</sheetData>")) return false;
    if (!sheet.merges.empty()) {
        if (!append_xml(xml, "<mergeCells count=\"") || !append_format(xml, "%u", static_cast<unsigned>(sheet.merges.size())) || !append_xml(xml, "\">")) return false;
        for (size_t i = 0; i < sheet.merges.size(); ++i)
            if (!append_xml(xml, "<mergeCell ref=\"") || !append_range_reference(xml, sheet.merges[i]) || !append_xml(xml, "\"/>")) return false;
        if (!append_xml(xml, "</mergeCells>")) return false;
    }
    return append_xml(xml, "</worksheet>");
}

bool output_workbook_xml(const Workbook &book, Bytes &xml) {
    if (!append_xml(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><workbookPr date1904=\"0\"/><bookViews><workbookView activeTab=\"")) return false;
    size_t active = 0;
    for (size_t i = 0; i < book.sheets.size(); ++i) if (book.sheets[i].id == book.active_id) active = i;
    if (!append_format(xml, "%u", static_cast<unsigned>(active)) || !append_xml(xml, "\"/></bookViews><sheets>")) return false;
    for (size_t i = 0; i < book.sheets.size(); ++i) {
        const Sheet &sheet = book.sheets[i];
        if (!append_xml(xml, "<sheet name=\"") || !append_spreadsheet_text(xml, sheet.name.c_str(), sheet.name.size()) ||
            !append_xml(xml, "\" sheetId=\"") || !append_format(xml, "%u", static_cast<unsigned>(i + 1)) ||
            !append_xml(xml, "\" r:id=\"rId") || !append_format(xml, "%u", static_cast<unsigned>(i + 1)) ||
            !append_xml(xml, "\"/>")) return false;
    }
    return append_xml(xml, "</sheets><calcPr calcMode=\"auto\" fullCalcOnLoad=\"1\" forceFullCalc=\"1\"/></workbook>");
}

bool output_root_relationships(Bytes &xml) {
    return append_xml(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
}

bool output_workbook_relationships(const Workbook &book, Bytes &xml) {
    if (!append_xml(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">")) return false;
    for (size_t i = 0; i < book.sheets.size(); ++i) {
        if (!append_xml(xml, "<Relationship Id=\"rId") || !append_format(xml, "%u", static_cast<unsigned>(i + 1)) ||
            !append_xml(xml, "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet") ||
            !append_format(xml, "%u", static_cast<unsigned>(i + 1)) || !append_xml(xml, ".xml\"/>")) return false;
    }
    return append_xml(xml, "<Relationship Id=\"rIdStyles\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>");
}

bool output_content_types(const Workbook &book, Bytes &xml) {
    if (!append_xml(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>")) return false;
    for (size_t i = 0; i < book.sheets.size(); ++i)
        if (!append_xml(xml, "<Override PartName=\"/xl/worksheets/sheet") || !append_format(xml, "%u", static_cast<unsigned>(i + 1)) ||
            !append_xml(xml, ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>")) return false;
    return append_xml(xml, "</Types>");
}

bool add_sheet_parts(const Workbook &book, const StyleTable &styles, Package &package, Text &error) {
    for (size_t i = 0; i < book.sheets.size(); ++i) {
        Bytes xml;
        if (!output_sheet_xml(book.sheets[i], styles, xml)) return fail(error, "Could not create OOXML worksheet XML");
        char name[64];
        snprintf(name, sizeof(name), "xl/worksheets/sheet%u.xml", static_cast<unsigned>(i + 1));
        if (!add_xml_part(package, name, xml, error)) return false;
    }
    return true;
}

} // namespace

bool decode_xlsx(const Package &package, Workbook &output, Text &error) {
    Workbook candidate;
    if (!candidate.init()) return fail(error, "Not enough memory to initialize workbook");
    if (!parse_workbook(package, candidate, error)) return false;
    output.sheets.swap(candidate.sheets);
    output.next_id = candidate.next_id;
    output.active_id = candidate.active_id;
    output.revision = candidate.revision;
    output.clock_revision = candidate.clock_revision;
    output.clock_serial = candidate.clock_serial;
    error.clear();
    return true;
}

bool encode_xlsx(const Workbook &book, Package &package, Text &error) {
    if (!validate_workbook_for_save(book, error)) return false;
    StyleTable styles;
    if (!collect_styles(book, styles, error)) return false;
    Bytes content_types, root_relationships, workbook_relationships, workbook_xml, styles_xml;
    if (!output_content_types(book, content_types) || !output_root_relationships(root_relationships) ||
        !output_workbook_relationships(book, workbook_relationships) ||
        !output_workbook_xml(book, workbook_xml) || !output_style_xml(styles, styles_xml))
        return fail(error, "Could not create OOXML workbook parts");
    if (!add_xml_part(package, "[Content_Types].xml", content_types, error) ||
        !add_xml_part(package, "_rels/.rels", root_relationships, error) ||
        !add_xml_part(package, "xl/_rels/workbook.xml.rels", workbook_relationships, error) ||
        !add_xml_part(package, "xl/workbook.xml", workbook_xml, error) ||
        !add_xml_part(package, "xl/styles.xml", styles_xml, error) ||
        !add_sheet_parts(book, styles, package, error)) return false;
    error.clear();
    return true;
}

} // namespace rx
