#include "pptx.h"

#include <errno.h>
#include <math.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libxml/parser.h>

namespace rp {
namespace {

using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;
using reliefos::ooxml::parse_xml;
using reliefos::ooxml::relationship_part_name;
using reliefos::ooxml::relationship_target;
using reliefos::ooxml::serialize_xml;

constexpr const char *NsPresentation = "http://schemas.openxmlformats.org/presentationml/2006/main";
constexpr const char *NsDrawing = "http://schemas.openxmlformats.org/drawingml/2006/main";
constexpr const char *NsRelationships = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr const char *NsPackageRelationships = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr const char *NsContentTypes = "http://schemas.openxmlformats.org/package/2006/content-types";
constexpr const char *NsCoreProperties = "http://schemas.openxmlformats.org/package/2006/metadata/core-properties";
constexpr const char *NsDc = "http://purl.org/dc/elements/1.1/";
constexpr const char *NsDcterms = "http://purl.org/dc/terms/";
constexpr double EmuPerPixel = 9525.0;
constexpr const char *NsReliefSettings = "urn:reliefos:presentation:settings:v1";

bool fail(Text &error, const char *message) {
    error.set(message);
    return false;
}

bool fail(Text &error, const char *message, const char *detail) {
    char buffer[256];
    int length = snprintf(buffer, sizeof(buffer), "%s: %s", message, detail ? detail : "");
    if (length < 0 || static_cast<size_t>(length) >= sizeof(buffer)) return fail(error, message);
    return fail(error, buffer);
}

struct XmlDocument {
    xmlDocPtr value = nullptr;
    ~XmlDocument() { if (value) xmlFreeDoc(value); }
    XmlDocument() = default;
    XmlDocument(const XmlDocument &) = delete;
    XmlDocument &operator=(const XmlDocument &) = delete;
};

bool element(const xmlNode *node, const char *name) {
    return node && node->type == XML_ELEMENT_NODE && xmlStrEqual(node->name, BAD_CAST name);
}

xmlNode *first_child(xmlNode *node, const char *name) {
    for (xmlNode *at = node ? node->children : nullptr; at; at = at->next)
        if (element(at, name)) return at;
    return nullptr;
}

xmlNode *first_descendant(xmlNode *node, const char *name) {
    for (xmlNode *at = node; at; at = at->next) {
        if (element(at, name)) return at;
        if (xmlNode *found = first_descendant(at->children, name)) return found;
    }
    return nullptr;
}

bool attr(xmlNode *node, const char *name, Text &value) {
    if (!node) return false;
    xmlChar *raw = xmlGetProp(node, BAD_CAST name);
    if (!raw) return false;
    bool ok = value.set(reinterpret_cast<const char *>(raw));
    xmlFree(raw);
    return ok;
}

bool relationship_attr(xmlNode *node, const char *name, Text &value) {
    if (!node) return false;
    xmlChar *raw = xmlGetNsProp(node, BAD_CAST name, BAD_CAST NsRelationships);
    if (!raw) return false;
    bool ok = value.set(reinterpret_cast<const char *>(raw));
    xmlFree(raw);
    return ok;
}

bool attr_equals(xmlNode *node, const char *name, const char *expected) {
    if (!node) return false;
    xmlChar *raw = xmlGetProp(node, BAD_CAST name);
    bool matches = raw && xmlStrEqual(raw, BAD_CAST expected);
    if (raw) xmlFree(raw);
    return matches;
}

bool parse_unsigned(xmlNode *node, const char *name, uint64_t maximum, uint64_t &value) {
    Text text;
    if (!attr(node, name, text) || text.empty()) return false;
    char *end = nullptr;
    if (text.c_str()[0] == '-') return false;
    errno = 0;
    unsigned long long parsed = strtoull(text.c_str(), &end, 10);
    if (errno || !end || end == text.c_str() || *end || parsed > maximum) return false;
    value = static_cast<uint64_t>(parsed);
    return true;
}

bool parse_signed(xmlNode *node, const char *name, int64_t &value) {
    Text text;
    if (!attr(node, name, text) || text.empty()) return false;
    char *end = nullptr;
    errno = 0;
    long long parsed = strtoll(text.c_str(), &end, 10);
    if (errno || !end || end == text.c_str() || *end) return false;
    value = static_cast<int64_t>(parsed);
    return true;
}

bool parse_xml_part(const Package &package, const char *name, XmlDocument &document,
                    Text &error, bool required = true) {
    size_t length = 0;
    const unsigned char *bytes = package.find(name, length);
    if (!bytes) return required ? fail(error, "PPTX is missing a required part", name) : true;
    char detail[192] = {};
    document.value = parse_xml(bytes, length, detail, sizeof(detail));
    return document.value || fail(error, "Could not parse PPTX XML", detail);
}

struct Relationship {
    Text id;
    Text type;
    Text target;
    bool external = false;
};

bool load_relationships(const Package &package, const char *source, Array<Relationship> &output,
                        Text &error, bool required = true) {
    char rel_name[2048];
    if (!relationship_part_name(source, rel_name, sizeof(rel_name)))
        return fail(error, "PPTX relationship path is invalid");
    XmlDocument document;
    if (!parse_xml_part(package, rel_name, document, error, required)) return false;
    if (!document.value) return true;
    xmlNode *root = xmlDocGetRootElement(document.value);
    if (!element(root, "Relationships")) return fail(error, "Invalid PPTX relationship part", rel_name);
    for (xmlNode *node = root->children; node; node = node->next) {
        if (!element(node, "Relationship")) continue;
        Relationship relation;
        if (!attr(node, "Id", relation.id) || relation.id.empty() ||
            !attr(node, "Type", relation.type) || relation.type.empty())
            return fail(error, "PPTX relationship is missing an identifier or type");
        Text raw_target;
        if (!attr(node, "Target", raw_target) || raw_target.empty())
            return fail(error, "PPTX relationship is missing a target");
        relation.external = attr_equals(node, "TargetMode", "External");
        if (!relation.external) {
            char resolved[2048];
            if (!relationship_target(source, raw_target.c_str(), resolved, sizeof(resolved)))
                return fail(error, "PPTX relationship target is unsafe", raw_target.c_str());
            if (!relation.target.set(resolved)) return fail(error, "Not enough memory to parse PPTX relationships");
        }
        for (size_t i = 0; i < output.size(); ++i)
            if (output[i].id == relation.id) return fail(error, "PPTX relationship identifiers are duplicated");
        if (!output.push(static_cast<Relationship &&>(relation)))
            return fail(error, "Not enough memory to parse PPTX relationships");
    }
    return true;
}

const Relationship *relationship_by_id(const Array<Relationship> &relations, const char *id) {
    for (size_t i = 0; id && i < relations.size(); ++i)
        if (relations[i].id == id) return &relations[i];
    return nullptr;
}

const Relationship *relationship_by_type(const Array<Relationship> &relations, const char *suffix) {
    const size_t size = strlen(suffix);
    for (size_t i = 0; i < relations.size(); ++i) {
        const Text &type = relations[i].type;
        if (type.size() >= size && !memcmp(type.c_str() + type.size() - size, suffix, size))
            return &relations[i];
    }
    return nullptr;
}

bool parse_rgb_node(xmlNode *node, uint32_t &rgb) {
    if (!node) return false;
    xmlNode *color = first_descendant(node, "srgbClr");
    Text value;
    if (!color || !attr(color, "val", value) || value.size() != 6) return false;
    uint32_t parsed = 0;
    for (size_t i = 0; i < 6; ++i) {
        char digit = value.c_str()[i];
        unsigned nibble;
        if (digit >= '0' && digit <= '9') nibble = unsigned(digit - '0');
        else if (digit >= 'a' && digit <= 'f') nibble = unsigned(digit - 'a' + 10);
        else if (digit >= 'A' && digit <= 'F') nibble = unsigned(digit - 'A' + 10);
        else return false;
        parsed = (parsed << 4) | nibble;
    }
    rgb = parsed;
    return true;
}

struct ThemePalette {
    const char *names[16] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink", "bg1", "tx1", "bg2", "tx2"};
    uint32_t colors[16] = {0, 0xffffff, 0x1f497d, 0xeeece1, 0x4f81bd, 0xc0504d, 0x9bbb59, 0x8064a2, 0x4bacc6, 0xf79646, 0xff, 0x800080, 0xffffff, 0, 0xeeece1, 0x1f497d};
    size_t index(const char *name) const {
        for (size_t i = 0; i < 16; ++i) if (!strcmp(names[i], name)) return i;
        return SIZE_MAX;
    }
};

bool load_theme(const Package &package, const Array<Relationship> &relations, xmlNode *master,
                ThemePalette &palette, Text &error) {
    const Relationship *relation = relationship_by_type(relations, "/theme");
    if (relation) {
        if (relation->external) return fail(error, "PPTX theme relationship cannot be external");
        XmlDocument document;
        if (!parse_xml_part(package, relation->target.c_str(), document, error)) return false;
        xmlNode *scheme = first_descendant(xmlDocGetRootElement(document.value), "clrScheme");
        for (size_t i = 0; i < 12; ++i) {
            xmlNode *entry = first_child(scheme, palette.names[i]);
            uint32_t color;
            if (parse_rgb_node(entry, color)) palette.colors[i] = color;
            else {
                xmlNode *system = first_child(entry, "sysClr");
                Text value;
                if (attr(system, "lastClr", value) && value.size() == 6) {
                    char *end = nullptr;
                    unsigned long parsed = strtoul(value.c_str(), &end, 16);
                    if (end && !*end && parsed <= 0xffffff) palette.colors[i] = static_cast<uint32_t>(parsed);
                }
            }
        }
    }
    xmlNode *map = first_child(master, "clrMap");
    for (size_t i = 12; i < 16; ++i) {
        Text name;
        if (!attr(map, palette.names[i], name)) {
            const size_t defaults[] = {1, 0, 3, 2}; palette.colors[i] = palette.colors[defaults[i - 12]];
            continue;
        }
        size_t source = palette.index(name.c_str());
        if (source < 12) palette.colors[i] = palette.colors[source];
    }
    return true;
}

void resolve_theme_colors(xmlNode *node, const ThemePalette &palette) {
    for (xmlNode *at = node; at; at = at->next) {
        if (element(at, "schemeClr")) {
            Text name;
            if (attr(at, "val", name)) {
                size_t index = palette.index(name.c_str());
                if (index < 16) {
                    char value[7]; snprintf(value, sizeof(value), "%06X", palette.colors[index]);
                    xmlNodeSetName(at, BAD_CAST "srgbClr"); xmlSetProp(at, BAD_CAST "val", BAD_CAST value);
                }
            }
        }
        resolve_theme_colors(at->children, palette);
    }
}

bool append_text_content(xmlNode *node, Array<char> &text) {
    if (!node) return true;
    if (element(node, "br")) return text.push('\n');
    if (element(node, "t") || element(node, "fld")) {
        xmlChar *content = xmlNodeGetContent(node);
        if (!content) return true;
        size_t length = strlen(reinterpret_cast<const char *>(content));
        bool ok = text.reserve(text.size() + length);
        for (size_t i = 0; ok && i < length; ++i) ok = text.push(static_cast<char>(content[i]));
        xmlFree(content);
        return ok;
    }
    for (xmlNode *child = node->children; child; child = child->next)
        if (!append_text_content(child, text)) return false;
    return true;
}

bool text_body(xmlNode *body, Text &text, size_t limit) {
    Array<char> output;
    bool first = true;
    for (xmlNode *paragraph = body ? body->children : nullptr; paragraph; paragraph = paragraph->next) {
        if (!element(paragraph, "p")) continue;
        if (!first && !output.push('\n')) return false;
        first = false;
        for (xmlNode *child = paragraph->children; child; child = child->next)
            if (!append_text_content(child, output)) return false;
        if (output.size() > limit) return false;
    }
    return text.set(output.data(), output.size());
}

bool placeholder_shape(xmlNode *shape, const char *type) {
    xmlNode *nonvisual = first_child(shape, "nvSpPr");
    xmlNode *properties = first_child(nonvisual, "nvPr");
    xmlNode *placeholder = first_child(properties, "ph");
    return placeholder && attr_equals(placeholder, "type", type);
}

bool shape_placeholder(xmlNode *shape, Text &type) {
    xmlNode *nonvisual = first_child(shape, "nvSpPr");
    xmlNode *properties = first_child(nonvisual, "nvPr");
    xmlNode *placeholder = first_child(properties, "ph");
    if (!placeholder) return false;
    return attr(placeholder, "type", type) || type.set("obj");
}

bool geometry(xmlNode *shape_properties, float page_width, float page_height, Rect &rect,
              Text &error, const char *shape_name, bool horizontal_line = false) {
    xmlNode *transform = first_child(shape_properties, "xfrm");
    if (!transform) return false;
    uint64_t rotation = 0;
    if (parse_unsigned(transform, "rot", UINT32_MAX, rotation) && rotation != 0)
        return fail(error, "PPTX shape rotation is outside the supported model", shape_name);
    int64_t x, y, width, height;
    xmlNode *offset = first_child(transform, "off");
    xmlNode *extent = first_child(transform, "ext");
    if (!offset || !extent || !parse_signed(offset, "x", x) || !parse_signed(offset, "y", y) ||
        !parse_signed(extent, "cx", width) || !parse_signed(extent, "cy", height) ||
        width <= 0 || height < 0 || (!horizontal_line && !height))
        return fail(error, "PPTX shape has invalid geometry", shape_name);
    double px = static_cast<double>(x) / EmuPerPixel;
    double py = static_cast<double>(y) / EmuPerPixel;
    double pw = static_cast<double>(width) / EmuPerPixel;
    double ph = static_cast<double>(height) / EmuPerPixel;
    if (horizontal_line && !height) {
        ph = 4;
        py = fmax(0, fmin(page_height - ph, py - ph / 2));
    }
    if (!isfinite(px) || !isfinite(py) || !isfinite(pw) || !isfinite(ph) ||
        px < -0.02 || py < -0.02 || px + pw > page_width + 0.02 || py + ph > page_height + 0.02 ||
        pw > 4000 || ph > 4000)
        return fail(error, "PPTX shape lies outside the supported slide bounds", shape_name);
    rect = {static_cast<float>(px), static_cast<float>(py), static_cast<float>(pw), static_cast<float>(ph)};
    return true;
}

bool image_to_asset(const unsigned char *bytes, size_t length, Asset &asset, Text &error) {
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&png, bytes, length))
        return fail(error, "This PPTX image format is not supported (PNG is supported)");
    if (!png.width || !png.height || png.width > 4096 || png.height > 4096 ||
        uint64_t(png.width) * png.height * 4 > MaxAssetBytes) {
        png_image_free(&png);
        return fail(error, "PPTX image dimensions exceed the supported limit");
    }
    png.format = PNG_FORMAT_RGBA;
    size_t pixel_bytes = size_t(png.width) * png.height * 4;
    char *pixels = static_cast<char *>(malloc(pixel_bytes));
    bool ok = pixels && png_image_finish_read(&png, nullptr, pixels, 0, nullptr);
    if (ok) {
        asset.width = png.width;
        asset.height = png.height;
        ok = asset.rgba.set(pixels, pixel_bytes);
    }
    free(pixels);
    png_image_free(&png);
    return ok || fail(error, "Could not decode PPTX PNG image");
}

