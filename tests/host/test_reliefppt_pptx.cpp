#include "../../userland/apps/reliefppt/pptx.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace rp;
using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;

namespace {

void checked(bool result, const Text &error) {
    if (!result) fprintf(stderr, "%s\n", error.c_str());
    assert(result);
}

Deck sample_deck(bool master) {
    Deck deck;
    assert(deck.init());
    deck.width = 1200; deck.height = 675; deck.loop_show = true;
    assert(deck.title.set("中文 presentation & <title>"));
    assert(deck.author.set("ReliefOS"));
    Slide &first = deck.slides[0];
    first.background = 0x123456;
    first.transition = SlideTransition::Wipe;
    first.advance_seconds = 17;
    assert(first.notes.set("中文备注 & < >\nSecond paragraph\n"));
    Asset image;
    image.width = 2; image.height = 1;
    const unsigned char pixels[] = {255, 0, 0, 255, 0, 0, 255, 128};
    assert(image.rgba.set(reinterpret_cast<const char *>(pixels), sizeof(pixels)));
    assert(deck.assets.push(static_cast<Asset &&>(image)));
    const Kind kinds[] = {Kind::Text, Kind::Rectangle, Kind::Ellipse, Kind::Line, Kind::Arrow, Kind::Image};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
        Object object;
        object.id = deck.next_id++;
        object.kind = kinds[i];
        object.rect = {float(i * 160 + 8), 60, 140, 80};
        object.style.filled = i < 3;
        object.style.outlined = true;
        object.style.fill = 0xaaccee;
        object.style.stroke = 0x334455;
        object.style.line_width = 1.5;
        if (object.kind == Kind::Text) {
            assert(object.text.set("  中文 & <text>\nSecond paragraph\n"));
            object.style.bold = object.style.italic = object.style.underline = object.style.bullets = true;
            object.style.family = 2; object.style.font_size = 24;
            object.style.alignment = Alignment::Right;
        }
        if (object.kind == Kind::Image) object.asset = 0;
        if (i < 3) {
            object.animation = i == 1 ? ObjectAnimation::FlyIn : ObjectAnimation::Appear;
            object.timing = {static_cast<AnimationTrigger>(i), static_cast<uint16_t>(i + 1), static_cast<uint16_t>(i * 120), 750};
        }
        assert(first.objects.push(static_cast<Object &&>(object)));
    }
    Slide second;
    second.background = 0xabcdef; second.hidden = true;
    second.transition = SlideTransition::Push;
    assert(deck.slides.push(static_cast<Slide &&>(second)));
    if (master) {
        Slide shared;
        shared.is_master = shared.hidden = true;
        shared.background = 0x908070;
        Object object;
        object.id = deck.next_id++; object.kind = Kind::Text;
        assert(object.text.set("Master text"));
        object.rect = {20, 20, 240, 40};
        assert(shared.objects.push(static_cast<Object &&>(object)));
        Array<Slide> slides;
        assert(slides.push(static_cast<Slide &&>(shared)));
        for (size_t i = 0; i < deck.slides.size(); ++i) assert(slides.push(static_cast<Slide &&>(deck.slides[i])));
        deck.slides.swap(slides);
        deck.slides[1].inherits_master = deck.slides[1].override_background = true;
        deck.slides[2].inherits_master = true;
    }
    Text error;
    checked(deck.validate(error), error);
    return deck;
}

void equivalent(const Deck &original, const Deck &decoded) {
    assert(fabs(original.width - decoded.width) < 0.001 && fabs(original.height - decoded.height) < 0.001);
    assert(original.title == decoded.title && original.author == decoded.author && original.loop_show == decoded.loop_show);
    assert(original.slides.size() == decoded.slides.size() && original.assets.size() == decoded.assets.size());
    for (size_t i = 0; i < original.assets.size(); ++i) {
        assert(original.assets[i].width == decoded.assets[i].width && original.assets[i].height == decoded.assets[i].height);
        assert(original.assets[i].rgba == decoded.assets[i].rgba);
    }
    for (size_t i = 0; i < original.slides.size(); ++i) {
        const Slide &a = original.slides[i], &b = decoded.slides[i];
        if (!a.inherits_master || a.override_background) assert(a.background == b.background);
        assert(a.hidden == b.hidden && a.is_master == b.is_master && a.inherits_master == b.inherits_master &&
               a.override_background == b.override_background && a.notes == b.notes &&
               a.transition == b.transition && a.advance_seconds == b.advance_seconds);
        assert(a.objects.size() == b.objects.size());
        for (size_t j = 0; j < a.objects.size(); ++j) {
            const Object &x = a.objects[j], &y = b.objects[j];
            assert(x.kind == y.kind && x.text == y.text && x.asset == y.asset && x.animation == y.animation && x.timing == y.timing);
            assert(fabs(x.rect.x - y.rect.x) < 0.001 && fabs(x.rect.y - y.rect.y) < 0.001 &&
                   fabs(x.rect.w - y.rect.w) < 0.001 && fabs(x.rect.h - y.rect.h) < 0.001);
            if (x.kind == Kind::Image) continue;
            assert(x.style.filled == y.style.filled && x.style.outlined == y.style.outlined);
            if (x.style.filled) assert(x.style.fill == y.style.fill);
            if (x.style.outlined) assert(x.style.stroke == y.style.stroke && fabs(x.style.line_width - y.style.line_width) < 0.001);
            if (x.kind != Kind::Text) continue;
            assert(x.style.text == y.style.text && fabs(x.style.font_size - y.style.font_size) < 0.001 &&
                   x.style.family == y.style.family && x.style.bold == y.style.bold && x.style.italic == y.style.italic &&
                   x.style.underline == y.style.underline && x.style.bullets == y.style.bullets &&
                   x.style.alignment == y.style.alignment);
        }
    }
}

