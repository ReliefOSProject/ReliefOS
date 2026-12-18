#include "docx.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace rw {
namespace {

using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;
using reliefos::ooxml::parse_xml;
using reliefos::ooxml::relationship_part_name;
using reliefos::ooxml::relationship_target;
using reliefos::ooxml::serialize_xml;

constexpr const char *WordNs = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
constexpr const char *RelNs = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr const char *PackageRelNs = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr const char *ContentTypeNs = "http://schemas.openxmlformats.org/package/2006/content-types";
constexpr const char *DrawingNs = "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
constexpr const char *DrawingMainNs = "http://schemas.openxmlformats.org/drawingml/2006/main";
constexpr const char *PictureNs = "http://schemas.openxmlformats.org/drawingml/2006/picture";
constexpr const char *CoreNs = "http://schemas.openxmlformats.org/package/2006/metadata/core-properties";
constexpr const char *DcNs = "http://purl.org/dc/elements/1.1/";
constexpr const char *DctermsNs = "http://purl.org/dc/terms/";

bool set_error(Text &error, const char *message) {
    if (!error.set(message)) error.clear();
    return false;
}

bool set_package_error(Text &error, const char *message) {
    char detail[256];
    snprintf(detail, sizeof(detail), "DOCX: %s", message ? message : "OOXML operation failed");
    return set_error(error, detail);
}

bool element(xmlNodePtr node, const char *name, const char *ns = WordNs) {
    return node && node->type == XML_ELEMENT_NODE && node->name &&
        !strcmp(reinterpret_cast<const char *>(node->name), name) && node->ns && node->ns->href &&
        !strcmp(reinterpret_cast<const char *>(node->ns->href), ns);
}

xmlNodePtr child(xmlNodePtr parent, const char *name, const char *ns = WordNs) {
    for (xmlNodePtr node = parent ? parent->children : nullptr; node; node = node->next)
        if (element(node, name, ns)) return node;
    return nullptr;
}

xmlNodePtr descendant(xmlNodePtr parent, const char *name, const char *ns) {
    for (xmlNodePtr node = parent ? parent->children : nullptr; node; node = node->next) {
        if (element(node, name, ns)) return node;
        if (xmlNodePtr nested = descendant(node, name, ns)) return nested;
    }
    return nullptr;
}

bool get_property(xmlNodePtr node, const char *name, Text &output) {
    if (!node) return false;
    xmlChar *value = xmlGetProp(node, BAD_CAST name);
    if (!value) return false;
    bool ok = output.set(reinterpret_cast<const char *>(value));
    xmlFree(value);
    return ok;
}

bool get_ns_property(xmlNodePtr node, const char *name, const char *ns, Text &output) {
    if (!node) return false;
    xmlChar *value = xmlGetNsProp(node, BAD_CAST name, BAD_CAST ns);
    if (!value) return false;
    bool ok = output.set(reinterpret_cast<const char *>(value));
    xmlFree(value);
    return ok;
}

bool content(xmlNodePtr node, Text &output) {
    xmlChar *value = xmlNodeGetContent(node);
    if (!value) return output.set("");
    bool ok = output.set(reinterpret_cast<const char *>(value));
    xmlFree(value);
    return ok;
}

bool parse_integer(const Text &text, long &value) {
    if (text.empty()) return false;
    char *end = nullptr;
    errno = 0;
    long parsed = strtol(text.c_str(), &end, 10);
    if (errno || !end || *end) return false;
    value = parsed;
    return true;
}

long property_integer(xmlNodePtr node, const char *name, long fallback) {
    Text text;
    long value;
    return get_property(node, name, text) && parse_integer(text, value) ? value : fallback;
}

bool property_on(xmlNodePtr node, bool default_value = true) {
    Text value;
    if (!get_property(node, "val", value)) return default_value;
    return strcmp(value.c_str(), "0") && strcmp(value.c_str(), "false") &&
        strcmp(value.c_str(), "off") && strcmp(value.c_str(), "none");
}

bool parse_hex_color(const Text &text, uint32_t &color) {
    if (text.size() != 6) return false;
    uint32_t value = 0;
    for (size_t i = 0; i < 6; ++i) {
        int digit;
        unsigned char c = static_cast<unsigned char>(text.c_str()[i]);
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return false;
        value = (value << 4) | static_cast<unsigned>(digit);
    }
    color = value;
    return true;
}

bool utf8_codepoints(const char *text, size_t length, Array<uint32_t> &points) {
    Text error;
    return decode_utf8(text, length, points, error);
}

bool append_codepoint(Document &document, uint32_t cp, uint16_t style,
                      const ParagraphStyle &paragraph_style) {
    if (document.chars.size() >= MaxChars || !document.chars.push({cp, style})) return false;
    if (cp == '\n') {
        if (document.paragraphs.size() >= MaxParagraphs) return false;
        Paragraph next;
        next.start = document.chars.size();
        next.style = paragraph_style;
        return document.paragraphs.push(static_cast<Paragraph &&>(next));
    }
    return true;
}

bool append_text(Document &document, const char *text, size_t length, uint16_t style,
                 const ParagraphStyle &paragraph_style) {
    Array<uint32_t> points;
    if (!utf8_codepoints(text, length, points)) return false;
    for (size_t i = 0; i < points.size(); ++i) {
        uint32_t cp = points[i];
        if (cp == '\r') continue;
        if (cp == 0) return false;
        if (!append_codepoint(document, cp, style, paragraph_style)) return false;
    }
    return true;
}

bool intern_style(Document &document, const TextStyle &style, uint16_t &index, Text &error) {
    for (size_t i = 0; i < document.styles.size(); ++i)
        if (document.styles[i] == style) { index = static_cast<uint16_t>(i); return true; }
    if (document.styles.size() >= MaxStyles)
        return set_error(error, "DOCX has more character styles than ReliefWord can represent");
    if (!document.styles.push(style)) return set_error(error, "Not enough memory to import DOCX style");
    index = static_cast<uint16_t>(document.styles.size() - 1);
    return true;
}

TextStyle read_run_style(xmlNodePtr run_properties, bool &warning, TextStyle style = {}) {
    for (xmlNodePtr node = run_properties ? run_properties->children : nullptr; node; node = node->next) {
        if (element(node, "b")) style.bold = property_on(node);
        else if (element(node, "i")) style.italic = property_on(node);
        else if (element(node, "u")) {
            Text value;
            style.underline = !get_property(node, "val", value) || strcmp(value.c_str(), "none");
        } else if (element(node, "strike") || element(node, "dstrike")) {
            style.strike = property_on(node);
        } else if (element(node, "sz")) {
            long size = property_integer(node, "val", style.size * 2L);
            if (size >= 8 && size <= 576) style.size = static_cast<uint16_t>((size + 1) / 2);
            else warning = true;
        } else if (element(node, "color")) {
            Text value;
            uint32_t color;
            if (get_property(node, "val", value) && parse_hex_color(value, color)) style.foreground = color;
        } else if (element(node, "highlight")) {
            Text value;
            if (get_property(node, "val", value) && strcmp(value.c_str(), "none")) {
                style.highlight = 1;
                if (!strcmp(value.c_str(), "yellow")) style.background = 0xffff00;
                else if (!strcmp(value.c_str(), "green")) style.background = 0x00ff00;
                else if (!strcmp(value.c_str(), "cyan")) style.background = 0x00ffff;
                else if (!strcmp(value.c_str(), "magenta")) style.background = 0xff00ff;
                else if (!strcmp(value.c_str(), "blue")) style.background = 0x0000ff;
                else if (!strcmp(value.c_str(), "red")) style.background = 0xff0000;
                else if (!strcmp(value.c_str(), "darkBlue")) style.background = 0x000080;
                else if (!strcmp(value.c_str(), "darkCyan")) style.background = 0x008080;
                else if (!strcmp(value.c_str(), "darkGreen")) style.background = 0x008000;
                else if (!strcmp(value.c_str(), "darkMagenta")) style.background = 0x800080;
                else if (!strcmp(value.c_str(), "darkRed")) style.background = 0x800000;
                else if (!strcmp(value.c_str(), "darkYellow")) style.background = 0x808000;
                else if (!strcmp(value.c_str(), "darkGray")) style.background = 0x808080;
                else if (!strcmp(value.c_str(), "lightGray")) style.background = 0xc0c0c0;
                else if (!strcmp(value.c_str(), "black")) style.background = 0x000000;
                else warning = true;
            }
        } else if (element(node, "shd")) {
            Text value;
            uint32_t color;
            if (get_property(node, "fill", value) && parse_hex_color(value, color)) {
                style.background = color;
                style.highlight = 1;
            }
        } else if (element(node, "rFonts")) {
            Text family;
            if (get_property(node, "eastAsia", family) || get_property(node, "ascii", family) ||
                get_property(node, "hAnsi", family)) {
                if (strstr(family.c_str(), "Mono") || strstr(family.c_str(), "mono") ||
                    strstr(family.c_str(), "Courier")) style.family = FontFamily::Mono;
                else if (strstr(family.c_str(), "Sans") || strstr(family.c_str(), "Arial") ||
                         strstr(family.c_str(), "Calibri") || strstr(family.c_str(), "Aptos"))
                    style.family = FontFamily::Sans;
                else style.family = FontFamily::Serif;
            }
        } else if (element(node, "rStyle")) {
            continue;
        }
    }
    return style;
}

int16_t twips_to_points(long twips, int16_t minimum, int16_t maximum) {
    long points = twips / 20;
    long remainder = twips % 20;
    if (remainder >= 10) ++points;
    if (remainder <= -10) --points;
    if (points < minimum) points = minimum;
    if (points > maximum) points = maximum;
    return static_cast<int16_t>(points);
}

void read_paragraph_style(xmlNodePtr properties, ParagraphStyle &style, bool &warning) {
    if (!properties) return;
    if (xmlNodePtr alignment = child(properties, "jc")) {
        Text value;
        if (get_property(alignment, "val", value)) {
            if (!strcmp(value.c_str(), "center")) style.alignment = Alignment::Center;
            else if (!strcmp(value.c_str(), "right") || !strcmp(value.c_str(), "end")) style.alignment = Alignment::Right;
            else if (!strcmp(value.c_str(), "both") || !strcmp(value.c_str(), "distribute")) style.alignment = Alignment::Justify;
            else style.alignment = Alignment::Left;
        }
    }
    if (xmlNodePtr spacing = child(properties, "spacing")) {
        long before = property_integer(spacing, "before", style.before * 20L);
        long after = property_integer(spacing, "after", style.after * 20L);
        style.before = static_cast<uint16_t>(twips_to_points(before, 0, 720));
        style.after = static_cast<uint16_t>(twips_to_points(after, 0, 720));
        long line = property_integer(spacing, "line", style.line_spacing * 240L / 100);
        Text rule;
        if ((get_property(spacing, "lineRule", rule) && strcmp(rule.c_str(), "auto")) || line < 0) {
            warning = true;
        } else {
            long percent = line < 120 ? 50 : line > 1200 ? 500 : line * 100 / 240;
            style.line_spacing = static_cast<uint16_t>(percent);
        }
    }
    if (xmlNodePtr indent = child(properties, "ind")) {
        style.left_indent = twips_to_points(property_integer(indent, "left", style.left_indent * 20L), -720, 720);
        style.right_indent = twips_to_points(property_integer(indent, "right", style.right_indent * 20L), -720, 720);
        Text first_text;
        long first = style.first_indent * 20L;
        if (get_property(indent, "firstLine", first_text)) {
            if (!parse_integer(first_text, first)) { first = 0; warning = true; }
        } else if (get_property(indent, "hanging", first_text)) {
            long hanging = property_integer(indent, "hanging", 0);
            first = hanging == LONG_MIN ? LONG_MAX : -hanging;
        }
        style.first_indent = twips_to_points(first, -720, 720);
    }
    if (xmlNodePtr number = child(properties, "numPr")) {
        Text id;
        if (xmlNodePtr num_id = child(number, "numId")) get_property(num_id, "val", id);
        if (id.empty() || !(id == "0")) style.list = ListKind::Number;
        xmlNodePtr level = child(number, "ilvl");
        if (level && property_integer(level, "val", 0) != 0) warning = true;
    }
    xmlNodePtr style_node = child(properties, "pStyle");
    if (style_node) {
        Text value;
        if (get_property(style_node, "val", value)) {
            const char *name = value.c_str();
            if (!strncasecmp(name, "Heading", 7) && name[7] >= '1' && name[7] <= '3' && !name[8])
                style.heading = static_cast<uint8_t>(name[7] - '0');
            else if (!strncasecmp(name, "Heading", 7) && name[7] >= '1' && name[7] <= '9') {
                style.heading = static_cast<uint8_t>(name[7] > '3' ? 3 : name[7] - '0');
                warning = true;
            }
        }
    }
    if (xmlNodePtr outline = child(properties, "outlineLvl")) {
        long level = property_integer(outline, "val", 9);
        if (level >= 0 && level < 3) style.heading = static_cast<uint8_t>(level + 1);
        else if (level >= 3 && level < 9) { style.heading = 3; warning = true; }
    }
    if (style.heading && style.contents) style.contents = false;
}

struct Relationship {
    Text id;
    Text type;
    Text target;
    bool external = false;
};

bool load_relationships(const Package &package, const char *source_part,
                        Array<Relationship> &relationships, Text &error) {
    char name[2048];
    if (!*source_part) snprintf(name, sizeof(name), "_rels/.rels");
    else if (!relationship_part_name(source_part, name, sizeof(name)))
        return set_error(error, "DOCX relationship part name is invalid");
    size_t size = 0;
    const unsigned char *bytes = package.find(name, size);
    if (!bytes) return true;
    char detail[256] = {};
    xmlDocPtr document = parse_xml(bytes, size, detail, sizeof(detail));
    if (!document) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(document);
    bool ok = root && element(root, "Relationships", PackageRelNs);
    if (!ok) set_error(error, "DOCX relationship part has an invalid root element");
    for (xmlNodePtr node = ok ? root->children : nullptr; node; node = node->next) {
        if (!element(node, "Relationship", PackageRelNs)) continue;
        Relationship value;
        Text target_mode;
        ok = get_property(node, "Id", value.id) && get_property(node, "Type", value.type) &&
            get_property(node, "Target", value.target);
        value.external = get_property(node, "TargetMode", target_mode) && target_mode == "External";
        if (!ok || value.id.empty() || value.type.empty() || value.target.empty()) {
            set_error(error, "DOCX relationship is incomplete");
            break;
        }
        for (size_t i = 0; i < relationships.size(); ++i) {
            if (relationships[i].id == value.id) {
                ok = set_error(error, "DOCX relationship identifiers are duplicated");
                break;
            }
        }
        if (!ok || !relationships.push(static_cast<Relationship &&>(value))) {
            if (ok) set_error(error, "Not enough memory to read DOCX relationships");
            ok = false;
            break;
        }
    }
    xmlFreeDoc(document);
    return ok;
}

const Relationship *relationship(const Array<Relationship> &relationships, const Text &id) {
    for (size_t i = 0; i < relationships.size(); ++i)
        if (relationships[i].id == id) return &relationships[i];
    return nullptr;
}

bool part_for_type(const Array<Relationship> &relationships, const char *suffix,
                   const char *source_part, char *output, size_t output_size) {
    size_t suffix_length = strlen(suffix);
    for (size_t i = 0; i < relationships.size(); ++i) {
        const Relationship &item = relationships[i];
        if (!item.external && item.type.size() >= suffix_length &&
            !strcmp(item.type.c_str() + item.type.size() - suffix_length, suffix))
            return relationship_target(source_part, item.target.c_str(), output, output_size);
    }
    return false;
}

struct NumberingMap {
    int ids[256]{};
    ListKind kinds[256]{};
    size_t count = 0;
    ListKind find(int id) const {
        for (size_t i = 0; i < count; ++i) if (ids[i] == id) return kinds[i];
        return ListKind::Number;
    }
};

bool load_numbering(const Package &package, const Array<Relationship> &relationships,
                    const char *source_part, NumberingMap &map, Text &error) {
    char part[2048];
    if (!part_for_type(relationships, "/numbering", source_part, part, sizeof(part))) return true;
    size_t size = 0;
    const unsigned char *bytes = package.find(part, size);
    if (!bytes) return set_error(error, "DOCX numbering relationship points to a missing part");
    char detail[256] = {};
    xmlDocPtr document = parse_xml(bytes, size, detail, sizeof(detail));
    if (!document) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(document);
    if (!root || !element(root, "numbering")) {
        xmlFreeDoc(document);
        return set_error(error, "DOCX numbering part has an invalid root element");
    }
    int abstract_ids[256];
    ListKind abstract_kinds[256];
    size_t abstract_count = 0;
    bool ok = true;
    for (xmlNodePtr node = root->children; node; node = node->next) {
        if (!element(node, "abstractNum") || abstract_count == 256) continue;
        int abstract_id = static_cast<int>(property_integer(node, "abstractNumId", -1));
        xmlNodePtr level = child(node, "lvl");
        xmlNodePtr format = child(level, "numFmt");
        Text value;
        ListKind kind = ListKind::Number;
        if (format && get_property(format, "val", value) && value == "bullet") kind = ListKind::Bullet;
        if (abstract_id >= 0) {
            abstract_ids[abstract_count] = abstract_id;
            abstract_kinds[abstract_count++] = kind;
        }
    }
    for (xmlNodePtr node = root->children; ok && node; node = node->next) {
        if (!element(node, "num") || map.count == 256) continue;
        int num_id = static_cast<int>(property_integer(node, "numId", -1));
        xmlNodePtr abstract = child(node, "abstractNumId");
        int abstract_id = static_cast<int>(property_integer(abstract, "val", -1));
        if (num_id < 0) continue;
        ListKind kind = ListKind::Number;
        for (size_t i = 0; i < abstract_count; ++i)
            if (abstract_ids[i] == abstract_id) kind = abstract_kinds[i];
        map.ids[map.count] = num_id;
        map.kinds[map.count++] = kind;
    }
    if (map.count == 256) ok = set_error(error, "DOCX has too many list definitions");
    xmlFreeDoc(document);
    return ok;
}

void apply_numbering(xmlNodePtr properties, const NumberingMap &numbering, bool &warning,
                     ParagraphStyle &style) {
    xmlNodePtr number = child(properties, "numPr");
    if (!number) return;
    xmlNodePtr num_id_node = child(number, "numId");
    long num_id = property_integer(num_id_node, "val", 0);
    style.list = num_id == 0 ? ListKind::Plain : numbering.find(static_cast<int>(num_id));
    xmlNodePtr level = child(number, "ilvl");
    if (level && property_integer(level, "val", 0) != 0) warning = true;
}

struct StyleCatalog {
    xmlDocPtr xml = nullptr;
    TextStyle run_default;
    ParagraphStyle paragraph_default;
    Text default_paragraph;
    const NumberingMap *numbering = nullptr;
    ~StyleCatalog() { if (xml) xmlFreeDoc(xml); }