bool add_asset(Deck &deck, Asset &&asset, uint32_t &index, Text &error) {
    for (size_t i = 0; i < deck.assets.size(); ++i) {
        if (deck.assets[i].width == asset.width && deck.assets[i].height == asset.height &&
            deck.assets[i].rgba == asset.rgba) {
            index = static_cast<uint32_t>(i);
            return true;
        }
    }
    if (deck.assets.size() >= MaxAssets || !deck.assets.push(static_cast<Asset &&>(asset)))
        return fail(error, "PPTX exceeds the supported image count or memory limit");
    index = static_cast<uint32_t>(deck.assets.size() - 1);
    return true;
}

void read_shape_style(xmlNode *shape, Object &object) {
    xmlNode *properties = first_child(shape, "spPr");
    xmlNode *fill = first_child(properties, "solidFill");
    uint32_t color;
    if (parse_rgb_node(fill, color)) { object.style.fill = color; object.style.filled = true; }
    xmlNode *style = first_child(shape, "style");
    xmlNode *fill_reference = first_child(style, "fillRef");
    if (!fill && !first_child(properties, "noFill") && fill_reference && !attr_equals(fill_reference, "idx", "0") &&
        parse_rgb_node(fill_reference, color)) { object.style.fill = color; object.style.filled = true; }
    xmlNode *line = first_child(properties, "ln");
    if (line) {
        object.style.outlined = true;
        uint64_t width;
        if (parse_unsigned(line, "w", UINT32_MAX, width))
            object.style.line_width = static_cast<float>(static_cast<double>(width) / EmuPerPixel);
        if (parse_rgb_node(first_child(line, "solidFill"), color)) object.style.stroke = color;
        else if (!first_child(line, "solidFill")) object.style.outlined = false;
    }
    if (!line) {
        xmlNode *reference = first_child(style, "lnRef");
        if (reference && !attr_equals(reference, "idx", "0") && parse_rgb_node(reference, color)) {
            object.style.stroke = color; object.style.outlined = true; object.style.line_width = 1;
        }
    }
    xmlNode *font_reference = first_child(style, "fontRef");
    if (parse_rgb_node(font_reference, color)) object.style.text = color;
    xmlNode *body = first_child(shape, "txBody");
    xmlNode *paragraph = first_child(body, "p");
    xmlNode *paragraph_properties = first_child(paragraph, "pPr");
    Text alignment;
    if (attr(paragraph_properties, "algn", alignment)) {
        if (alignment == "ctr") object.style.alignment = Alignment::Center;
        else if (alignment == "r") object.style.alignment = Alignment::Right;
    }
    object.style.bullets = first_child(paragraph_properties, "buChar") ||
                           first_child(paragraph_properties, "buAutoNum");
    xmlNode *run_properties = first_descendant(body, "rPr");
    if (!run_properties) run_properties = first_descendant(body, "defRPr");
    if (run_properties) {
        object.style.bold = attr_equals(run_properties, "b", "1");
        object.style.italic = attr_equals(run_properties, "i", "1");
        object.style.underline = attr_equals(run_properties, "u", "sng");
        uint64_t size;
        if (parse_unsigned(run_properties, "sz", 14400, size) && size >= 450)
            object.style.font_size = static_cast<float>(static_cast<double>(size) / 75.0);
        if (parse_rgb_node(first_child(run_properties, "solidFill"), color)) object.style.text = color;
        xmlNode *latin = first_child(run_properties, "latin");
        Text family;
        if (attr(latin, "typeface", family)) {
            if (strstr(family.c_str(), "Mono") || strstr(family.c_str(), "Courier")) object.style.family = 2;
            else if (strstr(family.c_str(), "Arial") || strstr(family.c_str(), "Calibri") ||
                     strstr(family.c_str(), "Liberation") || family == "+mn-lt" || family == "+mj-lt") object.style.family = 1;
        }
    }
}

bool shape_text(xmlNode *shape, Text &text, Text &error) {
    xmlNode *body = first_child(shape, "txBody");
    if (!body) return true;
    if (!text_body(body, text, MaxTextBytes)) return fail(error, "PPTX text exceeds the supported object limit");
    return true;
}

struct OfficeObjectId { uint32_t office_id = 0, relief_id = 0; };

uint32_t nonvisual_id(xmlNode *shape, bool picture) {
    xmlNode *nonvisual = first_child(shape, picture ? "nvPicPr" : "nvSpPr");
    if (!nonvisual && !picture) nonvisual = first_child(shape, "nvCxnSpPr");
    xmlNode *properties = first_child(nonvisual, "cNvPr");
    uint64_t id = 0;
    if (!parse_unsigned(properties, "id", UINT32_MAX, id) || !id) return 0;
    return static_cast<uint32_t>(id);
}

bool custom_horizontal_line(xmlNode *properties) {
    xmlNode *geometry_node = first_child(properties, "custGeom");
    xmlNode *paths = first_child(geometry_node, "pathLst");
    xmlNode *path = first_child(paths, "path");
    xmlNode *move = first_child(path, "moveTo");
    xmlNode *line = first_child(path, "lnTo");
    int64_t x1 = 0, x2 = 0, y1 = 0, y2 = 0, width = 0, height = 0;
    if (!path || !move || !line || !parse_signed(path, "w", width) || !parse_signed(path, "h", height) ||
        !parse_signed(first_child(move, "pt"), "x", x1) || !parse_signed(first_child(move, "pt"), "y", y1) ||
        !parse_signed(first_child(line, "pt"), "x", x2) || !parse_signed(first_child(line, "pt"), "y", y2)) return false;
    size_t commands = 0;
    for (xmlNode *node = path->children; node; node = node->next) if (node->type == XML_ELEMENT_NODE) ++commands;
    return commands == 2 && width > 0 && height > 0 && x1 == 0 && x2 == width && y1 == y2 && y1 == height / 2;
}