void roundtrip(bool master, const char *path) {
    Deck original = sample_deck(master), decoded;
    Package package;
    Text error;
    checked(encode_pptx(original, package, error), error);
    char detail[256] = {};
    Bytes zipped;
    assert(package.write_memory(zipped, detail, sizeof(detail)));
    Package reloaded;
    assert(reloaded.read_memory(zipped.data, zipped.size, detail, sizeof(detail)));
    checked(decode_pptx(reloaded, decoded, error), error);
    equivalent(original, decoded);
    if (path) {
        FILE *file = fopen(path, "wb"); assert(file);
        assert(fwrite(zipped.data, 1, zipped.size, file) == zipped.size);
        assert(!fclose(file));
    }
}

void add_part(Package &package, const char *name, const char *content) {
    char error[256] = {};
    assert(package.add(name, content, strlen(content), error, sizeof(error)));
}

void failure_preserves_deck(const char *shapes) {
    Package package;
    add_part(package, "_rels/.rels", "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'><Relationship Id='r1' Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument' Target='ppt/presentation.xml'/></Relationships>");
    add_part(package, "ppt/presentation.xml", "<p:presentation xmlns:p='http://schemas.openxmlformats.org/presentationml/2006/main' xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'><p:sldIdLst><p:sldId id='256' r:id='r1'/></p:sldIdLst><p:sldSz cx='9144000' cy='5143500'/></p:presentation>");
    add_part(package, "ppt/_rels/presentation.xml.rels", "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'><Relationship Id='r1' Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide' Target='slides/slide1.xml'/></Relationships>");
    add_part(package, "ppt/slides/_rels/slide1.xml.rels", "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'><Relationship Id='r1' Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideLayout' Target='../slideLayouts/slideLayout1.xml'/></Relationships>");
    add_part(package, "ppt/slideLayouts/slideLayout1.xml", "<p:sldLayout xmlns:p='http://schemas.openxmlformats.org/presentationml/2006/main'/>");
    add_part(package, "ppt/slideLayouts/_rels/slideLayout1.xml.rels", "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'/>");
    char slide[8192];
    int count = snprintf(slide, sizeof(slide), "<p:sld xmlns:p='http://schemas.openxmlformats.org/presentationml/2006/main' xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main'><p:cSld><p:spTree>%s</p:spTree></p:cSld></p:sld>", shapes);
    assert(count > 0 && size_t(count) < sizeof(slide));
    add_part(package, "ppt/slides/slide1.xml", slide);
    Deck output = sample_deck(false), expected;
    assert(expected.clone_from(output));
    Text error;
    assert(!decode_pptx(package, output, error) && !error.empty());
    equivalent(expected, output);
}

void import_external(const char *path, const char *output_path) {
    Package package;
    char detail[256] = {};
    assert(package.read_path(path, reliefos::ooxml::MaxPackageFileBytes, detail, sizeof(detail)));
    Deck deck;
    Text error;
    checked(decode_pptx(package, deck, error), error);
    assert(deck.slides.size() >= 1 && deck.assets.size() == 1);
    bool found_text = false;
    for (size_t i = 0; i < deck.slides.size(); ++i)
        for (size_t j = 0; j < deck.slides[i].objects.size(); ++j)
            if (deck.slides[i].objects[j].text == "External 中文 & <text>") found_text = true;
    assert(found_text);
    Package encoded;
    checked(encode_pptx(deck, encoded, error), error);
    Bytes bytes;
    assert(encoded.write_memory(bytes, detail, sizeof(detail)));
    FILE *file = fopen(output_path, "wb"); assert(file);
    assert(fwrite(bytes.data, 1, bytes.size, file) == bytes.size);
    assert(!fclose(file));
}

void import_layout_external(const char *path) {
    Package package;
    char detail[256] = {};
    assert(package.read_path(path, reliefos::ooxml::MaxPackageFileBytes, detail, sizeof(detail)));
    Deck deck;
    Text error;
    checked(decode_pptx(package, deck, error), error);
    const Object *title = nullptr, *body = nullptr;
    for (size_t i = 0; i < deck.slides.size(); ++i) {
        for (size_t j = 0; j < deck.slides[i].objects.size(); ++j) {
            const Object &object = deck.slides[i].objects[j];
            if (object.text == "Inherited title") title = &object;
            if (object.text == "Inherited body") body = &object;
        }
    }
    assert(title && body);
    assert(fabs(title->rect.x - 48) < 0.1 && fabs(title->rect.y - 28.833) < 0.1 &&
           fabs(title->rect.w - 864) < 0.1 && fabs(title->rect.h - 120) < 0.1);
    assert(fabs(body->rect.x - 48) < 0.1 && fabs(body->rect.y - 168) < 0.1 &&
           fabs(body->rect.w - 864) < 0.1 && fabs(body->rect.h - 475.167) < 0.1);
}

}

int main(int argc, char **argv) {
    roundtrip(false, argc > 1 ? argv[1] : nullptr);
    roundtrip(true, argc > 2 ? argv[2] : nullptr);
    failure_preserves_deck("<p:graphicFrame/>");
    failure_preserves_deck("<p:grpSp/>");
    failure_preserves_deck("<p:sp><p:nvSpPr><p:cNvPr id='1'/></p:nvSpPr><p:spPr><a:xfrm><a:off x='0' y='0'/><a:ext cx='bad' cy='100'/></a:xfrm></p:spPr></p:sp>");
    if (argc > 4) import_external(argv[3], argv[4]);
    if (argc > 5) import_layout_external(argv[5]);
    puts("ReliefPPT PPTX ZIP roundtrip, metadata, notes, shapes, images, animations and rejection tests passed");
}
