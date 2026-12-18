#include "ooxml_package.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <libxml/parser.h>
#include <climits>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace reliefos::ooxml {
namespace {

bool set_error(char *error, size_t size, const char *message) {
    if (error && size) snprintf(error, size, "%s", message);
    return false;
}

bool safe_part_name(const char *name, size_t length) {
    if (!name || !length || length > 1024 || name[0] == '/' || name[0] == '\\') return false;
    size_t component = 0;
    for (size_t i = 0; i <= length; ++i) {
        if (i < length && (name[i] == '\\' || name[i] == ':' ||
                           static_cast<unsigned char>(name[i]) < 0x20)) return false;
        if (i == length || name[i] == '/') {
            size_t size = i - component;
            if (!size || (size == 1 && name[component] == '.') ||
                (size == 2 && name[component] == '.' && name[component + 1] == '.')) return false;
            component = i + 1;
        }
    }
    return true;
}

bool append_archive(Package &package, archive *reader, char *error, size_t error_size) {
    size_t part_count = 0;
    size_t expanded = 0;
    archive_entry *entry = nullptr;
    int result = ARCHIVE_OK;
    while ((result = archive_read_next_header(reader, &entry)) == ARCHIVE_OK) {
        if (++part_count > MaxPackageParts)
            return set_error(error, error_size, "OOXML package contains too many parts");
        const char *name = archive_entry_pathname(entry);
        if (!name) return set_error(error, error_size, "OOXML package contains an invalid part name");
        size_t name_size = strlen(name);
        mode_t type = archive_entry_filetype(entry);
        if (type == AE_IFDIR) {
            if (archive_read_data_skip(reader) != ARCHIVE_OK)
                return set_error(error, error_size, "Could not read OOXML directory entry");
            continue;
        }
        if (type != AE_IFREG || !safe_part_name(name, name_size))
            return set_error(error, error_size, "OOXML package contains an unsafe part");
        if (archive_entry_is_encrypted(entry) == 1)
            return set_error(error, error_size, "Encrypted OOXML packages are not supported");
        la_int64_t declared = archive_entry_size(entry);
        if (declared < 0 || static_cast<uint64_t>(declared) > MaxPackagePartBytes ||
            static_cast<uint64_t>(declared) > MaxPackageExpandedBytes - expanded)
            return set_error(error, error_size, "OOXML part exceeds the supported size limit");

        Bytes contents;
        unsigned char block[32768];
        for (;;) {
            la_ssize_t got = archive_read_data(reader, block, sizeof(block));
            if (got == 0) break;
            if (got < 0) return set_error(error, error_size, "OOXML part is corrupt or truncated");
            size_t amount = static_cast<size_t>(got);
            if (amount > MaxPackagePartBytes - contents.size ||
                amount > MaxPackageExpandedBytes - expanded - contents.size)
                return set_error(error, error_size, "Expanded OOXML package exceeds the size limit");
            if (!contents.append(block, amount))
                return set_error(error, error_size, "Not enough memory to read OOXML package");
        }
        if (contents.size != static_cast<size_t>(declared))
            return set_error(error, error_size, "OOXML part size does not match its directory entry");
        if (!package.add(name, contents.data, contents.size, error, error_size)) return false;
        expanded += contents.size;
    }
    if (result != ARCHIVE_EOF) return set_error(error, error_size, "Invalid OOXML ZIP package");
    return true;
}

struct WriteState {
    Bytes *output;
    char *error;
    size_t error_size;
};

int write_open(archive *, void *) { return ARCHIVE_OK; }

la_ssize_t write_data(archive *writer, void *context, const void *buffer, size_t length) {
    auto *state = static_cast<WriteState *>(context);
    if (state->output->size > MaxPackageFileBytes ||
        length > MaxPackageFileBytes - state->output->size) {
        archive_set_error(writer, EFBIG, "OOXML package exceeds the file size limit");
        set_error(state->error, state->error_size, "OOXML package exceeds the file size limit");
        return -1;
    }
    if (!state->output->append(buffer, length)) {
        archive_set_error(writer, ENOMEM, "not enough memory to create OOXML package");
        set_error(state->error, state->error_size, "Not enough memory to create OOXML package");
        return -1;
    }
    return static_cast<la_ssize_t>(length);
}

int write_close(archive *, void *) { return ARCHIVE_OK; }

} // namespace

Bytes::Bytes(Bytes &&other) noexcept
    : data(other.data), size(other.size), capacity(other.capacity) {
    other.data = nullptr;
    other.size = other.capacity = 0;
}