bool parse_shape(xmlNode *shape, bool picture, const Array<Relationship> &relations,
                 const Package &package, Deck &deck, Slide &slide, uint32_t &next_id,
                 Array<OfficeObjectId> &object_ids, Text &error) {
    if (!picture && placeholder_shape(shape, "sldNum")) {
        if (deck.numbering == SlideNumbering::Disabled) deck.numbering = SlideNumbering::All;
        return true;
    }
    uint32_t office_id = nonvisual_id(shape, picture);
    if (!office_id) return fail(error, "PPTX shape has an invalid nonvisual identifier");
    xmlNode *properties = first_child(shape, "spPr");
    if (!properties) return fail(error, "PPTX shape is missing its geometry");
    Text name;
    xmlNode *nonvisual = first_child(shape, picture ? "nvPicPr" : "nvSpPr");
    if (attr(first_child(nonvisual, "cNvPr"), "name", name) &&
        strstr(name.c_str(), "Placeholder") && !first_child(shape, "txBody")) return true;

    Object object;
    object.kind = element(shape, "cxnSp") ? Kind::Line : Kind::Rectangle;
    object.id = next_id++;
    if (!object.id || object.id == UINT32_MAX) return fail(error, "PPTX object identifier limit exceeded");
    if (picture) {
        object.kind = Kind::Image;
        xmlNode *blip = first_descendant(shape, "blip");
        Text relation_id;
        if (!relationship_attr(blip, "embed", relation_id)) return fail(error, "PPTX picture has no embedded image relationship");
        const Relationship *relation = relationship_by_id(relations, relation_id.c_str());
        if (!relation || relation->external || !strstr(relation->type.c_str(), "/image"))
            return fail(error, "PPTX picture relationship is missing or invalid");
        size_t length = 0;
        const unsigned char *image = package.find(relation->target.c_str(), length);
        if (!image) return fail(error, "PPTX picture target is missing", relation->target.c_str());
        Asset asset;
        if (!image_to_asset(image, length, asset, error) || !add_asset(deck, static_cast<Asset &&>(asset), object.asset, error))
            return false;
    } else {
        xmlNode *geometry_node = first_child(properties, "prstGeom");
        Text preset;
        if (geometry_node && attr(geometry_node, "prst", preset)) {
            if (preset == "ellipse") object.kind = Kind::Ellipse;
            else if (preset == "line" || preset == "lineInv") object.kind = Kind::Line;
            else if (preset == "rightArrow") object.kind = Kind::Arrow;
            else if (!(preset == "rect")) return fail(error, "PPTX shape geometry is outside the supported model", preset.c_str());
        }
        if (first_child(properties, "custGeom") && !custom_horizontal_line(properties))
            return fail(error, "PPTX custom shape geometry is outside the supported model");
        if (first_child(properties, "custGeom")) object.kind = Kind::Line;
        if (first_child(shape, "txBody")) {
            Text body_text;
            if (!shape_text(shape, body_text, error)) return false;
            if (!body_text.empty() || attr_equals(first_child(nonvisual, "cNvSpPr"), "txBox", "1"))
                object.kind = Kind::Text;
        }
        if (object.kind == Kind::Line || object.kind == Kind::Arrow) {
            xmlNode *tail = first_child(first_child(properties, "ln"), "tailEnd");
            if (tail && !attr_equals(tail, "type", "none")) object.kind = Kind::Arrow;
        }
        if (!shape_text(shape, object.text, error)) return false;
        read_shape_style(shape, object);
    }
    bool has_geometry = first_child(properties, "xfrm") != nullptr;
    bool line_geometry = object.kind == Kind::Line || object.kind == Kind::Arrow;
    if (has_geometry && !geometry(properties, deck.width, deck.height, object.rect, error, name.c_str(), line_geometry)) return false;

    if (!has_geometry) {
        Text placeholder;
        if (!shape_placeholder(shape, placeholder)) return fail(error, "PPTX shape has no position", name.c_str());
        if (placeholder == "title" || placeholder == "ctrTitle")
            object.rect = {64, 32, deck.width - 128, 88};
        else if (placeholder == "body" || placeholder == "obj")
            object.rect = {80, 150, deck.width - 160, deck.height - 200};
        else return true;
    }
    if (!slide.objects.push(static_cast<Object &&>(object))) return fail(error, "Not enough memory to import PPTX objects");
    if (!object_ids.push(OfficeObjectId{office_id, slide.objects[slide.objects.size() - 1].id}))
        return fail(error, "Not enough memory to import PPTX animation references");
    return true;
}

xmlNode *matching_placeholder(xmlNode *root, xmlNode *shape, bool by_type) {
    xmlNode *placeholder = first_child(first_child(first_child(shape, "nvSpPr"), "nvPr"), "ph");
    if (!placeholder) return nullptr;
    Text type, index;
    if (!attr(placeholder, "type", type)) type.set("obj");
    const bool has_index = attr(placeholder, "idx", index);
    xmlNode *tree = first_descendant(root, "spTree");
    xmlNode *match = nullptr;
    size_t matches = 0;
    for (xmlNode *candidate = tree ? tree->children : nullptr; candidate; candidate = candidate->next) {
        xmlNode *candidate_placeholder = first_child(first_child(first_child(candidate, "nvSpPr"), "nvPr"), "ph");
        if (!candidate_placeholder) continue;
        Text candidate_type, candidate_index;
        if (!attr(candidate_placeholder, "type", candidate_type)) candidate_type.set("obj");
        const bool candidate_has_index = attr(candidate_placeholder, "idx", candidate_index);
        const bool title = (type == "title" || type == "ctrTitle") &&
                           (candidate_type == "title" || candidate_type == "ctrTitle");
        bool matches_placeholder;
        if (by_type) matches_placeholder = type == candidate_type || title ||
                                          (type == "obj" && candidate_type == "body");
        else if (type == "title" || type == "ctrTitle") matches_placeholder = title;
        else if (has_index) matches_placeholder = candidate_has_index && index == candidate_index;
        else matches_placeholder = !candidate_has_index && type == candidate_type;
        if (matches_placeholder) { match = candidate; ++matches; }
    }
    return matches == 1 ? match : nullptr;
}

void inherit_shape_properties(xmlNode *shape, xmlNode *source) {
    xmlNode *source_properties = first_child(source, "spPr");
    xmlNode *properties = first_child(shape, "spPr");
    if (!properties || !source_properties) return;
    const char *names[] = {"xfrm", "solidFill", "ln"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        xmlNode *property = first_child(source_properties, names[i]);
        if (property && !first_child(properties, names[i])) xmlAddChild(properties, xmlCopyNode(property, 1));
    }
}

void inherit_placeholder(xmlNode *shape, xmlNode *layout, xmlNode *master) {
    xmlNode *layout_shape = matching_placeholder(layout, shape, false);
    xmlNode *master_shape = matching_placeholder(master, layout_shape ? layout_shape : shape, true);
    inherit_shape_properties(shape, layout_shape);
    inherit_shape_properties(shape, master_shape);
    xmlNode *body = first_child(shape, "txBody");
    if (!body) return;
    Text type;
    shape_placeholder(layout_shape ? layout_shape : shape, type);
    const char *style_name = type == "title" || type == "ctrTitle" ? "titleStyle" :
                             type == "body" || type == "obj" ? "bodyStyle" : "otherStyle";
    xmlNode *style = first_child(first_child(master, "txStyles"), style_name);
    xmlNode *defaults = first_child(first_child(style, "lvl1pPr"), "defRPr");
    if (!defaults) return;
    for (xmlNode *paragraph = body->children; paragraph; paragraph = paragraph->next) {
        if (!element(paragraph, "p")) continue;
        for (xmlNode *run = paragraph->children; run; run = run->next) {
            if (!element(run, "r") && !element(run, "fld")) continue;
            xmlNode *properties = first_child(run, "rPr");
            if (!properties) {
                properties = xmlCopyNode(defaults, 1);
                xmlNodeSetName(properties, BAD_CAST "rPr");
                if (run->children) xmlAddPrevSibling(run->children, properties);
                else xmlAddChild(run, properties);
            } else {
                for (xmlAttr *property = defaults->properties; property; property = property->next) {
                    if (xmlHasProp(properties, property->name)) continue;
                    xmlChar *value = xmlGetProp(defaults, property->name);
                    if (value) { xmlSetProp(properties, property->name, value); xmlFree(value); }
                }
                for (xmlNode *property = defaults->children; property; property = property->next)
                    if (property->type == XML_ELEMENT_NODE && !first_child(properties, reinterpret_cast<const char *>(property->name)))
                        xmlAddChild(properties, xmlCopyNode(property, 1));
            }
        }
    }
}

bool parse_shape_tree(xmlNode *root, const Array<Relationship> &relations, const Package &package,
                      Deck &deck, Slide &slide, uint32_t &next_id,
                      Array<OfficeObjectId> &object_ids, Text &error,
                      xmlNode *layout = nullptr, xmlNode *master = nullptr) {
    xmlNode *tree = first_descendant(root, "spTree");
    if (!tree) return fail(error, "PPTX slide or master has no shape tree");
    for (xmlNode *node = tree->children; node; node = node->next) {
        if (slide.is_master && first_child(first_child(first_child(node, "nvSpPr"), "nvPr"), "ph")) continue;
        bool picture = element(node, "pic");
        if (element(node, "grpSp") || element(node, "graphicFrame") || element(node, "AlternateContent"))
            return fail(error, "PPTX contains a group, table, chart or embedded object outside the supported model");
        if (!picture && !element(node, "sp") && !element(node, "cxnSp")) continue;
        if (!picture && (first_child(node, "effectLst") || first_child(first_child(node, "spPr"), "effectLst")))
            return fail(error, "PPTX shape effects are outside the supported model");
        if (!picture && layout) inherit_placeholder(node, layout, master);
        if (!parse_shape(node, picture, relations, package, deck, slide, next_id, object_ids, error))
            return false;
        if (slide.objects.size() > MaxObjectsPerSlide) return fail(error, "PPTX slide contains too many objects");
    }
    return true;
}

xmlNode *find_placeholder_body(xmlNode *tree) {
    for (xmlNode *shape = tree ? tree->children : nullptr; shape; shape = shape->next) {
        if (!element(shape, "sp") || !placeholder_shape(shape, "body")) continue;
        xmlNode *body = first_child(shape, "txBody");
        if (body) return body;
    }
    return nullptr;
}

bool parse_notes(const Package &package, const char *slide_part, const Array<Relationship> &slide_relations,
                 Slide &slide, Text &error) {
    const Relationship *notes_relation = relationship_by_type(slide_relations, "/notesSlide");
    if (!notes_relation) return true;
    if (notes_relation->external) return fail(error, "PPTX notes relationship cannot be external");
    XmlDocument notes;
    if (!parse_xml_part(package, notes_relation->target.c_str(), notes, error)) return false;
    Array<Relationship> notes_relations;
    if (!load_relationships(package, notes_relation->target.c_str(), notes_relations, error)) return false;
    const Relationship *back_to_slide = relationship_by_type(notes_relations, "/slide");
    if (!back_to_slide || back_to_slide->external || !(back_to_slide->target == slide_part))
        return fail(error, "PPTX notes slide does not link back to its slide");
    xmlNode *body = find_placeholder_body(first_descendant(xmlDocGetRootElement(notes.value), "spTree"));
    if (!body) return true;
    if (!text_body(body, slide.notes, MaxNotesBytes)) return fail(error, "PPTX notes exceed the supported limit");
    return true;
}

bool parse_transition(xmlDocPtr slide_xml, Slide &slide, Text &error) {
    xmlNode *transition = first_child(xmlDocGetRootElement(slide_xml), "transition");
    if (!transition) return true;
    uint64_t advance = 0;
    if (parse_unsigned(transition, "advTm", UINT32_MAX, advance)) {
        uint64_t seconds = (advance + 500) / 1000;
        if (seconds > MaxSlideAdvanceSeconds) return fail(error, "PPTX slide timing exceeds the supported limit");
        slide.advance_seconds = static_cast<uint16_t>(seconds);
    }
    for (xmlNode *child = transition->children; child; child = child->next) {
        if (element(child, "push")) slide.transition = SlideTransition::Push;
        else if (element(child, "wipe") || element(child, "fade") || element(child, "cover") || element(child, "uncover"))
            slide.transition = SlideTransition::Wipe;
    }
    return true;
}

