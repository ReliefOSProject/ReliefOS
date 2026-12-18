#include "../../userland/apps/shared/ooxml_package.h"

#include <archive.h>
#include <archive_entry.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

using reliefos::ooxml::Bytes;
using reliefos::ooxml::Package;

static Bytes test_zip(const char *name, const char *content, bool duplicate = false) {
    Bytes bytes;
    assert(bytes.append("", 0));
    unsigned char buffer[16384]{};
    size_t written = 0;
    archive *writer = archive_write_new();
    assert(writer);
    assert(archive_write_set_format_zip(writer) == ARCHIVE_OK);
    assert(archive_write_set_format_option(writer, "zip", "compression", "store") == ARCHIVE_OK);
    assert(archive_write_open_memory(writer, buffer, sizeof(buffer), &written) == ARCHIVE_OK);
    unsigned count = duplicate ? 2 : 1;
    for (unsigned i = 0; i < count; ++i) {
        archive_entry *entry = archive_entry_new();
        assert(entry);
        archive_entry_set_pathname(entry, name);
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_entry_set_size(entry, strlen(content));
        assert(archive_write_header(writer, entry) == ARCHIVE_OK);
        assert(archive_write_data(writer, content, strlen(content)) == static_cast<la_ssize_t>(strlen(content)));
        archive_entry_free(entry);
    }
    assert(archive_write_close(writer) == ARCHIVE_OK);
    assert(archive_write_free(writer) == ARCHIVE_OK);
    assert(bytes.append(buffer, written));
    return bytes;
}

int main() {
    char error[256]{};
    Package source;
    const char xml[] = "<?xml version=\"1.0\"?><root>中文 &amp; text</root>";
    assert(source.add("word/document.xml", xml, strlen(xml), error, sizeof(error)));
    assert(!source.add("word/document.xml", xml, strlen(xml), error, sizeof(error)));
    assert(!source.add("../escape", "x", 1, error, sizeof(error)));
    assert(!source.add("/absolute", "x", 1, error, sizeof(error)));
    assert(!source.add("a\\b", "x", 1, error, sizeof(error)));
    Bytes zip;
    assert(source.write_memory(zip, error, sizeof(error)));
    Package reopened;
    assert(reopened.read_memory(zip.data, zip.size, error, sizeof(error)));
    size_t length = 0;
    const unsigned char *part = reopened.find("word/document.xml", length);
    assert(part && length == strlen(xml) && !memcmp(part, xml, length));
    xmlDocPtr document = reliefos::ooxml::parse_xml(part, length, error, sizeof(error));
    assert(document);
    xmlFreeDoc(document);

    const char *bad_xml[] = {
        "<broken>",
        "<!DOCTYPE r [<!ENTITY x SYSTEM 'file:///etc/passwd'>]><r>&x;</r>",
        "<!DOCTYPE r SYSTEM 'https://example.invalid/a.dtd'><r/>",
        "<!DOCTYPE r [<!ENTITY x 'expanded'>]><r>&x;</r>"
    };
    for (const char *bad : bad_xml)
        assert(!reliefos::ooxml::parse_xml(bad, strlen(bad), error, sizeof(error)));

    char target[256];
    assert(reliefos::ooxml::relationship_target("word/document.xml", "../media/a.png", target, sizeof(target)));
    assert(!strcmp(target, "media/a.png"));
    assert(reliefos::ooxml::relationship_target("ppt/slides/slide1.xml", "../media/a.png", target, sizeof(target)));
    assert(!strcmp(target, "ppt/media/a.png"));
    assert(reliefos::ooxml::relationship_target("word/document.xml", "/custom/document.xml", target, sizeof(target)));
    assert(!strcmp(target, "custom/document.xml"));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "../../escape", target, sizeof(target)));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "https://example.invalid/a", target, sizeof(target)));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "a\\b", target, sizeof(target)));
    assert(reliefos::ooxml::relationship_target("word/document.xml", "media/image%201.png", target, sizeof(target)));
    assert(!strcmp(target, "word/media/image 1.png"));
    assert(reliefos::ooxml::relationship_target("word/document.xml", "media/%E4%B8%AD.png", target, sizeof(target)));
    assert(!strcmp(target, "word/media/中.png"));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "media/a%00.png", target, sizeof(target)));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "%2e%2e/%2e%2e/escape", target, sizeof(target)));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "%2fabsolute", target, sizeof(target)));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "bad%2", target, sizeof(target)));
    assert(!reliefos::ooxml::relationship_target("word/document.xml", "bad%gg", target, sizeof(target)));
    assert(reliefos::ooxml::relationship_part_name("word/document.xml", target, sizeof(target)));
    assert(!strcmp(target, "word/_rels/document.xml.rels"));
    assert(reliefos::ooxml::relationship_part_name("document.xml", target, sizeof(target)));
    assert(!strcmp(target, "_rels/document.xml.rels"));

    Bytes unsafe = test_zip("../escape.xml", "payload");
    Package rejected_path;
    assert(!rejected_path.read_memory(unsafe.data, unsafe.size, error, sizeof(error)));
    Bytes duplicated = test_zip("a.xml", "payload", true);
    Package rejected_duplicate;
    assert(!rejected_duplicate.read_memory(duplicated.data, duplicated.size, error, sizeof(error)));
    assert(!reopened.read_memory(duplicated.data, duplicated.size, error, sizeof(error)));
    part = reopened.find("word/document.xml", length);
    assert(part && length == strlen(xml) && !memcmp(part, xml, length));
    assert(!reopened.find("a.xml", length));
    Bytes replacement = test_zip("b.xml", "replacement");
    assert(reopened.read_memory(replacement.data, replacement.size, error, sizeof(error)));
    assert(!reopened.find("word/document.xml", length));
    assert(reopened.find("b.xml", length));
    assert(source.write_memory(zip, error, sizeof(error)));
    Package replaced_output;
    assert(replaced_output.read_memory(zip.data, zip.size, error, sizeof(error)));
    assert(replaced_output.count() == 1);
    Bytes corrupted = test_zip("a.xml", "unique-payload");
    bool changed = false;
    for (size_t i = 0; i + strlen("unique-payload") <= corrupted.size; ++i) {
        if (!memcmp(corrupted.data + i, "unique-payload", strlen("unique-payload"))) {
            corrupted.data[i] ^= 1;
            changed = true;
            break;
        }
    }
    assert(changed);
    Package rejected_crc;
    assert(!rejected_crc.read_memory(corrupted.data, corrupted.size, error, sizeof(error)));
    Package rejected_garbage;
    assert(!rejected_garbage.read_memory("garbage", 7, error, sizeof(error)));
    Bytes escaped;
    assert(escaped.xml_text("<&>\"'中文", strlen("<&>\"'中文")));
    assert(escaped.character(0));
    assert(!strcmp(reinterpret_cast<const char *>(escaped.data), "&lt;&amp;&gt;&quot;&apos;中文"));
    Bytes line_endings;
    assert(line_endings.text("<text>"));
    assert(line_endings.xml_text("a\rb\r\nc\nd", strlen("a\rb\r\nc\nd")));
    assert(line_endings.text("</text>"));
    document = reliefos::ooxml::parse_xml(line_endings.data, line_endings.size, error, sizeof(error));
    assert(document);
    xmlChar *text = xmlNodeGetContent(xmlDocGetRootElement(document));
    assert(text && !strcmp(reinterpret_cast<const char *>(text), "a\rb\r\nc\nd"));
    xmlFree(text);
    xmlFreeDoc(document);
    puts("OOXML package roundtrip, XML, relationship paths and corrupt ZIP checks passed");
}