Bytes &Bytes::operator=(Bytes &&other) noexcept {
    if (this != &other) {
        reset();
        data = other.data;
        size = other.size;
        capacity = other.capacity;
        other.data = nullptr;
        other.size = other.capacity = 0;
    }
    return *this;
}

Bytes::~Bytes() { reset(); }

bool Bytes::append(const void *source, size_t length) {
    if ((!source && length) || length > SIZE_MAX - size) return false;
    size_t needed = size + length;
    if (needed > capacity) {
        size_t next = capacity ? capacity : 1024;
        while (next < needed) {
            if (next > SIZE_MAX / 2) { next = needed; break; }
            next *= 2;
        }
        void *replacement = realloc(data, next);
        if (!replacement) return false;
        data = static_cast<unsigned char *>(replacement);
        capacity = next;
    }
    if (length) memcpy(data + size, source, length);
    size = needed;
    return true;
}

bool Bytes::text(const char *value) { return value && append(value, strlen(value)); }
bool Bytes::character(char value) { return append(&value, 1); }

bool Bytes::xml_text(const char *value, size_t length) {
    if (!value && length) return false;
    if (!length) return true;
    size_t start = 0;
    for (size_t i = 0; i < length; ++i) {
        const char *replacement = nullptr;
        switch (value[i]) {
        case '&': replacement = "&amp;"; break;
        case '<': replacement = "&lt;"; break;
        case '>': replacement = "&gt;"; break;
        case '"': replacement = "&quot;"; break;
        case '\'': replacement = "&apos;"; break;
        case '\r': replacement = "&#13;"; break;
        default: break;
        }
        if (replacement) {
            if (!append(value + start, i - start) || !text(replacement)) return false;
            start = i + 1;
        }
    }
    return append(value + start, length - start);
}

void Bytes::reset() {
    free(data);
    data = nullptr;
    size = capacity = 0;
}

Package::~Package() {
    for (size_t i = 0; i < count_; ++i) {
        free(parts_[i].name);
        free(parts_[i].data);
    }
    free(parts_);
}

void Package::swap(Package &other) noexcept {
    std::swap(parts_, other.parts_);
    std::swap(count_, other.count_);
    std::swap(capacity_, other.capacity_);
    std::swap(expanded_, other.expanded_);
}

bool Package::add_part(const char *name, size_t name_size, const void *data, size_t size) {
    for (size_t i = 0; i < count_; ++i)
        if (parts_[i].name_size == name_size && !memcmp(parts_[i].name, name, name_size)) return false;
    if (count_ == capacity_) {
        size_t next = capacity_ ? capacity_ * 2 : 16;
        if (next > MaxPackageParts) next = MaxPackageParts;
        if (next <= capacity_ || next > SIZE_MAX / sizeof(Part)) return false;
        void *replacement = realloc(parts_, next * sizeof(Part));
        if (!replacement) return false;
        parts_ = static_cast<Part *>(replacement);
        for (size_t i = capacity_; i < next; ++i) new (parts_ + i) Part{};
        capacity_ = next;
    }
    char *copy_name = static_cast<char *>(malloc(name_size + 1));
    unsigned char *copy_data = static_cast<unsigned char *>(malloc(size ? size : 1));
    if (!copy_name || !copy_data) { free(copy_name); free(copy_data); return false; }
    memcpy(copy_name, name, name_size);
    copy_name[name_size] = 0;
    if (size) memcpy(copy_data, data, size);
    parts_[count_++] = Part{copy_name, name_size, copy_data, size};
    expanded_ += size;
    return true;
}

bool Package::read_path(const char *path, size_t max_file_bytes, char *error, size_t error_size) {
    if (error && error_size) error[0] = 0;
    if (!path || !*path) return set_error(error, error_size, "OOXML package path is empty");
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return set_error(error, error_size, "Could not open OOXML package");
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        static_cast<uint64_t>(st.st_size) > max_file_bytes) {
        close(fd);
        return set_error(error, error_size, "OOXML package has an invalid type or size");
    }
    archive *reader = archive_read_new();
    if (!reader) { close(fd); return set_error(error, error_size, "Could not allocate ZIP reader"); }
    archive_read_support_filter_none(reader);
    archive_read_support_format_zip(reader);
    Package candidate;
    bool ok = archive_read_open_fd(reader, fd, 65536) == ARCHIVE_OK;
    if (ok) ok = append_archive(candidate, reader, error, error_size);
    else set_error(error, error_size, "Could not open OOXML ZIP package");
    archive_read_close(reader);
    archive_read_free(reader);
    struct stat after{};
    if (ok && (fstat(fd, &after) < 0 || after.st_dev != st.st_dev || after.st_ino != st.st_ino ||
        after.st_size != st.st_size || after.st_mtim.tv_sec != st.st_mtim.tv_sec ||
        after.st_mtim.tv_nsec != st.st_mtim.tv_nsec || after.st_ctim.tv_sec != st.st_ctim.tv_sec ||
        after.st_ctim.tv_nsec != st.st_ctim.tv_nsec))
        ok = set_error(error, error_size, "OOXML package changed while it was being read");
    close(fd);
    if (ok) swap(candidate);
    return ok;
}