bool parse_animation_tree(xmlNode *node, Slide &slide, const Array<OfficeObjectId> &object_ids,
                          size_t &order, Text &error) {
    for (xmlNode *at = node; at; at = at->next) {
        if (!element(at, "animEffect")) {
            if (!parse_animation_tree(at->children, slide, object_ids, order, error)) return false;
            continue;
        }
        Text filter;
        if (!attr(at, "filter", filter) || !attr_equals(at, "transition", "in"))
            return fail(error, "PPTX animation is outside the supported entry effects");
        ObjectAnimation animation;
        if (filter == "fade") animation = ObjectAnimation::Appear;
        else if (filter == "fly(fromLeft)" || filter == "fly(fromRight)" ||
                 filter == "fly(fromTop)" || filter == "fly(fromBottom)") animation = ObjectAnimation::FlyIn;
        else return fail(error, "PPTX animation effect is not supported", filter.c_str());
        xmlNode *target = first_descendant(at->children, "spTgt");
        uint64_t office_id = 0;
        if (!target || !parse_unsigned(target, "spid", UINT32_MAX, office_id))
            return fail(error, "PPTX animation has no valid shape target");
        Object *object = nullptr;
        for (size_t i = 0; i < object_ids.size(); ++i) {
            if (object_ids[i].office_id != office_id) continue;
            for (size_t j = 0; j < slide.objects.size(); ++j)
                if (slide.objects[j].id == object_ids[i].relief_id) object = &slide.objects[j];
            break;
        }
        if (!object || object->animation != ObjectAnimation::Disabled)
            return fail(error, "PPTX animation target is missing or has multiple effects");
        uint64_t duration = DefaultAnimationDuration, delay = 0;
        xmlNode *effect_timing = first_descendant(at->children, "cTn");
        Text raw_duration;
        if (effect_timing && attr(effect_timing, "dur", raw_duration) &&
            (!parse_unsigned(effect_timing, "dur", MaxAnimationTime, duration) || !duration))
            return fail(error, "PPTX animation duration exceeds the supported limit");
        xmlNode *parent_timing = at->parent;
        while (parent_timing && !(element(parent_timing, "cTn") && xmlHasProp(parent_timing, BAD_CAST "nodeType")))
            parent_timing = parent_timing->parent;
        xmlNode *condition = first_child(first_child(parent_timing, "stCondLst"), "cond");
        Text raw_delay;
        if (condition && attr(condition, "delay", raw_delay) && !(raw_delay == "indefinite") &&
            !parse_unsigned(condition, "delay", MaxAnimationTime, delay))
            return fail(error, "PPTX animation delay exceeds the supported limit");
        if (order >= MaxObjectsPerSlide) return fail(error, "PPTX contains too many animation effects");
        object->animation = animation;
        object->timing.order = static_cast<uint16_t>(++order);
        object->timing.delay_ms = static_cast<uint16_t>(delay);
        object->timing.duration_ms = static_cast<uint16_t>(duration);
        if (attr_equals(parent_timing, "nodeType", "withEffect")) object->timing.trigger = AnimationTrigger::WithPrevious;
        else if (attr_equals(parent_timing, "nodeType", "afterEffect")) object->timing.trigger = AnimationTrigger::AfterPrevious;
        else object->timing.trigger = AnimationTrigger::OnClick;
    }
    return true;
}

bool parse_animations(xmlDocPtr slide_xml, Slide &slide, const Array<OfficeObjectId> &object_ids, Text &error) {
    xmlNode *timing = first_child(xmlDocGetRootElement(slide_xml), "timing");
    size_t order = 0;
    return !timing || parse_animation_tree(timing->children, slide, object_ids, order, error);
}

bool parse_slide_background(xmlNode *root, Slide &slide) {
    xmlNode *background = first_child(first_child(root, "cSld"), "bg");
    if (!background) return true;
    uint32_t rgb;
    if (parse_rgb_node(background, rgb)) slide.background = rgb;
    return true;
}

bool append_package_part(Package &package, const char *name, XmlDocument &document, Text &error) {
    Bytes bytes;
    char detail[192] = {};
    if (!serialize_xml(document.value, bytes, detail, sizeof(detail))) return fail(error, "Could not serialize PPTX XML", detail);
    if (!package.add(name, bytes.data, bytes.size, detail, sizeof(detail))) return fail(error, "Could not add PPTX part", detail);
    return true;
}

xmlNode *add_node(xmlNode *parent, const char *name, xmlNsPtr ns) {
    return xmlNewChild(parent, ns, BAD_CAST name, nullptr);
}

xmlNode *add_text_node(xmlNode *parent, const char *name, xmlNsPtr ns, const char *text) {
    xmlNode *node = xmlNewChild(parent, ns, BAD_CAST name, nullptr);
    if (node && text) xmlAddChild(node, xmlNewText(BAD_CAST text));
    return node;
}

void set_prop(xmlNode *node, const char *name, const char *value) {
    if (node && value) xmlSetProp(node, BAD_CAST name, BAD_CAST value);
}

void set_number(xmlNode *node, const char *name, uint64_t value) {
    char text[32];
    snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(value));
    set_prop(node, name, text);
}

void set_rel_id(xmlNode *node, xmlNsPtr rel_ns, const char *value) {
    if (node && rel_ns) xmlSetNsProp(node, rel_ns, BAD_CAST "id", BAD_CAST value);
}

void color_element(xmlNode *parent, xmlNsPtr drawing_ns, const char *wrapper, uint32_t color) {
    xmlNode *fill = add_node(parent, wrapper, drawing_ns);
    xmlNode *rgb = add_node(fill, "srgbClr", drawing_ns);
    char text[7];
    snprintf(text, sizeof(text), "%06X", color & 0xffffff);
    set_prop(rgb, "val", text);
}

xmlDocPtr make_document(const char *root_name, const char *root_namespace,
                        xmlNode *&root, xmlNsPtr &main_ns, xmlNsPtr &rel_ns, xmlNsPtr &drawing_ns) {
    xmlDocPtr doc = xmlNewDoc(BAD_CAST "1.0");
    if (!doc) return nullptr;
    root = xmlNewNode(nullptr, BAD_CAST root_name);
    if (!root) { xmlFreeDoc(doc); return nullptr; }
    xmlDocSetRootElement(doc, root);
    main_ns = xmlNewNs(root, BAD_CAST root_namespace, nullptr);
    if (!main_ns) { xmlFreeDoc(doc); return nullptr; }
    xmlSetNs(root, main_ns);
    rel_ns = xmlNewNs(root, BAD_CAST NsRelationships, BAD_CAST "r");
    drawing_ns = xmlNewNs(root, BAD_CAST NsDrawing, BAD_CAST "a");
    if (!rel_ns || !drawing_ns) { xmlFreeDoc(doc); return nullptr; }
    return doc;
}

bool add_relationships(Package &package, const char *source, const char *const *ids,
                       const char *const *types, const char *const *targets, size_t count, Text &error) {
    char part_name[2048];
    if (!source || !*source) snprintf(part_name, sizeof(part_name), "_rels/.rels");
    else if (!relationship_part_name(source, part_name, sizeof(part_name))) return fail(error, "Could not create PPTX relationship name");
    xmlNode *root = nullptr;
    xmlNsPtr ns = nullptr, rel = nullptr, drawing = nullptr;
    XmlDocument doc;
    doc.value = make_document("Relationships", NsPackageRelationships, root, ns, rel, drawing);
    if (!doc.value) return fail(error, "Not enough memory to create PPTX relationships");
    for (size_t i = 0; i < count; ++i) {
        xmlNode *relationship = add_node(root, "Relationship", ns);
        set_prop(relationship, "Id", ids[i]);
        set_prop(relationship, "Type", types[i]);
        set_prop(relationship, "Target", targets[i]);
    }
    return append_package_part(package, part_name, doc, error);
}

bool add_content_types(Package &package, size_t slides, bool has_notes, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr ns = nullptr, rel = nullptr, drawing = nullptr;
    XmlDocument doc;
    doc.value = make_document("Types", NsContentTypes, root, ns, rel, drawing);
    if (!doc.value) return fail(error, "Not enough memory to create PPTX content types");
    xmlNode *default_xml = add_node(root, "Default", ns);
    set_prop(default_xml, "Extension", "xml"); set_prop(default_xml, "ContentType", "application/xml");
    xmlNode *default_rels = add_node(root, "Default", ns);
    set_prop(default_rels, "Extension", "rels");
    set_prop(default_rels, "ContentType", "application/vnd.openxmlformats-package.relationships+xml");
    xmlNode *default_png = add_node(root, "Default", ns);
    set_prop(default_png, "Extension", "png"); set_prop(default_png, "ContentType", "image/png");
    const char *overrides[][2] = {
        {"/ppt/presentation.xml", "application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml"},
        {"/ppt/presProps.xml", "application/vnd.openxmlformats-officedocument.presentationml.presProps+xml"},
        {"/ppt/slideMasters/slideMaster1.xml", "application/vnd.openxmlformats-officedocument.presentationml.slideMaster+xml"},
        {"/ppt/slideLayouts/slideLayout1.xml", "application/vnd.openxmlformats-officedocument.presentationml.slideLayout+xml"},
        {"/ppt/theme/theme1.xml", "application/vnd.openxmlformats-officedocument.theme+xml"},
        {"/docProps/core.xml", "application/vnd.openxmlformats-package.core-properties+xml"},
        {"/ppt/notesMasters/notesMaster1.xml", "application/vnd.openxmlformats-officedocument.presentationml.notesMaster+xml"}
    };
    for (size_t i = 0; i < sizeof(overrides) / sizeof(overrides[0]); ++i) {
        if (i == 6 && !has_notes) continue;
        xmlNode *override = add_node(root, "Override", ns);
        set_prop(override, "PartName", overrides[i][0]); set_prop(override, "ContentType", overrides[i][1]);
    }
    for (size_t i = 0; i < slides; ++i) {
        char name[80];
        snprintf(name, sizeof(name), "/ppt/slides/slide%zu.xml", i + 1);
        xmlNode *override = add_node(root, "Override", ns);
        set_prop(override, "PartName", name);
        set_prop(override, "ContentType", "application/vnd.openxmlformats-officedocument.presentationml.slide+xml");
        if (has_notes) {
            snprintf(name, sizeof(name), "/ppt/notesSlides/notesSlide%zu.xml", i + 1);
            override = add_node(root, "Override", ns);
            set_prop(override, "PartName", name);
            set_prop(override, "ContentType", "application/vnd.openxmlformats-officedocument.presentationml.notesSlide+xml");
        }
    }
    return append_package_part(package, "[Content_Types].xml", doc, error);
}

bool add_core_properties(Package &package, const Deck &deck, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr ns = nullptr, rel = nullptr, drawing = nullptr;
    XmlDocument doc;
    doc.value = make_document("coreProperties", NsCoreProperties, root, ns, rel, drawing);
    if (!doc.value) return fail(error, "Not enough memory to create PPTX metadata");
    xmlNsPtr dc = xmlNewNs(root, BAD_CAST NsDc, BAD_CAST "dc");
    xmlNsPtr terms = xmlNewNs(root, BAD_CAST NsDcterms, BAD_CAST "dcterms");
    if (!dc || !terms) return fail(error, "Not enough memory to create PPTX metadata");
    xmlNode *title = add_text_node(root, "title", dc, deck.title.c_str());
    xmlNode *creator = add_text_node(root, "creator", dc, deck.author.c_str());
    (void)title; (void)creator;
    return append_package_part(package, "docProps/core.xml", doc, error);
}

