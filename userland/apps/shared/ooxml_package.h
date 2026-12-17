#ifndef RELIEFOS_OOXML_PACKAGE_H
#define RELIEFOS_OOXML_PACKAGE_H

#include <stddef.h>
#include <stdint.h>
#include <libxml/tree.h>

namespace reliefos::ooxml {

constexpr size_t MaxPackageParts = 4096;
constexpr size_t MaxPackageFileBytes = 256u * 1024u * 1024u;
constexpr size_t MaxPackagePartBytes = 96u * 1024u * 1024u;
constexpr size_t MaxPackageExpandedBytes = 256u * 1024u * 1024u;

struct Bytes {
    unsigned char *data = nullptr;
    size_t size = 0;
    size_t capacity = 0;

    Bytes() = default;
    Bytes(const Bytes &) = delete;
    Bytes &operator=(const Bytes &) = delete;
    Bytes(Bytes &&other) noexcept;
    Bytes &operator=(Bytes &&other) noexcept;
    ~Bytes();

    bool append(const void *source, size_t length);
    bool text(const char *value);
    bool character(char value);
    bool xml_text(const char *value, size_t length);
    void reset();
};

class Package {
    struct Part {
        char *name = nullptr;
        size_t name_size = 0;
        unsigned char *data = nullptr;
        size_t size = 0;
    };

    Part *parts_ = nullptr;
    size_t count_ = 0;
    size_t capacity_ = 0;
    size_t expanded_ = 0;
    bool add_part(const char *name, size_t name_size, const void *data, size_t size);
    void swap(Package &other) noexcept;

public:
    Package() = default;
    Package(const Package &) = delete;
    Package &operator=(const Package &) = delete;
    ~Package();

    bool read_path(const char *path, size_t max_file_bytes, char *error, size_t error_size);
    bool read_memory(const void *bytes, size_t length, char *error, size_t error_size);
    bool add(const char *name, const void *data, size_t size, char *error, size_t error_size);
    bool write_memory(Bytes &output, char *error, size_t error_size) const;
    const unsigned char *find(const char *name, size_t &size) const;
    size_t count() const { return count_; }
};

xmlDocPtr parse_xml(const void *bytes, size_t length, char *error, size_t error_size);
bool serialize_xml(xmlDocPtr document, Bytes &output, char *error, size_t error_size);
bool relationship_target(const char *source_part, const char *target,
                         char *output, size_t output_size);
bool relationship_part_name(const char *source_part, char *output, size_t output_size);

} // namespace reliefos::ooxml

#endif