bool Package::read_memory(const void *bytes, size_t length, char *error, size_t error_size) {
    if (error && error_size) error[0] = 0;
    if (!bytes || length < 4 || length > MaxPackageFileBytes)
        return set_error(error, error_size, "OOXML package has an invalid size");
    archive *reader = archive_read_new();
    if (!reader) return set_error(error, error_size, "Could not allocate ZIP reader");
    archive_read_support_filter_none(reader);
    archive_read_support_format_zip(reader);
    Package candidate;
    bool ok = archive_read_open_memory(reader, bytes, length) == ARCHIVE_OK;
    if (ok) ok = append_archive(candidate, reader, error, error_size);
    else set_error(error, error_size, "Could not open OOXML ZIP package");
    archive_read_close(reader);
    archive_read_free(reader);
    if (ok) swap(candidate);
    return ok;
}

bool Package::add(const char *name, const void *data, size_t size, char *error, size_t error_size) {
    if (error && error_size) error[0] = 0;
    if (!safe_part_name(name, name ? strlen(name) : 0) || (!data && size) ||
        size > MaxPackagePartBytes || size > MaxPackageExpandedBytes - expanded_ || count_ >= MaxPackageParts)
        return set_error(error, error_size, "Invalid or oversized OOXML part");
    if (!add_part(name, strlen(name), data, size))
        return set_error(error, error_size, "Duplicate OOXML part or insufficient memory");
    return true;
}

const unsigned char *Package::find(const char *name, size_t &size) const {
    size = 0;
    if (!name) return nullptr;
    size_t length = strlen(name);
    for (size_t i = 0; i < count_; ++i) {
        if (parts_[i].name_size == length && !memcmp(parts_[i].name, name, length)) {
            size = parts_[i].size;
            return parts_[i].data;
        }
    }
    return nullptr;
}

bool Package::write_memory(Bytes &output, char *error, size_t error_size) const {
    if (error && error_size) error[0] = 0;
    Bytes candidate;
    archive *writer = archive_write_new();
    if (!writer) return set_error(error, error_size, "Could not allocate ZIP writer");
    archive_write_set_format_zip(writer);
    archive_write_set_format_option(writer, "zip", "compression", "deflate");
    WriteState state{&candidate, error, error_size};
    bool ok = archive_write_open(writer, &state, write_open, write_data, write_close) == ARCHIVE_OK;
    for (size_t i = 0; ok && i < count_; ++i) {
        archive_entry *entry = archive_entry_new();
        if (!entry) { ok = false; set_error(error, error_size, "Could not allocate ZIP part"); break; }
        archive_entry_set_pathname(entry, parts_[i].name);
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_entry_set_size(entry, static_cast<la_int64_t>(parts_[i].size));
        int result = archive_write_header(writer, entry);
        if (result == ARCHIVE_OK) {
            size_t offset = 0;
            while (offset < parts_[i].size) {
                la_ssize_t written = archive_write_data(writer, parts_[i].data + offset,
                                                       parts_[i].size - offset);
                if (written <= 0) { result = ARCHIVE_FATAL; break; }
                offset += static_cast<size_t>(written);
            }
        }
        archive_entry_free(entry);
        if (result != ARCHIVE_OK) {
            if (!error || !error_size || !error[0]) set_error(error, error_size, "Could not write OOXML ZIP part");
            ok = false;
        }
    }
    if (archive_write_close(writer) != ARCHIVE_OK) {
        if (!error || !error_size || !error[0]) set_error(error, error_size, "Could not finish OOXML ZIP package");
        ok = false;
    }
    archive_write_free(writer);
    if (ok) output = std::move(candidate);
    return ok;
}