bool add_theme(Package &package, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr ns = nullptr, rel = nullptr, a = nullptr;
    XmlDocument doc;
    doc.value = make_document("theme", NsDrawing, root, ns, rel, a);
    if (!doc.value) return fail(error, "Not enough memory to create PPTX theme");
    set_prop(root, "name", "ReliefOS Theme");
    xmlNode *colors = add_node(root, "themeElements", ns);
    xmlNode *scheme = add_node(colors, "clrScheme", ns);
    set_prop(scheme, "name", "ReliefOS");
    const char *color_names[] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
    const char *color_values[] = {"000000", "FFFFFF", "1F497D", "EEECE1", "4F81BD", "C0504D", "9BBB59", "8064A2", "4BACC6", "F79646", "0000FF", "800080"};
    for (size_t i = 0; i < sizeof(color_names) / sizeof(color_names[0]); ++i) {
        xmlNode *entry = add_node(scheme, color_names[i], ns);
        xmlNode *rgb = add_node(entry, "srgbClr", ns); set_prop(rgb, "val", color_values[i]);
    }
    xmlNode *fonts = add_node(colors, "fontScheme", ns); set_prop(fonts, "name", "ReliefOS");
    xmlNode *major = add_node(fonts, "majorFont", ns);
    xmlNode *major_latin = add_node(major, "latin", ns); set_prop(major_latin, "typeface", "Arial");
    xmlNode *major_ea = add_node(major, "ea", ns); set_prop(major_ea, "typeface", "SimSun");
    xmlNode *major_cs = add_node(major, "cs", ns); set_prop(major_cs, "typeface", "Arial");
    xmlNode *minor = add_node(fonts, "minorFont", ns);
    xmlNode *minor_latin = add_node(minor, "latin", ns); set_prop(minor_latin, "typeface", "Arial");
    xmlNode *minor_ea = add_node(minor, "ea", ns); set_prop(minor_ea, "typeface", "SimSun");
    xmlNode *minor_cs = add_node(minor, "cs", ns); set_prop(minor_cs, "typeface", "Arial");
    xmlNode *format = add_node(colors, "fmtScheme", ns); set_prop(format, "name", "ReliefOS");
    xmlNode *fills = add_node(format, "fillStyleLst", ns);
    for (unsigned i = 0; i < 3; ++i) {
        xmlNode *solid = add_node(fills, "solidFill", ns);
        xmlNode *scheme_color = add_node(solid, "schemeClr", ns); set_prop(scheme_color, "val", "accent1");
    }
    xmlNode *lines = add_node(format, "lnStyleLst", ns);
    for (unsigned i = 0; i < 3; ++i) {
        xmlNode *line = add_node(lines, "ln", ns); set_number(line, "w", 6350);
        xmlNode *solid = add_node(line, "solidFill", ns); xmlNode *scheme_color = add_node(solid, "schemeClr", ns); set_prop(scheme_color, "val", "accent1");
        xmlNode *dash = add_node(line, "prstDash", ns); set_prop(dash, "val", "solid");
    }
    const char *effect_lists[] = {"effectStyleLst", "bgFillStyleLst"};
    for (size_t i = 0; i < 2; ++i) {
        xmlNode *list = add_node(format, effect_lists[i], ns);
        xmlNode *entry = add_node(list, i ? "solidFill" : "effectStyle", ns);
        if (i) { xmlNode *scheme_color = add_node(entry, "schemeClr", ns); set_prop(scheme_color, "val", "lt1"); }
        else add_node(entry, "effectLst", ns);
        if (i) {
            xmlNode *second = add_node(list, "solidFill", ns); xmlNode *scheme_color = add_node(second, "schemeClr", ns); set_prop(scheme_color, "val", "lt1");
            xmlNode *third = add_node(list, "solidFill", ns); scheme_color = add_node(third, "schemeClr", ns); set_prop(scheme_color, "val", "lt1");
        } else {
            for (unsigned j = 0; j < 2; ++j) { entry = add_node(list, "effectStyle", ns); add_node(entry, "effectLst", ns); }
        }
    }
    return append_package_part(package, "ppt/theme/theme1.xml", doc, error);
}

void add_group_tree(xmlNode *tree, xmlNsPtr p, xmlNsPtr a) {
    xmlNode *nv = add_node(tree, "nvGrpSpPr", p);
    xmlNode *c_nv = add_node(nv, "cNvPr", p); set_prop(c_nv, "id", "1"); set_prop(c_nv, "name", "");
    add_node(nv, "cNvGrpSpPr", p); add_node(nv, "nvPr", p);
    xmlNode *group = add_node(tree, "grpSpPr", p);
    xmlNode *transform = add_node(group, "xfrm", a);
    xmlNode *off = add_node(transform, "off", a); set_prop(off, "x", "0"); set_prop(off, "y", "0");
    xmlNode *ext = add_node(transform, "ext", a); set_prop(ext, "cx", "0"); set_prop(ext, "cy", "0");
    xmlNode *child_off = add_node(transform, "chOff", a); set_prop(child_off, "x", "0"); set_prop(child_off, "y", "0");
    xmlNode *child_ext = add_node(transform, "chExt", a); set_prop(child_ext, "cx", "0"); set_prop(child_ext, "cy", "0");
}

xmlNode *add_transform(xmlNode *parent, xmlNsPtr a, const Rect &rect) {
    xmlNode *transform = add_node(parent, "xfrm", a);
    xmlNode *offset = add_node(transform, "off", a);
    set_number(offset, "x", static_cast<uint64_t>(llround(rect.x * EmuPerPixel)));
    set_number(offset, "y", static_cast<uint64_t>(llround(rect.y * EmuPerPixel)));
    xmlNode *extent = add_node(transform, "ext", a);
    set_number(extent, "cx", static_cast<uint64_t>(llround(rect.w * EmuPerPixel)));
    set_number(extent, "cy", static_cast<uint64_t>(llround(rect.h * EmuPerPixel)));
    return transform;
}

void add_shape_properties(xmlNode *parent, xmlNsPtr p, xmlNsPtr a, const Object &object) {
    xmlNode *properties = add_node(parent, "spPr", p);
    add_transform(properties, a, object.rect);
    if (object.kind == Kind::Line || object.kind == Kind::Arrow) {
        xmlNode *geometry = add_node(properties, "custGeom", a);
        add_node(geometry, "avLst", a); add_node(geometry, "gdLst", a);
        add_node(geometry, "ahLst", a); add_node(geometry, "cxnLst", a);
        xmlNode *bounds = add_node(geometry, "rect", a);
        set_prop(bounds, "l", "0"); set_prop(bounds, "t", "0");
        set_prop(bounds, "r", "r"); set_prop(bounds, "b", "b");
        xmlNode *paths = add_node(geometry, "pathLst", a);
        xmlNode *path = add_node(paths, "path", a);
        set_prop(path, "w", "100000"); set_prop(path, "h", "100000"); set_prop(path, "fill", "none");
        xmlNode *move = add_node(path, "moveTo", a);
        xmlNode *point = add_node(move, "pt", a); set_prop(point, "x", "0"); set_prop(point, "y", "50000");
        xmlNode *line = add_node(path, "lnTo", a);
        point = add_node(line, "pt", a); set_prop(point, "x", "100000"); set_prop(point, "y", "50000");
    } else {
        xmlNode *geometry = add_node(properties, "prstGeom", a);
        set_prop(geometry, "prst", object.kind == Kind::Ellipse ? "ellipse" : "rect");
        add_node(geometry, "avLst", a);
    }
    if (object.style.filled && object.kind != Kind::Line && object.kind != Kind::Arrow)
        color_element(properties, a, "solidFill", object.style.fill);
    else add_node(properties, "noFill", a);
    if (object.style.outlined && object.style.line_width > 0) {
        xmlNode *line = add_node(properties, "ln", a);
        set_number(line, "w", static_cast<uint64_t>(llround(object.style.line_width * EmuPerPixel)));
        color_element(line, a, "solidFill", object.style.stroke);
        xmlNode *dash = add_node(line, "prstDash", a); set_prop(dash, "val", "solid");
        if (object.kind == Kind::Arrow) {
            xmlNode *head = add_node(line, "headEnd", a); set_prop(head, "type", "none");
            xmlNode *tail = add_node(line, "tailEnd", a); set_prop(tail, "type", "triangle");
        }
    } else {
        xmlNode *line = add_node(properties, "ln", a);
        add_node(line, "noFill", a);
    }
}

void append_run(xmlNode *paragraph, xmlNsPtr a, const Object &object, const char *text, size_t length) {
    xmlNode *run = add_node(paragraph, "r", a);
    xmlNode *properties = add_node(run, "rPr", a);
    set_prop(properties, "lang", "en-US");
    set_number(properties, "sz", static_cast<uint64_t>(llround(object.style.font_size * 75.0)));
    if (object.style.bold) set_prop(properties, "b", "1");
    if (object.style.italic) set_prop(properties, "i", "1");
    if (object.style.underline) set_prop(properties, "u", "sng");
    color_element(properties, a, "solidFill", object.style.text);
    xmlNode *latin = add_node(properties, "latin", a);
    set_prop(latin, "typeface", object.style.family == 2 ? "Liberation Mono" : object.style.family == 0 ? "SimSun" : "Arial");
    xmlNode *east_asia = add_node(properties, "ea", a); set_prop(east_asia, "typeface", "SimSun");
    xmlNode *text_node = add_text_node(run, "t", a, "");
    xmlAddChild(text_node, xmlNewTextLen(BAD_CAST text, static_cast<int>(length)));
    if (length && (text[0] == ' ' || text[length - 1] == ' '))
        xmlSetNsProp(text_node, xmlSearchNsByHref(text_node->doc, text_node, BAD_CAST "http://www.w3.org/XML/1998/namespace"), BAD_CAST "space", BAD_CAST "preserve");
}

bool append_text_body(xmlNode *shape, xmlNsPtr p, xmlNsPtr a, const Object &object) {
    xmlNode *body = add_node(shape, "txBody", p);
    xmlNode *body_properties = add_node(body, "bodyPr", a); set_prop(body_properties, "wrap", "square");
    add_node(body, "lstStyle", a);
    size_t start = 0;
    do {
        size_t end = start;
        while (end < object.text.size() && object.text.c_str()[end] != '\n') ++end;
        xmlNode *paragraph = add_node(body, "p", a);
        xmlNode *paragraph_properties = add_node(paragraph, "pPr", a);
        set_prop(paragraph_properties, "algn", object.style.alignment == Alignment::Center ? "ctr" : object.style.alignment == Alignment::Right ? "r" : "l");
        if (object.style.bullets) {
            xmlNode *bullet = add_node(paragraph_properties, "buChar", a); set_prop(bullet, "char", "•");
        }
        if (end > start) append_run(paragraph, a, object, object.text.c_str() + start, end - start);
        xmlNode *end_properties = add_node(paragraph, "endParaRPr", a);
        set_number(end_properties, "sz", static_cast<uint64_t>(llround(object.style.font_size * 75.0)));
        if (end == object.text.size()) break;
        start = end + 1;
    } while (start <= object.text.size());
    return true;
}

