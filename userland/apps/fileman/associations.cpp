// SPDX-License-Identifier: Apache-2.0
#include "associations.h"
#include <gio/gdesktopappinfo.h>
#include <cerrno>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {
struct Release {
    template <class T> void operator()(T *object) const { g_object_unref(object); }
};
template <class T> using Object = std::unique_ptr<T, Release>;

/** Read the shared MIME database result for the selected local file. */
Object<GFileInfo> content_type(GFile *file)
{
    return Object<GFileInfo>(
        g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                          G_FILE_QUERY_INFO_NONE, nullptr, nullptr));
}

/** Convert the result into the file manager's negative-errno convention. */
int status(gboolean succeeded, GError *error)
{
    int result = 0;
    if (!succeeded) {
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) result = -ENOENT;
        else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) result = -EACCES;
        else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)) result = -ENOSYS;
        else result = -EIO;
    }
    if (error) g_error_free(error);
    return result;
}

/** Accept a desktop entry or one absolute executable path, never shell syntax. */
Object<GAppInfo> app_info(const char *path)
{
    if (!path || *path != '/') return {};
    if (g_str_has_suffix(path, ".desktop")) {
        auto *entry = g_desktop_app_info_new_from_filename(path);
        return Object<GAppInfo>(entry ? G_APP_INFO(entry) : nullptr);
    }
    struct stat st;
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode) || access(path, X_OK) < 0) return {};
    std::string escaped;
    for (const char *c = path; *c; ++c) {
        escaped += *c;
        if (*c == '%') escaped += '%';
    }
    char *command = g_shell_quote(escaped.c_str());
    char *name = g_filename_display_basename(path);
    Object<GAppInfo> app(g_app_info_create_from_commandline(
        command, name, G_APP_INFO_CREATE_NONE, nullptr));
    g_free(name);
    g_free(command);
    return app;
}
}

int fileman_mime_open(const char *path)
{
    Object<GFile> file(g_file_new_for_path(path));
    auto info = content_type(file.get());
    const char *type = info ? g_file_info_get_content_type(info.get()) : nullptr;
    if (!type) return -EIO;
    Object<GAppInfo> app(g_app_info_get_default_for_type(type, FALSE));
    if (!app) return -ENOSYS;
    GList item = {file.get(), nullptr, nullptr};
    GError *error = nullptr;
    gboolean result = g_app_info_launch(app.get(), &item, nullptr, &error);
    return status(result, error);
}

int fileman_mime_application(const char *path, const char *application, bool set_default)
{
    auto app = app_info(application);
    if (!app) return -EINVAL;
    Object<GFile> file(g_file_new_for_path(path));
    GError *error = nullptr;
    gboolean result;
    if (set_default) {
        auto info = content_type(file.get());
        const char *type = info ? g_file_info_get_content_type(info.get()) : nullptr;
        if (!type) return -EIO;
        result = g_app_info_set_as_default_for_type(app.get(), type, &error);
    } else {
        GList item = {file.get(), nullptr, nullptr};
        result = g_app_info_launch(app.get(), &item, nullptr, &error);
    }
    return status(result, error);
}