xmlDocPtr parse_xml(const void *bytes, size_t length, char *error, size_t error_size) {
    if (!bytes || !length || length > static_cast<size_t>(INT_MAX)) {
        set_error(error, error_size, "OOXML XML part has an invalid size");
        return nullptr;
    }
    xmlDocPtr document = xmlReadMemory(static_cast<const char *>(bytes), static_cast<int>(length),
        nullptr, nullptr, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_COMPACT);
    if (!document || !xmlDocGetRootElement(document)) {
        if (document) xmlFreeDoc(document);
        set_error(error, error_size, "OOXML XML part is malformed");
        return nullptr;
    }
    if (document->intSubset || document->extSubset) {
        xmlFreeDoc(document);
        set_error(error, error_size, "OOXML DTD declarations are not supported");
        return nullptr;
    }
    return document;
}

bool serialize_xml(xmlDocPtr document, Bytes &output, char *error, size_t error_size) {
    if (!document) return set_error(error, error_size, "Missing XML document");
    xmlChar *bytes = nullptr;
    int length = 0;
    xmlDocDumpMemoryEnc(document, &bytes, &length, "UTF-8");
    if (!bytes || length <= 0) {
        if (bytes) xmlFree(bytes);
        return set_error(error, error_size, "Could not serialize OOXML XML part");
    }
    bool ok = output.append(bytes, static_cast<size_t>(length));
    xmlFree(bytes);
    return ok || set_error(error, error_size, "Not enough memory to serialize OOXML XML part");
}

bool relationship_target(const char *source_part, const char *target,
                         char *output, size_t output_size) {
    if (!target || !*target || !output || !output_size || strchr(target, ':') ||
        strchr(target, '?') || strchr(target, '#') || strchr(target, '\\')) return false;
    char path[2048];
    size_t used = 0;
    if (target[0] != '/') {
        if (source_part && *source_part) {
            const char *slash = strrchr(source_part, '/');
            if (slash) {
                size_t folder = static_cast<size_t>(slash - source_part + 1);
                if (folder >= sizeof(path)) return false;
                memcpy(path, source_part, folder);
                used = folder;
            }
        }
    } else {
        ++target;
    }
    for (size_t i = 0; target[i]; ++i) {
        unsigned char value = static_cast<unsigned char>(target[i]);
        if (value == '%') {
            if (!target[i + 1] || !target[i + 2]) return false;
            unsigned char decoded = 0;
            for (unsigned j = 1; j <= 2; ++j) {
                char digit = target[i + j];
                unsigned number;
                if (digit >= '0' && digit <= '9') number = digit - '0';
                else if (digit >= 'a' && digit <= 'f') number = digit - 'a' + 10;
                else if (digit >= 'A' && digit <= 'F') number = digit - 'A' + 10;
                else return false;
                decoded = static_cast<unsigned char>(decoded * 16 + number);
            }
            value = decoded;
            i += 2;
            if (value == '/' || value == '\\' || value == ':' || value < 0x20) return false;
        }
        if (used + 1 >= sizeof(path)) return false;
        path[used++] = static_cast<char>(value);
    }
    path[used] = 0;
    char normalized[2048];
    size_t normalized_size = 0;
    size_t offsets[256];
    size_t components = 0;
    for (size_t at = 0; at < used;) {
        while (at < used && path[at] == '/') ++at;
        size_t start = at;
        while (at < used && path[at] != '/') {
            if (static_cast<unsigned char>(path[at]) < 0x20) return false;
            ++at;
        }
        size_t component_size = at - start;
        if (!component_size || (component_size == 1 && path[start] == '.')) continue;
        if (component_size == 2 && path[start] == '.' && path[start + 1] == '.') {
            if (!components) return false;
            normalized_size = offsets[--components];
            continue;
        }
        if (components >= sizeof(offsets) / sizeof(offsets[0]) ||
            component_size + normalized_size + 2 > sizeof(normalized)) return false;
        offsets[components++] = normalized_size;
        if (normalized_size) normalized[normalized_size++] = '/';
        memcpy(normalized + normalized_size, path + start, component_size);
        normalized_size += component_size;
    }
    if (!normalized_size || normalized_size + 1 > output_size) return false;
    memcpy(output, normalized, normalized_size);
    output[normalized_size] = 0;
    return true;
}

bool relationship_part_name(const char *source_part, char *output, size_t output_size) {
    if (!source_part || !*source_part || !output || !output_size) return false;
    const char *slash = strrchr(source_part, '/');
    size_t folder = slash ? static_cast<size_t>(slash - source_part + 1) : 0;
    const char *base = source_part + folder;
    int length = snprintf(output, output_size, "%.*s_rels/%s.rels", static_cast<int>(folder), source_part, base);
    return length >= 0 && static_cast<size_t>(length) < output_size;
}

} // namespace reliefos::ooxml