bool encode_png(const Asset &asset, Bytes &png, Text &error) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = asset.width; image.height = asset.height; image.format = PNG_FORMAT_RGBA;
    png_alloc_size_t size = 0;
    if (!png_image_write_to_memory(&image, nullptr, &size, 0, asset.rgba.c_str(), 0, nullptr) || !size || size > MaxAssetBytes)
        return fail(error, "Could not encode PPTX image");
    unsigned char *buffer = static_cast<unsigned char *>(malloc(size));
    if (!buffer) return fail(error, "Not enough memory to encode PPTX image");
    png_alloc_size_t output_size = size;
    bool ok = png_image_write_to_memory(&image, buffer, &output_size, 0, asset.rgba.c_str(), 0, nullptr) && output_size <= size;
    if (ok) ok = png.append(buffer, output_size);
    free(buffer);
    png_image_free(&image);
    return ok || fail(error, "Could not encode PPTX image");
}

bool append_object(xmlNode *tree, xmlNsPtr p, xmlNsPtr a, xmlNsPtr r, const Object &object,
                   uint32_t shape_id) {
    char name[64], rid[32];
    snprintf(name, sizeof(name), "ReliefOS Object %u", shape_id);
    if (object.kind == Kind::Image) {
        xmlNode *picture = add_node(tree, "pic", p);
        xmlNode *nonvisual = add_node(picture, "nvPicPr", p);
        xmlNode *properties = add_node(nonvisual, "cNvPr", p); set_number(properties, "id", shape_id); set_prop(properties, "name", name);
        xmlNode *picture_properties = add_node(nonvisual, "cNvPicPr", p); add_node(picture_properties, "picLocks", a);
        add_node(nonvisual, "nvPr", p);
        snprintf(rid, sizeof(rid), "rId%zu", size_t(object.asset) + 3);
        xmlNode *fill = add_node(picture, "blipFill", p);
        xmlNode *blip = add_node(fill, "blip", a);
        xmlSetNsProp(blip, r, BAD_CAST "embed", BAD_CAST rid);
        xmlNode *stretch = add_node(fill, "stretch", a); add_node(stretch, "fillRect", a);
        xmlNode *shape_properties = add_node(picture, "spPr", p);
        add_transform(shape_properties, a, object.rect);
        xmlNode *geometry = add_node(shape_properties, "prstGeom", a); set_prop(geometry, "prst", "rect"); add_node(geometry, "avLst", a);
        return true;
    }
    if (object.kind == Kind::Line || object.kind == Kind::Arrow) {
        xmlNode *connector = add_node(tree, "cxnSp", p);
        xmlNode *nonvisual = add_node(connector, "nvCxnSpPr", p);
        xmlNode *properties = add_node(nonvisual, "cNvPr", p); set_number(properties, "id", shape_id); set_prop(properties, "name", name);
        add_node(nonvisual, "cNvCxnSpPr", p); add_node(nonvisual, "nvPr", p);
        add_shape_properties(connector, p, a, object);
        return true;
    }
    xmlNode *shape = add_node(tree, "sp", p);
    xmlNode *nonvisual = add_node(shape, "nvSpPr", p);
    xmlNode *properties = add_node(nonvisual, "cNvPr", p); set_number(properties, "id", shape_id); set_prop(properties, "name", name);
    xmlNode *shape_properties = add_node(nonvisual, "cNvSpPr", p);
    if (object.kind == Kind::Text) set_prop(shape_properties, "txBox", "1");
    add_node(nonvisual, "nvPr", p);
    add_shape_properties(shape, p, a, object);
    if (object.kind == Kind::Text) append_text_body(shape, p, a, object);
    return true;
}