    xmlNodePtr find(const Text &id) const {
        xmlNodePtr root = xml ? xmlDocGetRootElement(xml) : nullptr;
        for (xmlNodePtr node = root ? root->children : nullptr; node; node = node->next) {
            Text candidate;
            if (element(node, "style") && get_property(node, "styleId", candidate) && candidate == id)
                return node;
        }
        return nullptr;
    }

    void apply(const Text &id, TextStyle &run, ParagraphStyle *paragraph,
               bool &warning, unsigned depth = 0) const {
        if (depth >= 32) { warning = true; return; }
        xmlNodePtr style = find(id);
        if (!style) { warning = true; return; }
        xmlNodePtr based_on = child(style, "basedOn");
        Text parent_id;
        if (based_on && get_property(based_on, "val", parent_id))
            apply(parent_id, run, paragraph, warning, depth + 1);
        run = read_run_style(child(style, "rPr"), warning, run);
        if (paragraph) {
            read_paragraph_style(child(style, "pPr"), *paragraph, warning);
            if (numbering) apply_numbering(child(style, "pPr"), *numbering, warning, *paragraph);
        }
    }
};

bool load_styles(const Package &package, const Array<Relationship> &relationships,
                 const char *source_part, StyleCatalog &styles, bool &warning, Text &error) {
    char part[2048];
    if (!part_for_type(relationships, "/styles", source_part, part, sizeof(part))) return true;
    size_t size = 0;
    const unsigned char *bytes = package.find(part, size);
    if (!bytes) return set_error(error, "DOCX styles part is missing");
    char detail[256] = {};
    styles.xml = parse_xml(bytes, size, detail, sizeof(detail));
    if (!styles.xml) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(styles.xml);
    if (!element(root, "styles")) return set_error(error, "DOCX styles part has an invalid root");
    xmlNodePtr defaults = child(root, "docDefaults");
    styles.run_default = read_run_style(child(child(defaults, "rPrDefault"), "rPr"), warning);
    read_paragraph_style(child(child(defaults, "pPrDefault"), "pPr"), styles.paragraph_default, warning);
    for (xmlNodePtr node = root->children; node; node = node->next) {
        Text type;
        if (!element(node, "style") || !get_property(node, "type", type) || !(type == "paragraph")) continue;
        Text is_default;
        if (get_property(node, "default", is_default) &&
            (is_default == "1" || is_default == "true" || is_default == "on")) {
            if (!get_property(node, "styleId", styles.default_paragraph))
                return set_error(error, "DOCX default paragraph style is incomplete");
            break;
        }
    }
    return true;
}

struct InlineContext {
    Document *document;
    const Package *package;
    const Array<Relationship> *relationships;
    const char *source_part;
    ParagraphStyle paragraph_style;
    bool *warning;
    Text *error;
    TextStyle base_style;
    const StyleCatalog *styles;
};

bool append_image(xmlNodePtr drawing, uint16_t style, InlineContext &context) {
    xmlNodePtr blip = descendant(drawing, "blip", DrawingMainNs);
    Text relationship_id;
    if (!blip || !get_ns_property(blip, "embed", RelNs, relationship_id)) {
        *context.warning = true;
        return true;
    }
    const Relationship *entry = relationship(*context.relationships, relationship_id);
    if (!entry || entry->external) {
        *context.warning = true;
        return true;
    }
    char path[2048];
    if (!relationship_target(context.source_part, entry->target.c_str(), path, sizeof(path))) {
        *context.warning = true;
        return true;
    }
    size_t size = 0;
    const unsigned char *bytes = context.package->find(path, size);
    if (!bytes) return set_error(*context.error, "DOCX image part is missing");
    Embedded object;
    if (!object.contents.set(reinterpret_cast<const char *>(bytes), size))
        return set_error(*context.error, "Not enough memory to read DOCX image");
    unsigned width, height;
    if (!png_dimensions(object.contents, width, height)) {
        *context.warning = true;
        return true;
    }
    long width_pt = (width * 3L + 2) / 4;
    long height_pt = (height * 3L + 2) / 4;
    xmlNodePtr extent = descendant(drawing, "extent", DrawingNs);
    if (extent) {
        width_pt = property_integer(extent, "cx", width_pt * 12700) / 12700;
        height_pt = property_integer(extent, "cy", height_pt * 12700) / 12700;
    }
    if (width_pt < 1 || height_pt < 1 || width_pt > 2000 || height_pt > 2000 ||
        context.document->embedded.size() >= MaxEmbedded) {
        *context.warning = true;
        return true;
    }
    object.offset = context.document->chars.size();
    object.width = static_cast<uint16_t>(width_pt);
    object.height = static_cast<uint16_t>(height_pt);
    if (!append_codepoint(*context.document, ObjectMarker, style, context.paragraph_style) ||
        !context.document->embedded.push(static_cast<Embedded &&>(object)))
        return set_error(*context.error, "DOCX image exceeds ReliefWord's supported limits");
    return true;
}

bool append_inline(xmlNodePtr node, uint16_t style, InlineContext &context);

bool append_children(xmlNodePtr parent, uint16_t style, InlineContext &context) {
    for (xmlNodePtr node = parent ? parent->children : nullptr; node; node = node->next)
        if (!append_inline(node, style, context)) return false;
    return true;
}

bool append_inline(xmlNodePtr node, uint16_t style, InlineContext &context) {
    if (!node || node->type != XML_ELEMENT_NODE) return true;
    if (element(node, "rPr") || element(node, "pPr")) return true;
    if (element(node, "t")) {
        Text text;
        if (!content(node, text) || !append_text(*context.document, text.c_str(), text.size(), style,
                                                context.paragraph_style))
            return set_error(*context.error, "DOCX text exceeds ReliefWord's supported document limits");
        return true;
    }
    if (element(node, "tab"))
        return append_codepoint(*context.document, '\t', style, context.paragraph_style) ||
            set_error(*context.error, "DOCX text exceeds ReliefWord's supported document limits");
    if (element(node, "br") || element(node, "cr")) {
        Text type;
        uint32_t cp = get_property(node, "type", type) && type == "page" ? '\f' : '\n';
        return append_codepoint(*context.document, cp, style, context.paragraph_style) ||
            set_error(*context.error, "DOCX text exceeds ReliefWord's supported document limits");
    }
    if (element(node, "delText")) { *context.warning = true; return true; }
    if (element(node, "fldSimple")) {
        Text instruction;
        if (get_property(node, "instr", instruction) && strstr(instruction.c_str(), "PAGE")) {
            if (!append_text(*context.document, "{page}", 6, style, context.paragraph_style))
                return set_error(*context.error, "DOCX field exceeds ReliefWord's supported document limits");
            *context.warning = true;
            return true;
        }
        *context.warning = true;
        return append_children(node, style, context);
    }
    if (element(node, "drawing")) return append_image(node, style, context);
    if (element(node, "hyperlink")) *context.warning = true;
    if (element(node, "ins") || element(node, "del") || element(node, "sdt") ||
        element(node, "object") || element(node, "sym")) *context.warning = true;
    if (!node->ns || !node->ns->href || strcmp(reinterpret_cast<const char *>(node->ns->href), WordNs)) {
        return true;
    }
    if (element(node, "r")) {
        xmlNodePtr properties = child(node, "rPr");
        TextStyle run_style = context.base_style;
        Text named_style;
        if (get_property(child(properties, "rStyle"), "val", named_style))
            context.styles->apply(named_style, run_style, nullptr, *context.warning);
        run_style = read_run_style(properties, *context.warning, run_style);
        uint16_t index = 0;
        if (!intern_style(*context.document, run_style, index, *context.error)) return false;
        return append_children(node, index, context);
    }
    return append_children(node, style, context);
}

bool add_paragraph_break(Document &document, const ParagraphStyle &style, Text &error) {
    if (!append_codepoint(document, '\n', 0, style))
        return set_error(error, "DOCX paragraph count exceeds ReliefWord's supported limits");
    return true;
}

bool append_table_text(xmlNodePtr node, Bytes &text, bool &warning) {
    if (!node || node->type != XML_ELEMENT_NODE) return true;
    if (element(node, "t")) {
        Text value;
        return content(node, value) && text.append(value.c_str(), value.size());
    }
    if (element(node, "tab")) return text.character('\t');
    if (element(node, "br") || element(node, "cr")) return text.character('\n');
    if (element(node, "drawing") || element(node, "object")) warning = true;
    bool had_paragraph = false;
    for (xmlNodePtr child_node = node->children; child_node; child_node = child_node->next) {
        if (element(child_node, "p")) {
            if (had_paragraph && !text.character('\n')) return false;
            had_paragraph = true;
        }
        if (!append_table_text(child_node, text, warning)) return false;
    }
    return true;
}

bool flatten_table(xmlNodePtr table, Document &document, uint16_t style,
                   const ParagraphStyle &paragraph_style, bool &warning, Text &error) {
    warning = true;
    bool first_row = true;
    for (xmlNodePtr row = table->children; row; row = row->next) {
        if (!element(row, "tr")) continue;
        if (!first_row && !append_codepoint(document, '\n', style, paragraph_style))
            return set_error(error, "DOCX table exceeds ReliefWord's supported document limits");
        first_row = false;
        bool first = true;
        for (xmlNodePtr cell = row->children; cell; cell = cell->next) {
            if (!element(cell, "tc")) continue;
            if (!first && !append_codepoint(document, '\t', style, paragraph_style)) {
                return set_error(error, "DOCX table exceeds ReliefWord's supported document limits");
            }
            first = false;
            Bytes value;
            if (!append_table_text(cell, value, warning) ||
                !append_text(document, value.size ? reinterpret_cast<const char *>(value.data) : "", value.size,
                             style, paragraph_style)) {
                return set_error(error, "DOCX table exceeds ReliefWord's supported document limits");
            }
        }
    }
    return true;
}

bool import_table(xmlNodePtr table, Document &document, Text &error, bool &warning) {
    size_t rows = 0, columns = 0;
    for (xmlNodePtr row = table->children; row; row = row->next) {
        if (!element(row, "tr")) continue;
        ++rows;
        size_t row_columns = 0;
        for (xmlNodePtr cell = row->children; cell; cell = cell->next)
            if (element(cell, "tc")) ++row_columns;
        if (row_columns > columns) columns = row_columns;
    }
    if (!rows || !columns) { warning = true; return true; }
    if (rows > MaxTableRows || columns > MaxTableColumns || document.embedded.size() >= MaxEmbedded) {
        return flatten_table(table, document, 0, ParagraphStyle{}, warning, error);
    }
    TableCells cells;
    if (!cells.open(static_cast<unsigned>(rows), static_cast<unsigned>(columns)))
        return set_error(error, "Not enough memory to import DOCX table");
    unsigned row_index = 0;
    bool too_large = false;
    for (xmlNodePtr row = table->children; row; row = row->next) {
        if (!element(row, "tr")) continue;
        unsigned column_index = 0;
        for (xmlNodePtr cell = row->children; cell; cell = cell->next) {
            if (!element(cell, "tc")) continue;
            if (xmlNodePtr properties = child(cell, "tcPr")) {
                if (child(properties, "gridSpan") || child(properties, "vMerge")) warning = true;
            }
            Bytes value;
            if (!append_table_text(cell, value, warning))
                return set_error(error, "Not enough memory to import DOCX table text");
            if (value.size > 32768 || !cells.set(row_index, column_index,
                    value.size ? reinterpret_cast<const char *>(value.data) : "", value.size)) too_large = true;
            ++column_index;
        }
        ++row_index;
    }
    if (too_large) {
        warning = true;
        return flatten_table(table, document, 0, ParagraphStyle{}, warning, error);
    }
    Embedded object;
    if (!cells.encode(object)) {
        warning = true;
        return flatten_table(table, document, 0, ParagraphStyle{}, warning, error);
    }
    object.offset = document.chars.size();
    if (document.chars.size() >= MaxChars || !document.chars.push({ObjectMarker, 0}) ||
        !document.embedded.push(static_cast<Embedded &&>(object)))
        return set_error(error, "DOCX table exceeds ReliefWord's supported document limits");
    warning = true;
    return true;
}

void read_page_settings(xmlNodePtr section, PageSettings &page, bool &warning) {
    if (xmlNodePtr size = child(section, "pgSz")) {
        long width = property_integer(size, "w", page.width * 20L);
        long height = property_integer(size, "h", page.height * 20L);
        long width_pt = width / 20, height_pt = height / 20;
        if (width % 20 >= 10) ++width_pt;
        if (height % 20 >= 10) ++height_pt;
        if (width_pt >= 144 && width_pt <= 2000 && height_pt >= 144 && height_pt <= 2000) {
            page.width = static_cast<uint16_t>(width_pt);
            page.height = static_cast<uint16_t>(height_pt);
        } else warning = true;
    }
    if (xmlNodePtr margins = child(section, "pgMar")) {
        page.top = static_cast<uint16_t>(twips_to_points(property_integer(margins, "top", page.top * 20L), 0, 2000));
        page.bottom = static_cast<uint16_t>(twips_to_points(property_integer(margins, "bottom", page.bottom * 20L), 0, 2000));
        page.left = static_cast<uint16_t>(twips_to_points(property_integer(margins, "left", page.left * 20L), 0, 2000));
        page.right = static_cast<uint16_t>(twips_to_points(property_integer(margins, "right", page.right * 20L), 0, 2000));
    }
    xmlNodePtr numbering = child(section, "pgNumType");
    if (numbering) {
        Text format;
        if (get_property(numbering, "fmt", format) && strcmp(format.c_str(), "decimal")) warning = true;
    }
    for (xmlNodePtr node = section ? section->children : nullptr; node; node = node->next) {
        if (element(node, "cols") || element(node, "docGrid") || element(node, "titlePg")) warning = true;
    }
}

bool read_header_footer(const Package &package, const Array<Relationship> &relationships,
                        xmlNodePtr section, const char *reference_name, const char *relationship_type,
                        const char *source_part, Text &output, bool &page_numbers,
                        bool &warning, Text &error);

struct HeaderField {
    bool active = false;
    bool result = false;
    bool page = false;
};

bool flatten_header_footer(xmlNodePtr node, Bytes &out, HeaderField &field, bool &warning) {
    if (!node || node->type != XML_ELEMENT_NODE) return true;
    if (element(node, "fldChar")) {
        Text kind;
        if (!get_property(node, "fldCharType", kind)) return true;
        if (kind == "begin") { field = {}; field.active = true; }
        else if (kind == "separate") field.result = true;
        else if (kind == "end") field = {};
        return true;
    }
    if (element(node, "instrText")) {
        Text instruction;
        if (!content(node, instruction)) return false;
        if (strstr(instruction.c_str(), "PAGE") && !strstr(instruction.c_str(), "NUMPAGES")) {
            if (!field.page && !out.text("{page}")) return false;
            field.page = true;
        } else warning = true;
        return true;
    }
    if (field.active && (!field.result || field.page) && element(node, "t")) return true;
    if (element(node, "t")) {
        Text value;
        return content(node, value) && out.append(value.c_str(), value.size());
    }
    if (element(node, "tab")) return out.character('\t');
    if (element(node, "br") || element(node, "cr")) return out.character('\n');
    if (element(node, "fldSimple")) {
        Text instruction;
        if (get_property(node, "instr", instruction) && strstr(instruction.c_str(), "PAGE") &&
            !strstr(instruction.c_str(), "NUMPAGES")) return out.text("{page}");
        warning = true;
    }
    if (element(node, "drawing") || element(node, "object") || element(node, "tbl")) warning = true;
    for (xmlNodePtr item = node->children; item; item = item->next)
        if (!flatten_header_footer(item, out, field, warning)) return false;
    return true;
}

bool read_header_footer(const Package &package, const Array<Relationship> &relationships,
                        xmlNodePtr section, const char *reference_name, const char *relationship_type,
                        const char *source_part, Text &output, bool &page_numbers,
                        bool &warning, Text &error) {
    xmlNodePtr reference_node = child(section, reference_name);
    if (!reference_node) return true;
    Text id;
    if (!get_ns_property(reference_node, "id", RelNs, id)) { warning = true; return true; }
    const Relationship *entry = relationship(relationships, id);
    if (!entry || entry->external || !strstr(entry->type.c_str(), relationship_type)) {
        warning = true;
        return true;
    }
    char path[2048];
    if (!relationship_target(source_part, entry->target.c_str(), path, sizeof(path))) {
        warning = true;
        return true;
    }
    size_t size = 0;
    const unsigned char *bytes = package.find(path, size);
    if (!bytes) { warning = true; return true; }
    char detail[256] = {};
    xmlDocPtr document = parse_xml(bytes, size, detail, sizeof(detail));
    if (!document) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(document);
    if (!root || !element(root, !strcmp(reference_name, "headerReference") ? "hdr" : "ftr")) {
        xmlFreeDoc(document);
        warning = true;
        return true;
    }
    Bytes text;
    bool ok = true;
    bool had_paragraph = false;
    for (xmlNodePtr node = root->children; node; node = node->next) {
        if (element(node, "p")) {
            Text style_id;
            HeaderField field;
            Bytes value;
            ok = flatten_header_footer(node, value, field, warning);
            if (!ok) break;
            if (!strcmp(reference_name, "footerReference") &&
                get_property(child(child(node, "pPr"), "pStyle"), "val", style_id) &&
                style_id == "ReliefPageNumber" && value.size == 6 && !memcmp(value.data, "{page}", 6)) {
                page_numbers = true;
                continue;
            }
            if (had_paragraph && !text.character('\n')) { ok = false; break; }
            had_paragraph = true;
            if (!text.append(value.data, value.size)) { ok = false; break; }
        } else warning = true;
        if (!ok) break;
    }
    if (!ok || !output.set(text.size ? reinterpret_cast<const char *>(text.data) : "", text.size)) {
        xmlFreeDoc(document);
        return set_error(error, "Could not import DOCX header or footer text");
    }
    xmlFreeDoc(document);
    return true;
}

bool load_core_metadata(const Package &package, const Array<Relationship> &relationships,
                        Text &title, Text &author, bool &warning, Text &error) {
    char path[2048];
    if (!part_for_type(relationships, "/metadata/core-properties", "", path, sizeof(path))) return true;
    size_t size = 0;
    const unsigned char *bytes = package.find(path, size);
    if (!bytes) { warning = true; return true; }
    char detail[256] = {};
    xmlDocPtr document = parse_xml(bytes, size, detail, sizeof(detail));
    if (!document) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(document);
    xmlNodePtr title_node = descendant(root, "title", DcNs);
    xmlNodePtr author_node = descendant(root, "creator", DcNs);
    bool ok = (!title_node || content(title_node, title)) && (!author_node || content(author_node, author));
    xmlFreeDoc(document);
    if (!ok || title.size() > 4096 || author.size() > 4096 ||
        !valid_utf8(title.c_str(), title.size()) || !valid_utf8(author.c_str(), author.size()))
        return set_error(error, "DOCX metadata exceeds ReliefWord's supported limits");
    return true;
}

bool validate_content_type(const Package &package, const char *document_part, Text &error) {
    size_t size = 0;
    const unsigned char *bytes = package.find("[Content_Types].xml", size);
    if (!bytes) return set_error(error, "DOCX package is missing its content types");
    char detail[256] = {};
    xmlDocPtr xml = parse_xml(bytes, size, detail, sizeof(detail));
    if (!xml) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(xml);
    bool found = false;
    if (element(root, "Types", ContentTypeNs)) {
        for (xmlNodePtr node = root->children; node; node = node->next) {
            Text name, type;
            char normalized[2048];
            if (!element(node, "Override", ContentTypeNs) || !get_property(node, "PartName", name) ||
                !get_property(node, "ContentType", type) ||
                !relationship_target("", name.c_str(), normalized, sizeof(normalized)) ||
                strcmp(normalized, document_part)) continue;
            found = type == "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml";
            break;
        }
    }
    xmlFreeDoc(xml);
    return found || set_error(error, "Package does not contain a supported DOCX document content type");
}

xmlDocPtr new_xml_document(const char *root_name, const char *namespace_uri, const char *prefix,
                           xmlNsPtr &namespace_node) {
    xmlDocPtr document = xmlNewDoc(BAD_CAST "1.0");
    if (!document) return nullptr;
    xmlNodePtr root = xmlNewNode(nullptr, BAD_CAST root_name);
    if (!root) { xmlFreeDoc(document); return nullptr; }
    xmlDocSetRootElement(document, root);
    namespace_node = xmlNewNs(root, BAD_CAST namespace_uri, prefix ? BAD_CAST prefix : nullptr);
    if (!namespace_node) { xmlFreeDoc(document); return nullptr; }
    xmlSetNs(root, namespace_node);
    return document;
}

xmlNodePtr add_element(xmlNodePtr parent, xmlNsPtr ns, const char *name) {
    if (!parent || !ns) return nullptr;
    return xmlNewChild(parent, ns, BAD_CAST name, nullptr);
}

bool add_attribute(xmlNodePtr node, const char *name, const char *value) {
    if (!node) return false;
    if (node->ns && node->ns->href && !strcmp(reinterpret_cast<const char *>(node->ns->href), WordNs))
        return xmlSetNsProp(node, node->ns, BAD_CAST name, BAD_CAST value) != nullptr;
    return xmlNewProp(node, BAD_CAST name, BAD_CAST value) != nullptr;
}

bool add_number_attribute(xmlNodePtr node, const char *name, long value) {
    char number[32];
    snprintf(number, sizeof(number), "%ld", value);
    return add_attribute(node, name, number);
}

bool add_text_node(xmlNodePtr parent, xmlNsPtr ns, const char *name,
                   const char *text, size_t length) {
    xmlNodePtr node = add_element(parent, ns, name);
    if (!node) return false;
    if (!length) return true;
    return xmlAddChild(node, xmlNewTextLen(BAD_CAST text, static_cast<int>(length))) != nullptr;
}

bool add_run_style(xmlNodePtr run, xmlNsPtr word_ns, xmlNsPtr xml_ns,
                   const TextStyle &style) {
    xmlNodePtr properties = add_element(run, word_ns, "rPr");
    if (!properties) return false;
    xmlNodePtr fonts = add_element(properties, word_ns, "rFonts");
    if (!fonts) return false;
    const char *family = style.family == FontFamily::Mono ? "Liberation Mono" :
        style.family == FontFamily::Sans ? "Liberation Sans" : "Liberation Serif";
    if (!add_attribute(fonts, "ascii", family) || !add_attribute(fonts, "hAnsi", family) ||
        !add_attribute(fonts, "eastAsia", family))
        return false;
    xmlNodePtr bold = add_element(properties, word_ns, "b");
    xmlNodePtr italic = add_element(properties, word_ns, "i");
    xmlNodePtr strike = add_element(properties, word_ns, "strike");
    if (!bold || !italic || !strike ||
        !add_attribute(bold, "val", style.bold ? "1" : "0") ||
        !add_attribute(italic, "val", style.italic ? "1" : "0") ||
        !add_attribute(strike, "val", style.strike ? "1" : "0")) return false;
    char color[7];
    snprintf(color, sizeof(color), "%06x", static_cast<unsigned>(style.foreground & 0xffffff));
    xmlNodePtr foreground = add_element(properties, word_ns, "color");
    if (!foreground || !add_attribute(foreground, "val", color)) return false;
    xmlNodePtr size = add_element(properties, word_ns, "sz");
    xmlNodePtr underline = add_element(properties, word_ns, "u");
    if (!size || !underline || !add_number_attribute(size, "val", style.size * 2L) ||
        !add_attribute(underline, "val", style.underline ? "single" : "none")) return false;
    if (style.highlight) {
        xmlNodePtr shading = add_element(properties, word_ns, "shd");
        char background[7];
        snprintf(background, sizeof(background), "%06x", static_cast<unsigned>(style.background & 0xffffff));
        if (!shading || !add_attribute(shading, "val", "clear") ||
            !add_attribute(shading, "color", "auto") || !add_attribute(shading, "fill", background)) return false;
    }
    (void)xml_ns;
    return true;
}

bool append_xml_text(xmlNodePtr run, xmlNsPtr word_ns, xmlNsPtr xml_ns,
                     const char *text, size_t length) {
    size_t start = 0;
    for (size_t i = 0; i <= length; ++i) {
        if (i != length && text[i] != '\n' && text[i] != '\t' && text[i] != '\f') continue;
        if (i > start) {
            xmlNodePtr text_node = add_element(run, word_ns, "t");
            if (!text_node || (start < i && !xmlAddChild(text_node,
                    xmlNewTextLen(BAD_CAST (text + start), static_cast<int>(i - start))))) return false;
            if (text[start] == ' ' || text[i - 1] == ' ') {
                if (!xmlNewNsProp(text_node, xml_ns, BAD_CAST "space", BAD_CAST "preserve")) return false;
            }
        }
        if (i < length) {
            if (text[i] == '\n' || text[i] == '\f') {
                xmlNodePtr line_break = add_element(run, word_ns, "br");
                if (!line_break || (text[i] == '\f' && !add_attribute(line_break, "type", "page"))) return false;
            } else if (!add_element(run, word_ns, "tab")) return false;
        }
        start = i + 1;
    }
    return true;
}

bool xml_legal_codepoint(uint32_t cp) {
    return cp == 0x9 || cp == 0xa || (cp >= 0x20 && cp <= 0xd7ff) ||
        (cp >= 0xe000 && cp <= 0xfffd) || (cp >= 0x10000 && cp <= 0x10ffff);
}

bool xml_legal_text(const Text &text, bool allow_page_break) {
    Array<uint32_t> codepoints;
    Text error;
    if (!decode_utf8(text.c_str(), text.size(), codepoints, error)) return false;
    for (size_t i = 0; i < codepoints.size(); ++i)
        if (!xml_legal_codepoint(codepoints[i]) && !(allow_page_break && codepoints[i] == '\f')) return false;
    return true;
}

bool encode_range(Document const &document, size_t begin, size_t end,
                  xmlNodePtr paragraph, xmlNsPtr word_ns, xmlNsPtr xml_ns,
                  const Array<Text> &image_ids, Text &error);

bool add_paragraph_properties(xmlNodePtr paragraph, xmlNsPtr word_ns,
                              const ParagraphStyle &style, Text &error) {
    xmlNodePtr properties = add_element(paragraph, word_ns, "pPr");
    if (!properties) return set_error(error, "Not enough memory to encode DOCX paragraph style");
    if (style.heading) {
        char heading[16];
        snprintf(heading, sizeof(heading), "Heading%u", static_cast<unsigned>(style.heading));
        xmlNodePtr heading_style = add_element(properties, word_ns, "pStyle");
        if (!heading_style || !add_attribute(heading_style, "val", heading))
            return set_error(error, "Could not encode DOCX heading style");
    }
    if (style.list != ListKind::Plain) {
        xmlNodePtr number = add_element(properties, word_ns, "numPr");
        xmlNodePtr level = add_element(number, word_ns, "ilvl");
        xmlNodePtr id = add_element(number, word_ns, "numId");
        if (!number || !level || !id || !add_number_attribute(level, "val", 0) ||
            !add_number_attribute(id, "val", style.list == ListKind::Bullet ? 1 : 2))
            return set_error(error, "Could not encode DOCX list formatting");
    }
    xmlNodePtr spacing = add_element(properties, word_ns, "spacing");
    if (!spacing || !add_number_attribute(spacing, "before", style.before * 20L) ||
        !add_number_attribute(spacing, "after", style.after * 20L) ||
        !add_number_attribute(spacing, "line", style.line_spacing * 240L / 100) ||
        !add_attribute(spacing, "lineRule", "auto"))
        return set_error(error, "Could not encode DOCX paragraph spacing");
    xmlNodePtr indent = add_element(properties, word_ns, "ind");
    if (!indent || !add_number_attribute(indent, "left", style.left_indent * 20L) ||
        !add_number_attribute(indent, "right", style.right_indent * 20L))
        return set_error(error, "Could not encode DOCX paragraph indentation");
    if (style.first_indent >= 0) {
        if (!add_number_attribute(indent, "firstLine", style.first_indent * 20L))
            return set_error(error, "Could not encode DOCX first-line indentation");
    } else if (!add_number_attribute(indent, "hanging", -style.first_indent * 20L)) {
        return set_error(error, "Could not encode DOCX hanging indentation");
    }
    xmlNodePtr alignment = add_element(properties, word_ns, "jc");
    const char *align = style.alignment == Alignment::Center ? "center" :
        style.alignment == Alignment::Right ? "right" :
        style.alignment == Alignment::Justify ? "both" : "left";
    if (!alignment || !add_attribute(alignment, "val", align))
        return set_error(error, "Could not encode DOCX alignment");
    if (style.heading) {
        xmlNodePtr outline = add_element(properties, word_ns, "outlineLvl");
        if (!outline || !add_number_attribute(outline, "val", style.heading - 1))
            return set_error(error, "Could not encode DOCX heading level");
    }
    return true;
}

bool encode_run(xmlNodePtr paragraph, xmlNsPtr word_ns, xmlNsPtr xml_ns,
                const TextStyle &style, const char *text, size_t length, Text &error) {
    xmlNodePtr run = add_element(paragraph, word_ns, "r");
    if (!run || !add_run_style(run, word_ns, xml_ns, style) ||
        !append_xml_text(run, word_ns, xml_ns, text, length))
        return set_error(error, "Could not encode DOCX text run");
    return true;
}

bool encode_image(xmlNodePtr paragraph, xmlNsPtr word_ns, const Embedded &object,
                  const Text &relationship_id, size_t number, Text &error) {
    xmlDocPtr doc = paragraph->doc;
    xmlNsPtr wp = xmlSearchNsByHref(doc, paragraph, BAD_CAST DrawingNs);
    xmlNsPtr a = xmlSearchNsByHref(doc, paragraph, BAD_CAST DrawingMainNs);
    xmlNsPtr pic = xmlSearchNsByHref(doc, paragraph, BAD_CAST PictureNs);
    xmlNsPtr rel = xmlSearchNsByHref(doc, paragraph, BAD_CAST RelNs);
    xmlNodePtr run = add_element(paragraph, word_ns, "r");
    xmlNodePtr drawing = add_element(run, word_ns, "drawing");
    xmlNodePtr inline_node = add_element(drawing, wp, "inline");
    xmlNodePtr extent = add_element(inline_node, wp, "extent");
    const long width = object.width * 12700L, height = object.height * 12700L;
    xmlNodePtr doc_properties = add_element(inline_node, wp, "docPr");
    if (!rel || !extent || !doc_properties ||
        !add_number_attribute(extent, "cx", width) || !add_number_attribute(extent, "cy", height) ||
        !add_number_attribute(doc_properties, "id", static_cast<long>(number + 1)) ||
        !add_attribute(doc_properties, "name", "ReliefWord image"))
        return set_error(error, "Could not encode DOCX image dimensions");
    xmlNodePtr graphic = add_element(inline_node, a, "graphic");
    xmlNodePtr graphic_data = add_element(graphic, a, "graphicData");
    xmlNodePtr picture = add_element(graphic_data, pic, "pic");
    xmlNodePtr nonvisual = add_element(picture, pic, "nvPicPr");
    xmlNodePtr picture_properties = add_element(nonvisual, pic, "cNvPr");
    if (!graphic_data || !picture_properties || !add_attribute(graphic_data, "uri", PictureNs) ||
        !add_attribute(picture_properties, "id", "0") ||
        !add_attribute(picture_properties, "name", "image.png") ||
        !add_element(nonvisual, pic, "cNvPicPr"))
        return set_error(error, "Could not encode DOCX image description");
    xmlNodePtr fill = add_element(picture, pic, "blipFill");
    xmlNodePtr blip = add_element(fill, a, "blip");
    xmlNodePtr stretch = add_element(fill, a, "stretch");
    if (!blip || !xmlSetNsProp(blip, rel, BAD_CAST "embed", BAD_CAST relationship_id.c_str()) ||
        !add_element(stretch, a, "fillRect"))
        return set_error(error, "Could not encode DOCX image relationship");
    xmlNodePtr shape = add_element(picture, pic, "spPr");
    xmlNodePtr transform = add_element(shape, a, "xfrm");
    xmlNodePtr offset = add_element(transform, a, "off");
    xmlNodePtr ext = add_element(transform, a, "ext");
    xmlNodePtr geometry = add_element(shape, a, "prstGeom");
    if (!offset || !ext || !geometry || !add_number_attribute(offset, "x", 0) ||
        !add_number_attribute(offset, "y", 0) || !add_number_attribute(ext, "cx", width) ||
        !add_number_attribute(ext, "cy", height) || !add_attribute(geometry, "prst", "rect") ||
        !add_element(geometry, a, "avLst"))
        return set_error(error, "Could not encode DOCX image shape");
    return true;
}

bool encode_range(Document const &document, size_t begin, size_t end,
                  xmlNodePtr paragraph, xmlNsPtr word_ns, xmlNsPtr xml_ns,
                  const Array<Text> &image_ids, Text &error) {
    size_t at = begin;
    while (at < end) {
        if (document.chars[at].codepoint == ObjectMarker) {
            const Embedded *object = document.object_at(at);
            if (object && object->kind == EmbeddedKind::Image) {
                size_t image_index = 0;
                for (size_t i = 0; i < document.embedded.size() && document.embedded[i].offset < at; ++i)
                    if (document.embedded[i].kind == EmbeddedKind::Image) ++image_index;
                if (image_index >= image_ids.size()) return set_error(error, "DOCX image relationship is missing");
                if (!encode_image(paragraph, word_ns, *object, image_ids[image_index], image_index, error)) return false;
            } else {
                if (!encode_run(paragraph, word_ns, xml_ns, document.style_at(at), "", 0, error)) return false;
            }
            ++at;
            continue;
        }
        uint16_t index = document.chars[at].style;
        size_t run_end = at;
        Bytes text;
        while (run_end < end && document.chars[run_end].codepoint != ObjectMarker &&
               document.chars[run_end].style == index) {
            uint32_t cp = document.chars[run_end].codepoint;
            if (!xml_legal_codepoint(cp) && cp != '\f') return set_error(error, "DOCX cannot represent a control character in the document");
            char encoded[4];
            unsigned count = encode_utf8(cp, encoded);
            if (!text.append(encoded, count)) return set_error(error, "Not enough memory to encode DOCX text");
            ++run_end;
        }
        if (!encode_run(paragraph, word_ns, xml_ns, document.styles[index],
                        reinterpret_cast<const char *>(text.data), text.size, error)) return false;
        at = run_end;
    }
    return true;
}

bool append_table_xml(xmlNodePtr body, xmlNsPtr word_ns, const Embedded &object, Text &error) {
    xmlNodePtr table = add_element(body, word_ns, "tbl");
    xmlNodePtr properties = add_element(table, word_ns, "tblPr");
    xmlNodePtr borders = add_element(properties, word_ns, "tblBorders");
    const char *edges[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
    for (const char *edge : edges) {
        xmlNodePtr border = add_element(borders, word_ns, edge);
        if (!border || !add_attribute(border, "val", "single") ||
            !add_number_attribute(border, "sz", 4) || !add_attribute(border, "color", "B7C4D0"))
            return set_error(error, "Could not encode DOCX table borders");
    }
    xmlNodePtr grid = add_element(table, word_ns, "tblGrid");
    const long column_width = 9000 / object.width;
    for (unsigned column = 0; column < object.width; ++column) {
        xmlNodePtr grid_column = add_element(grid, word_ns, "gridCol");
        if (!grid_column || !add_number_attribute(grid_column, "w", column_width))
            return set_error(error, "Could not encode DOCX table grid");
    }
    for (unsigned row = 0; row < object.height; ++row) {
        xmlNodePtr row_node = add_element(table, word_ns, "tr");
        for (unsigned column = 0; column < object.width; ++column) {
            Text value;
            if (!object.cell(row, column, value)) return set_error(error, "DOCX table cell data is invalid");
            xmlNodePtr cell = add_element(row_node, word_ns, "tc");
            xmlNodePtr cell_properties = add_element(cell, word_ns, "tcPr");
            xmlNodePtr cell_width = add_element(cell_properties, word_ns, "tcW");
            if (!cell_width || !add_number_attribute(cell_width, "w", column_width) ||
                !add_attribute(cell_width, "type", "dxa"))
                return set_error(error, "Could not encode DOCX table cell width");
            xmlNodePtr paragraph = add_element(cell, word_ns, "p");
            xmlNodePtr run = add_element(paragraph, word_ns, "r");
            if (!run || !append_xml_text(run, word_ns,
                    xmlSearchNsByHref(run->doc, run, BAD_CAST "http://www.w3.org/XML/1998/namespace"),
                    value.c_str(), value.size()))
                return set_error(error, "Could not encode DOCX table text");
        }
    }
    return true;
}

bool add_relationship(xmlNodePtr root, xmlNsPtr ns, const char *id,
                      const char *type, const char *target) {
    xmlNodePtr item = add_element(root, ns, "Relationship");
    return item && add_attribute(item, "Id", id) && add_attribute(item, "Type", type) &&
        add_attribute(item, "Target", target);
}

bool add_package_xml(Package &package, const char *name, xmlDocPtr document, Text &error) {
    Bytes bytes;
    char detail[256] = {};
    bool ok = serialize_xml(document, bytes, detail, sizeof(detail)) &&
        package.add(name, bytes.data, bytes.size, detail, sizeof(detail));
    if (!ok) return set_package_error(error, detail);
    return true;
}

bool add_numbering_part(Package &package, Text &error) {
    xmlNsPtr word_ns = nullptr;
    xmlDocPtr doc = new_xml_document("numbering", WordNs, "w", word_ns);
    if (!doc) return set_error(error, "Not enough memory to create DOCX numbering");
    xmlNodePtr root = xmlDocGetRootElement(doc);
    for (unsigned i = 0; i < 2; ++i) {
        xmlNodePtr abstract = add_element(root, word_ns, "abstractNum");
        xmlNodePtr multi = add_element(abstract, word_ns, "multiLevelType");
        xmlNodePtr level = add_element(abstract, word_ns, "lvl");
        if (!abstract || !multi || !level || !add_number_attribute(abstract, "abstractNumId", i) ||
            !add_attribute(multi, "val", "singleLevel") || !add_number_attribute(level, "ilvl", 0)) {
            xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX list definition");
        }
        xmlNodePtr start = add_element(level, word_ns, "start");
        xmlNodePtr format = add_element(level, word_ns, "numFmt");
        xmlNodePtr text = add_element(level, word_ns, "lvlText");
        xmlNodePtr justification = add_element(level, word_ns, "lvlJc");
        xmlNodePtr paragraph = add_element(level, word_ns, "pPr");
        xmlNodePtr indent = add_element(paragraph, word_ns, "ind");
        const bool bullet = i == 0;
        if (!start || !format || !text || !justification || !indent ||
            !add_attribute(start, "val", "1") || !add_attribute(format, "val", bullet ? "bullet" : "decimal") ||
            !add_attribute(text, "val", bullet ? "•" : "%1.") ||
            !add_attribute(justification, "val", "left") ||
            !add_number_attribute(indent, "left", 720) || !add_number_attribute(indent, "hanging", 360)) {
            xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX list levels");
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        xmlNodePtr number = add_element(root, word_ns, "num");
        xmlNodePtr abstract_id = add_element(number, word_ns, "abstractNumId");
        if (!number || !abstract_id || !add_number_attribute(number, "numId", i + 1) ||
            !add_number_attribute(abstract_id, "val", i)) {
            xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX list instances");
        }
    }
    bool ok = add_package_xml(package, "word/numbering.xml", doc, error);
    xmlFreeDoc(doc);
    return ok;
}

bool add_styles_part(Package &package, const Document &document, Text &error) {
    xmlNsPtr word_ns = nullptr;
    xmlDocPtr doc = new_xml_document("styles", WordNs, "w", word_ns);
    if (!doc) return set_error(error, "Not enough memory to create DOCX styles");
    xmlNodePtr root = xmlDocGetRootElement(doc);
    xmlNodePtr defaults = add_element(root, word_ns, "docDefaults");
    xmlNodePtr run_default = add_element(defaults, word_ns, "rPrDefault");
    xmlNodePtr run_properties = add_element(run_default, word_ns, "rPr");
    const TextStyle &normal = document.styles[0];
    xmlNodePtr fonts = add_element(run_properties, word_ns, "rFonts");
    const char *family = normal.family == FontFamily::Mono ? "Liberation Mono" :
        normal.family == FontFamily::Sans ? "Liberation Sans" : "Liberation Serif";
    xmlNodePtr size = add_element(run_properties, word_ns, "sz");
    if (!defaults || !run_default || !run_properties || !fonts || !size ||
        !add_attribute(fonts, "ascii", family) || !add_attribute(fonts, "hAnsi", family) ||
        !add_attribute(fonts, "eastAsia", family) || !add_number_attribute(size, "val", normal.size * 2L)) {
        xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX default style");
    }
    for (unsigned i = 0; i < 4; ++i) {
        char id[16], name[24];
        if (i) {
            snprintf(id, sizeof(id), "Heading%u", i);
            snprintf(name, sizeof(name), "heading %u", i);
        } else {
            snprintf(id, sizeof(id), "Normal");
            snprintf(name, sizeof(name), "Normal");
        }
        xmlNodePtr style = add_element(root, word_ns, "style");
        xmlNodePtr display = add_element(style, word_ns, "name");
        if (!style || !display || !add_attribute(style, "type", "paragraph") ||
            !add_attribute(style, "styleId", id) || !add_attribute(display, "val", name)) {
            xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX named styles");
        }
        if (!i && !add_attribute(style, "default", "1")) {
            xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX default paragraph style");
        }
        if (i) {
            xmlNodePtr based = add_element(style, word_ns, "basedOn");
            xmlNodePtr outline = add_element(style, word_ns, "pPr");
            xmlNodePtr outline_level = add_element(outline, word_ns, "outlineLvl");
            if (!based || !outline_level || !add_attribute(based, "val", "Normal") ||
                !add_number_attribute(outline_level, "val", i - 1)) {
                xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX heading styles");
            }
        }
    }
    xmlNodePtr page_number_style = add_element(root, word_ns, "style");
    xmlNodePtr page_number_name = add_element(page_number_style, word_ns, "name");
    xmlNodePtr page_number_properties = add_element(page_number_style, word_ns, "pPr");
    xmlNodePtr page_number_alignment = add_element(page_number_properties, word_ns, "jc");
    if (!page_number_style || !page_number_name || !page_number_alignment ||
        !add_attribute(page_number_style, "type", "paragraph") ||
        !add_attribute(page_number_style, "styleId", "ReliefPageNumber") ||
        !add_attribute(page_number_name, "val", "ReliefWord page number") ||
        !add_attribute(page_number_alignment, "val", "center")) {
        xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX page number style");
    }
    bool ok = add_package_xml(package, "word/styles.xml", doc, error);
    xmlFreeDoc(doc);
    return ok;
}

bool add_core_part(Package &package, const Document &document, Text &error) {
    xmlNsPtr core_ns = nullptr;
    xmlDocPtr doc = new_xml_document("coreProperties", CoreNs, "cp", core_ns);
    if (!doc) return set_error(error, "Not enough memory to create DOCX metadata");
    xmlNodePtr root = xmlDocGetRootElement(doc);
    xmlNsPtr dc_ns = xmlNewNs(root, BAD_CAST DcNs, BAD_CAST "dc");
    xmlNsPtr terms_ns = xmlNewNs(root, BAD_CAST DctermsNs, BAD_CAST "dcterms");
    bool ok = dc_ns && terms_ns &&
        add_text_node(root, dc_ns, "title", document.title.c_str(), document.title.size()) &&
        add_text_node(root, dc_ns, "creator", document.author.c_str(), document.author.size());
    if (!ok) {
        xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX metadata");
    }
    ok = add_package_xml(package, "docProps/core.xml", doc, error);
    xmlFreeDoc(doc);
    return ok;
}

bool add_page_field(xmlNodePtr paragraph, xmlNsPtr word_ns) {
    xmlNodePtr field = add_element(paragraph, word_ns, "fldSimple");
    xmlNodePtr run = add_element(field, word_ns, "r");
    return field && add_attribute(field, "instr", " PAGE ") &&
        add_text_node(run, word_ns, "t", "1", 1);
}

bool add_decoration_text(xmlNodePtr paragraph, xmlNsPtr word_ns, xmlNsPtr xml_ns,
                         const Text &text) {
    size_t start = 0;
    while (start < text.size()) {
        const char *marker = strstr(text.c_str() + start, "{page}");
        size_t end = marker ? static_cast<size_t>(marker - text.c_str()) : text.size();
        if (end > start) {
            xmlNodePtr run = add_element(paragraph, word_ns, "r");
            if (!run || !append_xml_text(run, word_ns, xml_ns, text.c_str() + start, end - start)) return false;
        }
        if (!marker) break;
        if (!add_page_field(paragraph, word_ns)) return false;
        start = end + 6;
    }
    return true;
}

bool add_header_footer_part(Package &package, const char *part_name,
                            const char *root_name, const Text &text, bool page_numbers,
                            Text &error) {
    xmlNsPtr word_ns = nullptr;
    xmlDocPtr doc = new_xml_document(root_name, WordNs, "w", word_ns);
    if (!doc) return set_error(error, "Not enough memory to create DOCX page decoration");
    xmlNodePtr root = xmlDocGetRootElement(doc);
    xmlNsPtr xml_ns = xmlSearchNs(doc, root, BAD_CAST "xml");
    if (!xml_ns) {
        xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX header or footer");
    }
    bool ok = true;
    if (!text.empty()) {
        xmlNodePtr paragraph = add_element(root, word_ns, "p");
        ok = paragraph && add_decoration_text(paragraph, word_ns, xml_ns, text);
    }
    if (ok && page_numbers) {
        xmlNodePtr paragraph = add_element(root, word_ns, "p");
        xmlNodePtr properties = add_element(paragraph, word_ns, "pPr");
        xmlNodePtr style = add_element(properties, word_ns, "pStyle");
        ok = style && add_attribute(style, "val", "ReliefPageNumber") && add_page_field(paragraph, word_ns);
    }
    if (ok) ok = add_package_xml(package, part_name, doc, error);
    xmlFreeDoc(doc);
    return ok || set_error(error, "Could not encode DOCX header or footer text");
}

} // namespace

bool decode_docx(const Package &package, Document &output, Text &error, Text *warning) {
    if (warning) warning->clear();
    bool lossy = false;
    Array<Relationship> root_relationships;
    if (!load_relationships(package, "", root_relationships, error)) return false;
    char document_part[2048];
    if (!part_for_type(root_relationships, "/officeDocument", "", document_part, sizeof(document_part)))
        return set_error(error, "DOCX package has no main document relationship");
    if (!validate_content_type(package, document_part, error)) return false;
    size_t document_size = 0;
    const unsigned char *document_bytes = package.find(document_part, document_size);
    if (!document_bytes) return set_error(error, "DOCX main document part is missing");
    char detail[256] = {};
    xmlDocPtr document_xml = parse_xml(document_bytes, document_size, detail, sizeof(detail));
    if (!document_xml) return set_package_error(error, detail);
    xmlNodePtr root = xmlDocGetRootElement(document_xml);
    xmlNodePtr body = child(root, "body");
    if (!root || !element(root, "document") || !body) {
        xmlFreeDoc(document_xml);
        return set_error(error, "DOCX main document has an invalid structure");
    }
    Array<Relationship> document_relationships;
    if (!load_relationships(package, document_part, document_relationships, error)) {
        xmlFreeDoc(document_xml);
        return false;
    }
    NumberingMap numbering;
    if (!load_numbering(package, document_relationships, document_part, numbering, error)) {
        xmlFreeDoc(document_xml);
        return false;
    }
    StyleCatalog styles;
    styles.numbering = &numbering;
    if (!load_styles(package, document_relationships, document_part, styles, lossy, error)) {
        xmlFreeDoc(document_xml);
        return false;
    }
    Document candidate;
    if (!candidate.init()) {
        xmlFreeDoc(document_xml);
        return set_error(error, "Not enough memory to initialize DOCX document");
    }
    candidate.page.page_numbers = false;
    candidate.styles[0] = styles.run_default;
    InlineContext context{&candidate, &package, &document_relationships, document_part,
                          {}, &lossy, &error, candidate.styles[0], &styles};
    bool have_block = false;
    for (xmlNodePtr node = body->children; node; node = node->next) {
        if (element(node, "p") || element(node, "tbl")) {
            if (have_block && !add_paragraph_break(candidate, {}, error)) {
                xmlFreeDoc(document_xml);
                return false;
            }
            have_block = true;
        }
        if (element(node, "p")) {
            ParagraphStyle style = styles.paragraph_default;
            TextStyle run_style = styles.run_default;
            if (!styles.default_paragraph.empty())
                styles.apply(styles.default_paragraph, run_style, &style, lossy);
            Text paragraph_style;
            xmlNodePtr properties = child(node, "pPr");
            if (get_property(child(properties, "pStyle"), "val", paragraph_style))
                styles.apply(paragraph_style, run_style, &style, lossy);
            read_paragraph_style(properties, style, lossy);
            apply_numbering(properties, numbering, lossy, style);
            candidate.paragraphs[candidate.paragraphs.size() - 1].style = style;
            context.paragraph_style = style;
            context.base_style = run_style;
            for (xmlNodePtr item = node->children; item; item = item->next) {
                if (!append_inline(item, 0, context)) {
                    xmlFreeDoc(document_xml);
                    return false;
                }
            }
        } else if (element(node, "tbl")) {
            if (!import_table(node, candidate, error, lossy)) {
                xmlFreeDoc(document_xml);
                return false;
            }
        } else if (element(node, "sectPr")) {
            read_page_settings(node, candidate.page, lossy);
            if (!read_header_footer(package, document_relationships, node, "headerReference", "/header",
                                   document_part, candidate.page.header, candidate.page.page_numbers, lossy, error) ||
                !read_header_footer(package, document_relationships, node, "footerReference", "/footer",
                                   document_part, candidate.page.footer, candidate.page.page_numbers, lossy, error)) {
                xmlFreeDoc(document_xml);
                return false;
            }
        } else if (node->type == XML_ELEMENT_NODE) lossy = true;
    }
    if (!load_core_metadata(package, root_relationships, candidate.title, candidate.author, lossy, error)) {
        xmlFreeDoc(document_xml);
        return false;
    }
    xmlFreeDoc(document_xml);
    Text validation;
    if (!candidate.validate(validation)) return set_error(error, validation.c_str());
    if (warning && !warning->set(lossy ?
        "Some DOCX content or formatting was simplified. Complex layouts, fields and review data may be lost. Save a copy to preserve the original file." :
        "DOCX support covers common text, paragraphs, tables and PNG images. Complex layouts, fields and review data may be lost. Save a copy to preserve the original file."))
        return set_error(error, "Not enough memory to create the DOCX compatibility notice");
    output = static_cast<Document &&>(candidate);
    error.clear();
    return true;
}

bool encode_docx(const Document &document, Package &package, Text &error) {
    if (package.count() != 0) return set_error(error, "DOCX output package must be empty");
    Text validation;
    if (!document.validate(validation)) return set_error(error, validation.c_str());
    for (size_t i = 0; i < document.chars.size(); ++i)
        if (!xml_legal_codepoint(document.chars[i].codepoint) && document.chars[i].codepoint != '\f')
            return set_error(error, "DOCX cannot represent a control character in the document");
    if (!xml_legal_text(document.title, false) || !xml_legal_text(document.author, false) ||
        !xml_legal_text(document.page.header, true) || !xml_legal_text(document.page.footer, true))
        return set_error(error, "DOCX metadata or page decoration contains an unsupported control character");
    for (size_t i = 0; i < document.embedded.size(); ++i) {
        const Embedded &object = document.embedded[i];
        if (object.kind != EmbeddedKind::Table) continue;
        for (unsigned row = 0; row < object.height; ++row) {
            for (unsigned column = 0; column < object.width; ++column) {
                Text value;
                if (!object.cell(row, column, value) || !xml_legal_text(value, true))
                    return set_error(error, "DOCX table contains an unsupported control character");
            }
        }
    }
    if (!document.comments.empty() || !document.changes.empty() || document.track_changes)
        return set_error(error, "DOCX export cannot yet preserve review comments or tracked changes. Save in ReliefWord format to retain review data.");
    bool has_numbering = false, has_header = !document.page.header.empty();
    bool has_footer = !document.page.footer.empty() || document.page.page_numbers;
    Array<Text> image_ids;
    Array<Text> image_paths;
    for (size_t i = 0; i < document.embedded.size(); ++i) {
        const Embedded &object = document.embedded[i];
        if (object.kind != EmbeddedKind::Image) continue;
        char relationship_id[32], path[64];
        snprintf(relationship_id, sizeof(relationship_id), "rIdImage%zu", image_ids.size() + 1);
        snprintf(path, sizeof(path), "word/media/image%zu.png", image_paths.size() + 1);
        Text id, media_path;
        if (!id.set(relationship_id) || !media_path.set(path) || !image_ids.push(static_cast<Text &&>(id)) ||
            !image_paths.push(static_cast<Text &&>(media_path)))
            return set_error(error, "Not enough memory to track DOCX images");
        char package_error[256] = {};
        if (!package.add(path, object.contents.c_str(), object.contents.size(), package_error, sizeof(package_error)))
            return set_package_error(error, package_error);
    }
    for (size_t i = 0; i < document.paragraphs.size(); ++i)
        if (document.paragraphs[i].style.list != ListKind::Plain) has_numbering = true;
    if (has_numbering && !add_numbering_part(package, error)) return false;
    if (!add_styles_part(package, document, error)) return false;
    if (has_header && !add_header_footer_part(package, "word/header1.xml", "hdr", document.page.header, false, error)) return false;
    if (has_footer && !add_header_footer_part(package, "word/footer1.xml", "ftr", document.page.footer, document.page.page_numbers, error)) return false;

    xmlNsPtr word_ns = nullptr;
    xmlDocPtr doc = new_xml_document("document", WordNs, "w", word_ns);
    if (!doc) return set_error(error, "Not enough memory to create DOCX document");
    xmlNodePtr root = xmlDocGetRootElement(doc);
    xmlNsPtr rel_ns = xmlNewNs(root, BAD_CAST RelNs, BAD_CAST "r");
    xmlNsPtr drawing_ns = xmlNewNs(root, BAD_CAST DrawingNs, BAD_CAST "wp");
    xmlNsPtr main_ns = xmlNewNs(root, BAD_CAST DrawingMainNs, BAD_CAST "a");
    xmlNsPtr picture_ns = xmlNewNs(root, BAD_CAST PictureNs, BAD_CAST "pic");
    xmlNsPtr xml_ns = xmlSearchNs(doc, root, BAD_CAST "xml");
    (void)rel_ns;
    (void)drawing_ns;
    (void)main_ns;
    (void)picture_ns;
    if (!rel_ns || !drawing_ns || !main_ns || !picture_ns || !xml_ns) {
        xmlFreeDoc(doc); return set_error(error, "Could not create DOCX namespaces");
    }
    xmlNodePtr body = add_element(root, word_ns, "body");
    if (!body) { xmlFreeDoc(doc); return set_error(error, "Could not create DOCX document body"); }
    for (size_t p = 0; p < document.paragraphs.size(); ++p) {
        size_t begin = document.paragraphs[p].start;
        size_t end = p + 1 < document.paragraphs.size() ? document.paragraphs[p + 1].start - 1 : document.chars.size();
        const ParagraphStyle &style = document.paragraphs[p].style;
        size_t segment = begin;
        bool wrote_paragraph = false;
        for (size_t at = begin; at < end; ++at) {
            const Embedded *object = document.chars[at].codepoint == ObjectMarker ? document.object_at(at) : nullptr;
            if (!object || object->kind != EmbeddedKind::Table) continue;
            if (at > segment) {
                xmlNodePtr paragraph = add_element(body, word_ns, "p");
                if (!paragraph || !add_paragraph_properties(paragraph, word_ns, style, error) ||
                    !encode_range(document, segment, at, paragraph, word_ns, xml_ns, image_ids, error)) {
                    xmlFreeDoc(doc); return false;
                }
                wrote_paragraph = true;
            }
            if (!append_table_xml(body, word_ns, *object, error)) { xmlFreeDoc(doc); return false; }
            wrote_paragraph = true;
            segment = at + 1;
        }
        if (segment < end || !wrote_paragraph) {
            xmlNodePtr paragraph = add_element(body, word_ns, "p");
            if (!paragraph || !add_paragraph_properties(paragraph, word_ns, style, error) ||
                !encode_range(document, segment, end, paragraph, word_ns, xml_ns, image_ids, error)) {
                xmlFreeDoc(doc); return false;
            }
        }
    }
    xmlNodePtr section = add_element(body, word_ns, "sectPr");
    if (has_header) {
        xmlNodePtr reference = add_element(section, word_ns, "headerReference");
        if (!reference || !xmlSetNsProp(reference, rel_ns, BAD_CAST "id", BAD_CAST "rIdHeader") ||
            !add_attribute(reference, "type", "default")) { xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX header relationship"); }
    }
    if (has_footer) {
        xmlNodePtr reference = add_element(section, word_ns, "footerReference");
        if (!reference || !xmlSetNsProp(reference, rel_ns, BAD_CAST "id", BAD_CAST "rIdFooter") ||
            !add_attribute(reference, "type", "default")) { xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX footer relationship"); }
    }
    xmlNodePtr page_size = add_element(section, word_ns, "pgSz");
    xmlNodePtr margins = add_element(section, word_ns, "pgMar");
    if (!section || !page_size || !margins ||
        !add_number_attribute(page_size, "w", document.page.width * 20L) ||
        !add_number_attribute(page_size, "h", document.page.height * 20L) ||
        !add_number_attribute(margins, "top", document.page.top * 20L) ||
        !add_number_attribute(margins, "bottom", document.page.bottom * 20L) ||
        !add_number_attribute(margins, "left", document.page.left * 20L) ||
        !add_number_attribute(margins, "right", document.page.right * 20L)) {
        xmlFreeDoc(doc); return set_error(error, "Could not encode DOCX page settings");
    }
    if (!add_core_part(package, document, error)) {
        xmlFreeDoc(doc); return false;
    }
    if (!add_package_xml(package, "word/document.xml", doc, error)) { xmlFreeDoc(doc); return false; }
    xmlFreeDoc(doc);

    xmlNsPtr package_ns = nullptr;
    xmlDocPtr relationships_doc = new_xml_document("Relationships", PackageRelNs, nullptr, package_ns);
    if (!relationships_doc) return set_error(error, "Not enough memory to create DOCX relationships");
    xmlNodePtr relationships_root = xmlDocGetRootElement(relationships_doc);
    bool ok = add_relationship(relationships_root, package_ns, "rIdStyles",
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles", "styles.xml");
    if (has_numbering) ok = ok && add_relationship(relationships_root, package_ns, "rIdNumbering",
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering", "numbering.xml");
    if (has_header) ok = ok && add_relationship(relationships_root, package_ns, "rIdHeader",
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/header", "header1.xml");
    if (has_footer) ok = ok && add_relationship(relationships_root, package_ns, "rIdFooter",
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer", "footer1.xml");
    for (size_t i = 0; ok && i < image_ids.size(); ++i) {
        char id[32], target[64];
        snprintf(id, sizeof(id), "rIdImage%zu", i + 1);
        snprintf(target, sizeof(target), "media/image%zu.png", i + 1);
        ok = add_relationship(relationships_root, package_ns, id,
            "http://schemas.openxmlformats.org/officeDocument/2006/relationships/image", target);
    }
    if (!ok || !add_package_xml(package, "word/_rels/document.xml.rels", relationships_doc, error)) {
        xmlFreeDoc(relationships_doc); return set_error(error, "Could not encode DOCX document relationships");
    }
    xmlFreeDoc(relationships_doc);

    xmlDocPtr root_rels_doc = new_xml_document("Relationships", PackageRelNs, nullptr, package_ns);
    if (!root_rels_doc) return set_error(error, "Not enough memory to create DOCX package relationships");
    xmlNodePtr root_relationships = xmlDocGetRootElement(root_rels_doc);
    ok = add_relationship(root_relationships, package_ns, "rIdOfficeDocument",
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument", "word/document.xml") &&
        add_relationship(root_relationships, package_ns, "rIdCoreProperties",
        "http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties", "docProps/core.xml");
    if (!ok || !add_package_xml(package, "_rels/.rels", root_rels_doc, error)) {
        xmlFreeDoc(root_rels_doc); return set_error(error, "Could not encode DOCX package relationships");
    }
    xmlFreeDoc(root_rels_doc);

    xmlDocPtr types_doc = new_xml_document("Types", ContentTypeNs, nullptr, package_ns);
    if (!types_doc) return set_error(error, "Not enough memory to create DOCX content types");
    xmlNodePtr types_root = xmlDocGetRootElement(types_doc);
    xmlNodePtr default_rels = add_element(types_root, package_ns, "Default");
    xmlNodePtr default_xml = add_element(types_root, package_ns, "Default");
    xmlNodePtr default_png = add_element(types_root, package_ns, "Default");
    ok = default_rels && default_xml && default_png && add_attribute(default_rels, "Extension", "rels") &&
        add_attribute(default_rels, "ContentType", "application/vnd.openxmlformats-package.relationships+xml") &&
        add_attribute(default_xml, "Extension", "xml") && add_attribute(default_xml, "ContentType", "application/xml") &&
        add_attribute(default_png, "Extension", "png") && add_attribute(default_png, "ContentType", "image/png");
    struct Override { const char *name; const char *type; };
    const Override overrides[] = {
        {"/word/document.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"},
        {"/word/styles.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"},
        {"/docProps/core.xml", "application/vnd.openxmlformats-package.core-properties+xml"}
    };
    for (const Override &item : overrides) {
        xmlNodePtr override_node = add_element(types_root, package_ns, "Override");
        ok = ok && override_node && add_attribute(override_node, "PartName", item.name) &&
            add_attribute(override_node, "ContentType", item.type);
    }
    if (has_numbering) {
        xmlNodePtr item = add_element(types_root, package_ns, "Override");
        ok = ok && item && add_attribute(item, "PartName", "/word/numbering.xml") &&
            add_attribute(item, "ContentType", "application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml");
    }
    if (has_header) {
        xmlNodePtr item = add_element(types_root, package_ns, "Override");
        ok = ok && item && add_attribute(item, "PartName", "/word/header1.xml") &&
            add_attribute(item, "ContentType", "application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml");
    }
    if (has_footer) {
        xmlNodePtr item = add_element(types_root, package_ns, "Override");
        ok = ok && item && add_attribute(item, "PartName", "/word/footer1.xml") &&
            add_attribute(item, "ContentType", "application/vnd.openxmlformats-officedocument.wordprocessingml.footer+xml");
    }
    if (!ok || !add_package_xml(package, "[Content_Types].xml", types_doc, error)) {
        xmlFreeDoc(types_doc); return set_error(error, "Could not encode DOCX content types");
    }
    xmlFreeDoc(types_doc);
    error.clear();
    return true;
}

} // namespace rw