void add_color_map(xmlNode *root, xmlNsPtr p) {
    xmlNode *map = add_node(root, "clrMap", p);
    const char *names[] = {"bg1", "tx1", "bg2", "tx2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
    const char *values[] = {"lt1", "dk1", "lt2", "dk2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) set_prop(map, names[i], values[i]);
}

void add_background(xmlNode *common, xmlNsPtr p, xmlNsPtr a, uint32_t color) {
    xmlNode *background = add_node(common, "bg", p);
    xmlNode *properties = add_node(background, "bgPr", p);
    color_element(properties, a, "solidFill", color);
    add_node(properties, "effectLst", a);
}

bool add_media(Package &package, const Deck &deck, Text &error) {
    for (size_t i = 0; i < deck.assets.size(); ++i) {
        Bytes png;
        if (!encode_png(deck.assets[i], png, error)) return false;
        char name[80], detail[192] = {};
        snprintf(name, sizeof(name), "ppt/media/image%zu.png", i + 1);
        if (!package.add(name, png.data, png.size, detail, sizeof(detail)))
            return fail(error, "Could not add PPTX image", detail);
    }
    return true;
}

bool add_page_relationships(Package &package, const char *source, bool master, size_t slide_number,
                            size_t assets, bool notes, Text &error) {
    char ids[MaxAssets + 2][32];
    char targets[MaxAssets + 2][96];
    const char *id_values[MaxAssets + 2], *target_values[MaxAssets + 2], *types[MaxAssets + 2];
    size_t count = 0;
    for (size_t i = 0; i < 2; ++i) {
        if (i == 1 && !master && !notes) continue;
        snprintf(ids[count], sizeof(ids[count]), "rId%zu", i + 1);
        if (i == 0) {
            snprintf(targets[count], sizeof(targets[count]), "../slideLayouts/slideLayout1.xml");
            types[count] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideLayout";
        } else if (master) {
            snprintf(targets[count], sizeof(targets[count]), "../theme/theme1.xml");
            types[count] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme";
        } else {
            snprintf(targets[count], sizeof(targets[count]), "../notesSlides/notesSlide%zu.xml", slide_number);
            types[count] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/notesSlide";
        }
        id_values[count] = ids[count]; target_values[count] = targets[count]; ++count;
    }
    for (size_t i = 0; i < assets; ++i) {
        snprintf(ids[count], sizeof(ids[count]), "rId%zu", i + 3);
        snprintf(targets[count], sizeof(targets[count]), "../media/image%zu.png", i + 1);
        id_values[count] = ids[count]; target_values[count] = targets[count];
        types[count] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/image";
        ++count;
    }
    return add_relationships(package, source, id_values, types, target_values, count, error);
}

bool add_master_and_layout(Package &package, const Deck &deck, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr p = nullptr, r = nullptr, a = nullptr;
    XmlDocument document;
    document.value = make_document("sldMaster", NsPresentation, root, p, r, a);
    if (!document.value) return fail(error, "Not enough memory to create PPTX master");
    xmlNode *common = add_node(root, "cSld", p);
    const Slide *master = deck.master_slide();
    set_prop(common, "name", master ? "ReliefOS Master" : "ReliefOS Empty Master");
    if (master) add_background(common, p, a, master->background);
    xmlNode *tree = add_node(common, "spTree", p);
    add_group_tree(tree, p, a);
    for (size_t i = 0; master && i < master->objects.size(); ++i)
        append_object(tree, p, a, r, master->objects[i], master->objects[i].id + 1);
    add_color_map(root, p);
    xmlNode *layouts = add_node(root, "sldLayoutIdLst", p);
    xmlNode *layout_id = add_node(layouts, "sldLayoutId", p);
    set_prop(layout_id, "id", "2147483649"); set_rel_id(layout_id, r, "rId1");
    xmlNode *styles = add_node(root, "txStyles", p);
    add_node(styles, "titleStyle", p); add_node(styles, "bodyStyle", p); add_node(styles, "otherStyle", p);
    if (!append_package_part(package, "ppt/slideMasters/slideMaster1.xml", document, error) ||
        !add_page_relationships(package, "ppt/slideMasters/slideMaster1.xml", true, 0, deck.assets.size(), false, error)) return false;

    XmlDocument layout;
    layout.value = make_document("sldLayout", NsPresentation, root, p, r, a);
    if (!layout.value) return fail(error, "Not enough memory to create PPTX layout");
    set_prop(root, "type", "blank"); set_prop(root, "preserve", "1");
    common = add_node(root, "cSld", p); set_prop(common, "name", "Blank");
    tree = add_node(common, "spTree", p); add_group_tree(tree, p, a);
    xmlNode *map = add_node(root, "clrMapOvr", p); add_node(map, "masterClrMapping", a);
    if (!append_package_part(package, "ppt/slideLayouts/slideLayout1.xml", layout, error)) return false;
    const char *ids[] = {"rId1"};
    const char *types[] = {"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster"};
    const char *targets[] = {"../slideMasters/slideMaster1.xml"};
    return add_relationships(package, "ppt/slideLayouts/slideLayout1.xml", ids, types, targets, 1, error);
}

void add_transition(xmlNode *root, xmlNsPtr p, const Slide &slide) {
    if (slide.transition == SlideTransition::Disabled && !slide.advance_seconds) return;
    xmlNode *transition = add_node(root, "transition", p);
    set_prop(transition, "advClick", "1");
    if (slide.advance_seconds) set_number(transition, "advTm", uint64_t(slide.advance_seconds) * 1000);
    if (slide.transition != SlideTransition::Disabled) {
        xmlNode *effect = add_node(transition, slide.transition == SlideTransition::Push ? "push" : "wipe", p);
        set_prop(effect, "dir", "l");
    }
}

void add_animations(xmlNode *root, xmlNsPtr p, const Slide &slide) {
    size_t indices[MaxObjectsPerSlide]{};
    size_t count = slide.animation_indices(indices);
    if (!count) return;
    xmlNode *timing = add_node(root, "timing", p);
    xmlNode *list = add_node(timing, "tnLst", p);
    xmlNode *parallel = add_node(list, "par", p);
    xmlNode *root_time = add_node(parallel, "cTn", p);
    set_prop(root_time, "id", "1"); set_prop(root_time, "dur", "indefinite");
    set_prop(root_time, "restart", "never"); set_prop(root_time, "nodeType", "tmRoot");
    xmlNode *root_children = add_node(root_time, "childTnLst", p);
    xmlNode *sequence = add_node(root_children, "seq", p);
    set_prop(sequence, "concurrent", "1"); set_prop(sequence, "nextAc", "seek");
    xmlNode *sequence_time = add_node(sequence, "cTn", p);
    set_prop(sequence_time, "id", "2"); set_prop(sequence_time, "dur", "indefinite");
    set_prop(sequence_time, "nodeType", "mainSeq");
    xmlNode *children = add_node(sequence_time, "childTnLst", p);
    for (size_t i = 0; i < count; ++i) {
        const Object &object = slide.objects[indices[i]];
        xmlNode *entry = add_node(children, "par", p);
        xmlNode *entry_time = add_node(entry, "cTn", p);
        set_number(entry_time, "id", i * 2 + 3); set_prop(entry_time, "fill", "hold");
        set_prop(entry_time, "presetID", object.animation == ObjectAnimation::Appear ? "10" : "2");
        set_prop(entry_time, "presetClass", "entr"); set_prop(entry_time, "presetSubtype", "0");
        set_prop(entry_time, "nodeType", object.timing.trigger == AnimationTrigger::WithPrevious ? "withEffect" :
                 object.timing.trigger == AnimationTrigger::AfterPrevious ? "afterEffect" : "clickEffect");
        xmlNode *conditions = add_node(entry_time, "stCondLst", p);
        xmlNode *condition = add_node(conditions, "cond", p); set_number(condition, "delay", object.timing.delay_ms);
        xmlNode *entry_children = add_node(entry_time, "childTnLst", p);
        xmlNode *effect = add_node(entry_children, "animEffect", p);
        set_prop(effect, "transition", "in");
        set_prop(effect, "filter", object.animation == ObjectAnimation::Appear ? "fade" : "fly(fromLeft)");
        xmlNode *behavior = add_node(effect, "cBhvr", p);
        xmlNode *effect_time = add_node(behavior, "cTn", p);
        set_number(effect_time, "id", i * 2 + 4); set_number(effect_time, "dur", object.timing.duration_ms);
        set_prop(effect_time, "fill", "hold");
        xmlNode *target = add_node(behavior, "tgtEl", p);
        xmlNode *shape = add_node(target, "spTgt", p); set_number(shape, "spid", object.id + 1);
    }
    xmlNode *previous = add_node(sequence, "prevCondLst", p);
    xmlNode *condition = add_node(previous, "cond", p);
    set_prop(condition, "evt", "onPrev"); set_prop(condition, "delay", "0");
    xmlNode *target = add_node(condition, "tgtEl", p); add_node(target, "sldTgt", p);
    xmlNode *next = add_node(sequence, "nextCondLst", p);
    condition = add_node(next, "cond", p); set_prop(condition, "evt", "onNext"); set_prop(condition, "delay", "0");
    target = add_node(condition, "tgtEl", p); add_node(target, "sldTgt", p);
}

bool add_notes_master(Package &package, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr p = nullptr, r = nullptr, a = nullptr;
    XmlDocument document;
    document.value = make_document("notesMaster", NsPresentation, root, p, r, a);
    if (!document.value) return fail(error, "Not enough memory to create PPTX notes master");
    xmlNode *common = add_node(root, "cSld", p);
    xmlNode *tree = add_node(common, "spTree", p); add_group_tree(tree, p, a);
    add_color_map(root, p); add_node(root, "notesStyle", p);
    if (!append_package_part(package, "ppt/notesMasters/notesMaster1.xml", document, error)) return false;
    const char *ids[] = {"rId1"};
    const char *types[] = {"http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme"};
    const char *targets[] = {"../theme/theme1.xml"};
    return add_relationships(package, "ppt/notesMasters/notesMaster1.xml", ids, types, targets, 1, error);
}

bool add_notes_slide(Package &package, const Slide &slide, size_t number, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr p = nullptr, r = nullptr, a = nullptr;
    XmlDocument document;
    document.value = make_document("notes", NsPresentation, root, p, r, a);
    if (!document.value) return fail(error, "Not enough memory to create PPTX notes");
    xmlNode *common = add_node(root, "cSld", p);
    xmlNode *tree = add_node(common, "spTree", p); add_group_tree(tree, p, a);
    xmlNode *shape = add_node(tree, "sp", p);
    xmlNode *nonvisual = add_node(shape, "nvSpPr", p);
    xmlNode *properties = add_node(nonvisual, "cNvPr", p); set_prop(properties, "id", "2"); set_prop(properties, "name", "Notes Text");
    add_node(nonvisual, "cNvSpPr", p);
    xmlNode *application = add_node(nonvisual, "nvPr", p);
    xmlNode *placeholder = add_node(application, "ph", p); set_prop(placeholder, "type", "body"); set_prop(placeholder, "idx", "1");
    add_node(shape, "spPr", p);
    Object object; object.text = slide.notes;
    append_text_body(shape, p, a, object);
    xmlNode *map = add_node(root, "clrMapOvr", p); add_node(map, "masterClrMapping", a);
    char name[96], target[96];
    snprintf(name, sizeof(name), "ppt/notesSlides/notesSlide%zu.xml", number);
    if (!append_package_part(package, name, document, error)) return false;
    snprintf(target, sizeof(target), "../slides/slide%zu.xml", number);
    const char *ids[] = {"rId1", "rId2"};
    const char *types[] = {"http://schemas.openxmlformats.org/officeDocument/2006/relationships/notesMaster",
                           "http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide"};
    const char *targets[] = {"../notesMasters/notesMaster1.xml", target};
    return add_relationships(package, name, ids, types, targets, 2, error);
}

bool add_presentation(Package &package, const Deck &deck, size_t slides, bool notes, Text &error) {
    xmlNode *root = nullptr;
    xmlNsPtr p = nullptr, r = nullptr, a = nullptr;
    XmlDocument document;
    document.value = make_document("presentation", NsPresentation, root, p, r, a);
    if (!document.value) return fail(error, "Not enough memory to create PPTX presentation");
    xmlNode *masters = add_node(root, "sldMasterIdLst", p);
    xmlNode *master = add_node(masters, "sldMasterId", p);
    set_prop(master, "id", "2147483648"); set_rel_id(master, r, "rId1");
    if (notes) {
        xmlNode *notes_masters = add_node(root, "notesMasterIdLst", p);
        xmlNode *notes_master = add_node(notes_masters, "notesMasterId", p); set_rel_id(notes_master, r, "rId2");
    }
    xmlNode *slide_list = add_node(root, "sldIdLst", p);
    for (size_t i = 0; i < slides; ++i) {
        xmlNode *slide = add_node(slide_list, "sldId", p); set_number(slide, "id", i + 256);
        char rid[32]; snprintf(rid, sizeof(rid), "rId%zu", i + 4); set_rel_id(slide, r, rid);
    }
    xmlNode *size = add_node(root, "sldSz", p);
    set_number(size, "cx", static_cast<uint64_t>(llround(deck.width * EmuPerPixel)));
    set_number(size, "cy", static_cast<uint64_t>(llround(deck.height * EmuPerPixel)));
    xmlNode *notes_size = add_node(root, "notesSz", p); set_prop(notes_size, "cx", "6858000"); set_prop(notes_size, "cy", "9144000");
    add_node(root, "defaultTextStyle", p);
    xmlNode *extensions = add_node(root, "extLst", p);
    xmlNode *extension = add_node(extensions, "ext", p); set_prop(extension, "uri", NsReliefSettings);
    xmlNsPtr settings_ns = xmlNewNs(extension, BAD_CAST NsReliefSettings, BAD_CAST "relief");
    xmlNode *settings = add_node(extension, "settings", settings_ns);
    set_number(settings, "numbering", static_cast<uint64_t>(deck.numbering));
    if (!append_package_part(package, "ppt/presentation.xml", document, error)) return false;
    char ids[MaxSlides + 3][32], targets[MaxSlides + 3][96];
    const char *id_values[MaxSlides + 3], *target_values[MaxSlides + 3], *types[MaxSlides + 3];
    size_t count = 0;
    for (size_t i = 0; i < 3; ++i) {
        if (i == 1 && !notes) continue;
        snprintf(ids[count], sizeof(ids[count]), "rId%zu", i + 1);
        const char *target = i == 0 ? "slideMasters/slideMaster1.xml" : i == 1 ? "notesMasters/notesMaster1.xml" : "presProps.xml";
        snprintf(targets[count], sizeof(targets[count]), "%s", target);
        types[count] = i == 0 ? "http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster" :
                       i == 1 ? "http://schemas.openxmlformats.org/officeDocument/2006/relationships/notesMaster" :
                                "http://schemas.openxmlformats.org/officeDocument/2006/relationships/presProps";
        id_values[count] = ids[count]; target_values[count] = targets[count]; ++count;
    }
    for (size_t i = 0; i < slides; ++i) {
        snprintf(ids[count], sizeof(ids[count]), "rId%zu", i + 4);
        snprintf(targets[count], sizeof(targets[count]), "slides/slide%zu.xml", i + 1);
        types[count] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide";
        id_values[count] = ids[count]; target_values[count] = targets[count]; ++count;
    }
    if (!add_relationships(package, "ppt/presentation.xml", id_values, types, target_values, count, error)) return false;
    XmlDocument properties;
    properties.value = make_document("presentationPr", NsPresentation, root, p, r, a);
    if (!properties.value) return fail(error, "Not enough memory to create PPTX show properties");
    xmlNode *show = add_node(root, "showPr", p); set_prop(show, "loop", deck.loop_show ? "1" : "0"); add_node(show, "present", p);
    return append_package_part(package, "ppt/presProps.xml", properties, error);
}

void add_slide_number(xmlNode *tree, xmlNsPtr p, xmlNsPtr a, const Deck &deck,
                      const Slide &slide, size_t index) {
    if (deck.numbering == SlideNumbering::Disabled || (deck.numbering == SlideNumbering::AfterFirst && index == 0)) return;
    uint32_t id = 2;
    bool occupied;
    do {
        occupied = false;
        for (size_t i = 0; i < slide.objects.size(); ++i)
            if (slide.objects[i].id + 1 == id) { ++id; occupied = true; break; }
    } while (occupied);
    xmlNode *shape = add_node(tree, "sp", p);
    xmlNode *nonvisual = add_node(shape, "nvSpPr", p);
    xmlNode *properties = add_node(nonvisual, "cNvPr", p);
    set_number(properties, "id", id); set_prop(properties, "name", "Slide Number");
    add_node(nonvisual, "cNvSpPr", p);
    xmlNode *application = add_node(nonvisual, "nvPr", p);
    xmlNode *placeholder = add_node(application, "ph", p); set_prop(placeholder, "type", "sldNum");
    Object object;
    object.kind = Kind::Text; object.rect = {deck.width - 80, deck.height - 44, 64, 32};
    object.style.font_size = 19; object.style.family = 1; object.style.alignment = Alignment::Right;
    char text[24]; snprintf(text, sizeof(text), "%zu", index + 1); object.text.set(text);
    add_shape_properties(shape, p, a, object);
    append_text_body(shape, p, a, object);
}

} // namespace

bool decode_pptx(const Package &package, Deck &output, Text &error) {
    error.clear();
    XmlDocument root_rels;
    if (!parse_xml_part(package, "_rels/.rels", root_rels, error)) return false;
    Array<Relationship> package_relations;
    xmlNode *root_relation_node = xmlDocGetRootElement(root_rels.value);
    if (!element(root_relation_node, "Relationships")) return fail(error, "Invalid PPTX package relationships");
    // Root relationships are read from their fixed package location.
    for (xmlNode *node = root_relation_node->children; node; node = node->next) {
        if (!element(node, "Relationship") || !attr_equals(node, "Type", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument")) continue;
        Text target;
        if (!attr(node, "Target", target) || attr_equals(node, "TargetMode", "External"))
            return fail(error, "PPTX office document relationship is invalid");
        char resolved[2048];
        if (!relationship_target(nullptr, target.c_str(), resolved, sizeof(resolved))) return fail(error, "PPTX presentation target is unsafe");
        Relationship relation; relation.id.set("officeDocument"); relation.type.set("officeDocument"); relation.target.set(resolved);
        if (!package_relations.push(static_cast<Relationship &&>(relation))) return fail(error, "Not enough memory to read PPTX relationships");
        break;
    }
    if (package_relations.empty()) return fail(error, "PPTX has no office document relationship");
    const char *presentation_part = package_relations[0].target.c_str();
    XmlDocument presentation;
    if (!parse_xml_part(package, presentation_part, presentation, error)) return false;
    xmlNode *presentation_root = xmlDocGetRootElement(presentation.value);
    if (!element(presentation_root, "presentation")) return fail(error, "Invalid PPTX presentation root");
    xmlNode *slide_size = first_child(presentation_root, "sldSz");
    uint64_t cx, cy;
    if (!slide_size || !parse_unsigned(slide_size, "cx", UINT64_MAX, cx) || !parse_unsigned(slide_size, "cy", UINT64_MAX, cy) || !cx || !cy)
        return fail(error, "PPTX slide size is invalid");
    double width = static_cast<double>(cx) / EmuPerPixel, height = static_cast<double>(cy) / EmuPerPixel;
    if (width < 240 || width > 4000 || height < 240 || height > 4000)
        return fail(error, "PPTX slide size is outside the supported range");
    Array<Relationship> presentation_relations;
    if (!load_relationships(package, presentation_part, presentation_relations, error)) return false;
    xmlNode *slide_list = first_child(presentation_root, "sldIdLst");
    if (!slide_list) return fail(error, "PPTX presentation has no slide list");
    size_t slide_count = 0;
    for (xmlNode *node = slide_list->children; node; node = node->next) if (element(node, "sldId")) ++slide_count;
    if (!slide_count || slide_count > MaxSlides) return fail(error, "PPTX slide count exceeds the supported limit");
    Deck candidate;
    if (!candidate.init()) return fail(error, "Not enough memory to create PPTX presentation");
    candidate.slides.clear(); candidate.width = static_cast<float>(width); candidate.height = static_cast<float>(height);
    candidate.next_id = 1;
    xmlNode *extensions = first_child(presentation_root, "extLst");
    for (xmlNode *extension = extensions ? extensions->children : nullptr; extension; extension = extension->next) {
        if (!element(extension, "ext") || !attr_equals(extension, "uri", NsReliefSettings)) continue;
        xmlNode *settings = first_child(extension, "settings");
        uint64_t numbering = 0;
        if (!settings || !settings->ns || !xmlStrEqual(settings->ns->href, BAD_CAST NsReliefSettings) ||
            !parse_unsigned(settings, "numbering", static_cast<uint64_t>(SlideNumbering::AfterFirst), numbering))
            return fail(error, "PPTX ReliefPPT settings are invalid");
        candidate.numbering = static_cast<SlideNumbering>(numbering);
    }
    const Relationship *properties_relation = relationship_by_type(presentation_relations, "/presProps");
    if (properties_relation) {
        XmlDocument properties;
        if (properties_relation->external || !parse_xml_part(package, properties_relation->target.c_str(), properties, error))
            return fail(error, "PPTX presentation properties are invalid");
        candidate.loop_show = attr_equals(first_child(xmlDocGetRootElement(properties.value), "showPr"), "loop", "1");
    }
    uint32_t next_id = 1;

    const Relationship *master_relation = relationship_by_type(presentation_relations, "/slideMaster");
    size_t master_count = 0;
    for (size_t i = 0; i < presentation_relations.size(); ++i)
        if (strstr(presentation_relations[i].type.c_str(), "/slideMaster")) ++master_count;
    if (master_count > 1) return fail(error, "Multiple PPTX slide masters are outside the supported model");
    XmlDocument master_document;
    ThemePalette palette;
    if (master_relation) {
        XmlDocument &master = master_document;
        if (master_relation->external || !parse_xml_part(package, master_relation->target.c_str(), master, error)) return false;
        Array<Relationship> master_relations;
        if (!load_relationships(package, master_relation->target.c_str(), master_relations, error) ||
            !load_theme(package, master_relations, xmlDocGetRootElement(master.value), palette, error)) return false;
        resolve_theme_colors(xmlDocGetRootElement(master.value), palette);
        const Relationship *layout_relation = relationship_by_type(master_relations, "/slideLayout");
        if (!layout_relation || layout_relation->external) return fail(error, "PPTX master has no valid slide layout relationship");
        XmlDocument layout;
        if (!parse_xml_part(package, layout_relation->target.c_str(), layout, error)) return false;
        Array<Relationship> layout_relations;
        if (!load_relationships(package, layout_relation->target.c_str(), layout_relations, error)) return false;
        const Relationship *layout_master = relationship_by_type(layout_relations, "/slideMaster");
        if (!layout_master || layout_master->external || !(layout_master->target == master_relation->target))
            return fail(error, "PPTX layout does not link to its presentation master");
        Slide master_slide;
        master_slide.is_master = true; master_slide.hidden = true;
        parse_slide_background(xmlDocGetRootElement(master.value), master_slide);
        Array<OfficeObjectId> master_objects;
        if (!parse_shape_tree(xmlDocGetRootElement(master.value), master_relations, package,
                              candidate, master_slide, next_id, master_objects, error)) return false;
        if (!master_slide.objects.empty() || master_slide.background != 0xffffff) {
            if (slide_count >= MaxSlides) return fail(error, "PPTX slides plus master exceed the supported limit");
            if (!candidate.slides.push(static_cast<Slide &&>(master_slide))) return fail(error, "Not enough memory to store PPTX master");
        }
    }

    for (xmlNode *slide_id = slide_list->children; slide_id; slide_id = slide_id->next) {
        if (!element(slide_id, "sldId")) continue;
        Text rel_id;
        if (!relationship_attr(slide_id, "id", rel_id)) return fail(error, "PPTX slide has no relationship identifier");

        const Relationship *slide_relation = relationship_by_id(presentation_relations, rel_id.c_str());
        if (!slide_relation || slide_relation->external || !strstr(slide_relation->type.c_str(), "/slide"))
            return fail(error, "PPTX slide relationship is missing or invalid");
        Array<Relationship> slide_relations;
        if (!load_relationships(package, slide_relation->target.c_str(), slide_relations, error)) return false;
        const Relationship *layout_relation = relationship_by_type(slide_relations, "/slideLayout");
        if (!layout_relation || layout_relation->external) return fail(error, "PPTX slide has no valid layout relationship");
        XmlDocument layout;
        if (!parse_xml_part(package, layout_relation->target.c_str(), layout, error)) return false;
        Array<Relationship> layout_relations;
        if (!load_relationships(package, layout_relation->target.c_str(), layout_relations, error)) return false;
        const Relationship *layout_master = relationship_by_type(layout_relations, "/slideMaster");
        if (master_relation && (!layout_master || layout_master->external || !(layout_master->target == master_relation->target)))
            return fail(error, "PPTX slide layout uses a different master than the presentation supports");
        XmlDocument slide_document;
        if (!parse_xml_part(package, slide_relation->target.c_str(), slide_document, error)) return false;
        resolve_theme_colors(xmlDocGetRootElement(layout.value), palette);
        xmlNode *slide_root = xmlDocGetRootElement(slide_document.value);
        resolve_theme_colors(slide_root, palette);
        if (!element(slide_root, "sld")) return fail(error, "Invalid PPTX slide root");
        Slide slide;
        slide.inherits_master = candidate.master_slide() && !attr_equals(slide_root, "showMasterSp", "0");
        slide.override_background = slide.inherits_master && first_child(first_child(slide_root, "cSld"), "bg");
        slide.hidden = attr_equals(slide_root, "show", "0");
        parse_slide_background(slide_root, slide);
        if (!parse_transition(slide_document.value, slide, error)) return false;
        Array<OfficeObjectId> object_ids;
        if (!parse_shape_tree(slide_root, slide_relations, package, candidate, slide, next_id, object_ids, error,
                              xmlDocGetRootElement(layout.value), master_document.value ? xmlDocGetRootElement(master_document.value) : nullptr) ||
            !parse_notes(package, slide_relation->target.c_str(), slide_relations, slide, error) ||
            !parse_animations(slide_document.value, slide, object_ids, error)) return false;
        if (!candidate.slides.push(static_cast<Slide &&>(slide))) return fail(error, "Not enough memory to store PPTX slides");
    }
    if (!next_id || next_id == UINT32_MAX) return fail(error, "PPTX object count exceeds the supported limit");
    candidate.next_id = next_id;
    XmlDocument properties;
    Text ignored;
    if (parse_xml_part(package, "docProps/core.xml", properties, ignored, false) && properties.value) {
        xmlNode *core = xmlDocGetRootElement(properties.value);
        xmlNode *title = first_descendant(core, "title");
        xmlNode *author = first_descendant(core, "creator");
        if (title) { xmlChar *text = xmlNodeGetContent(title); if (text) { candidate.title.set(reinterpret_cast<const char *>(text)); xmlFree(text); } }
        if (author) { xmlChar *text = xmlNodeGetContent(author); if (text) { candidate.author.set(reinterpret_cast<const char *>(text)); xmlFree(text); } }
    }
    if (!candidate.validate(error)) return false;
    output.swap(candidate);
    error.clear();
    return true;
}

bool encode_pptx(const Deck &deck, Package &package, Text &error) {
    error.clear();
    if (!deck.validate(error)) return false;
    if (package.count()) return fail(error, "PPTX output package must be empty");
    size_t slide_count = 0;
    bool notes = false;
    for (size_t i = 0; i < deck.slides.size(); ++i) {
        if (deck.slides[i].is_master) continue;
        ++slide_count;
        notes = notes || !deck.slides[i].notes.empty();
    }
    if (!slide_count) return fail(error, "PPTX requires at least one regular slide");
    if (!add_content_types(package, slide_count, notes, error) ||
        !add_core_properties(package, deck, error) || !add_theme(package, error) ||
        !add_media(package, deck, error) || !add_master_and_layout(package, deck, error) ||
        !add_presentation(package, deck, slide_count, notes, error) ||
        (notes && !add_notes_master(package, error))) return false;
    const char *ids[] = {"rId1", "rId2"};
    const char *types[] = {"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument",
                           "http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties"};
    const char *targets[] = {"ppt/presentation.xml", "docProps/core.xml"};
    if (!add_relationships(package, nullptr, ids, types, targets, 2, error)) return false;
    size_t number = 0;
    for (size_t i = 0; i < deck.slides.size(); ++i) {
        const Slide &slide = deck.slides[i];
        if (slide.is_master) continue;
        ++number;
        xmlNode *root = nullptr;
        xmlNsPtr p = nullptr, r = nullptr, a = nullptr;
        XmlDocument document;
        document.value = make_document("sld", NsPresentation, root, p, r, a);
        if (!document.value) return fail(error, "Not enough memory to create PPTX slide");
        if (slide.hidden) set_prop(root, "show", "0");
        if (!slide.inherits_master) set_prop(root, "showMasterSp", "0");
        xmlNode *common = add_node(root, "cSld", p);
        if (!slide.inherits_master || slide.override_background) add_background(common, p, a, slide.background);
        xmlNode *tree = add_node(common, "spTree", p); add_group_tree(tree, p, a);
        for (size_t j = 0; j < slide.objects.size(); ++j)
            append_object(tree, p, a, r, slide.objects[j], slide.objects[j].id + 1);
        add_slide_number(tree, p, a, deck, slide, i);
        xmlNode *map = add_node(root, "clrMapOvr", p); add_node(map, "masterClrMapping", a);
        add_transition(root, p, slide); add_animations(root, p, slide);
        char name[96]; snprintf(name, sizeof(name), "ppt/slides/slide%zu.xml", number);
        if (!append_package_part(package, name, document, error) ||
            !add_page_relationships(package, name, false, number, deck.assets.size(), notes, error) ||
            (notes && !add_notes_slide(package, slide, number, error))) return false;
    }
    return true;
}

} // namespace rp
