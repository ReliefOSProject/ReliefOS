/* SPDX-License-Identifier: Apache-2.0 */
#include "project_info.h"
#include "../fltk_support.h"
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Display.H>
#include <curl/curl.h>
#include <json-c/json.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <pthread.h>
#include <string>

namespace {
struct Contributors {
    std::atomic<bool> cancelled{false};
    std::atomic<bool> complete{false};
    std::string text;
};

size_t receive(char *data, size_t size, size_t count, void *context)
{
    auto &body = *static_cast<std::string *>(context);
    constexpr size_t limit = 2 * 1024 * 1024;
    if (!size || count > (limit - body.size()) / size) return 0;
    body.append(data, size * count);
    return size * count;
}

int progress(void *context, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<Contributors *>(context)->cancelled.load();
}

using Json = std::unique_ptr<json_object, decltype(&json_object_put)>;

Json parse_page(const std::string &body)
{
    std::unique_ptr<json_tokener, decltype(&json_tokener_free)> parser(
        json_tokener_new(), json_tokener_free);
    if (!parser) return {nullptr, json_object_put};
    json_tokener_set_flags(parser.get(), JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    Json page(json_tokener_parse_ex(parser.get(), body.c_str(), body.size() + 1),
              json_object_put);
    if (json_tokener_get_error(parser.get()) != json_tokener_success ||
        !json_object_is_type(page.get(), json_type_array))
        page.reset();
    return page;
}

bool append_page(json_object *page, std::string &entries)
{
    for (size_t i = 0; i < json_object_array_length(page); ++i) {
        json_object *row = json_object_array_get_idx(page, i);
        json_object *name = nullptr, *total = nullptr;
        if ((!json_object_object_get_ex(row, "login", &name) &&
             !json_object_object_get_ex(row, "name", &name)) ||
            !json_object_is_type(name, json_type_string) ||
            !json_object_object_get_ex(row, "contributions", &total) ||
            !json_object_is_type(total, json_type_int) || json_object_get_int64(total) < 0)
            return false;
        std::string label(json_object_get_string(name), json_object_get_string_len(name));
        for (char &ch : label)
            if (static_cast<unsigned char>(ch) < 32 || ch == 127) ch = ' ';
        if (label.find_first_not_of(' ') == std::string::npos)
            label = T("Anonymous contributor");
        entries += "  " + label + "  (" + std::to_string(json_object_get_int64(total)) + ")\n";
    }
    return true;
}

bool fetch_repo(CURL *curl, const char *repo, Contributors &job)
{
    job.text += std::string("\n") + repo + "\n";
    std::string entries;
    for (unsigned page = 1; page <= 20 && !job.cancelled.load(); ++page) {
        const std::string url = std::string("https://api.github.com/repos/ReliefOSProject/") +
            repo + "/contributors?anon=true&per_page=100&page=" + std::to_string(page);
        std::string body;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
        const CURLcode result = curl_easy_perform(curl);
        if (job.cancelled.load()) return false;
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        if (result != CURLE_OK || (status != 200 && status != 204)) {
            char error[160];
            if (result != CURLE_OK)
                snprintf(error, sizeof(error), "%s (%s)", T("Could not reach GitHub."),
                         curl_easy_strerror(result));
            else
                snprintf(error, sizeof(error), T("GitHub API returned HTTP %ld."), status);
            job.text += std::string("  ") + error + "\n";
            return false;
        }
        if (status != 204) {
            auto records = parse_page(body);
            if (!records || !append_page(records.get(), entries)) {
                job.text += std::string("  ") + T("Invalid contributor data from GitHub.") + "\n";
                return false;
            }
            if (json_object_array_length(records.get()) >= 100) continue;
        }
        job.text += entries.empty() ? std::string("  ") + T("No contributors returned.") + "\n"
                                   : entries;
        return true;
    }
    job.text += std::string("  ") + T("Could not finish loading contributors.") + "\n";
    return false;
}

void *load(void *context)
{
    std::unique_ptr<std::shared_ptr<Contributors>> owner(
        static_cast<std::shared_ptr<Contributors> *>(context));
    auto &job = **owner;
    // Keep libcurl initialized while a cancelled worker finishes outside the UI.
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(
        initialized == CURLE_OK ? curl_easy_init() : nullptr, curl_easy_cleanup);
    if (curl) {
        curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 10L);
        curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "ReliefOS-Contributors/1.0");
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, progress);
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &job);
        job.text = T("GitHub contributors (commit counts)");
        job.text += '\n';
        fetch_repo(curl.get(), "ReliefOS", job);
        if (!job.cancelled.load()) fetch_repo(curl.get(), "ReliefNT", job);
    } else {
        job.text = T("Could not start the GitHub request.");
    }
    job.complete.store(true, std::memory_order_release);
    return nullptr;
}

class ProjectInfo : public Fl_Double_Window {
    Fl_Text_Buffer license_, contributors_;
    Fl_Tabs *tabs_;
    Fl_Group *credits_tab_;
    Fl_Text_Display *license_view_, *credits_view_;
    Fl_Button *retry_;
    std::shared_ptr<Contributors> request_;

    void refresh()
    {
        request_ = std::make_shared<Contributors>();
        retry_->deactivate();
        contributors_.text(T("Loading contributors from GitHub…"));
        credits_view_->scroll(0, 0);
        auto context = std::make_unique<std::shared_ptr<Contributors>>(request_);
        pthread_attr_t attributes;
        int error = pthread_attr_init(&attributes);
        if (!error) {
            error = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
            if (!error) {
                pthread_t thread;
                auto *argument = context.release();
                error = pthread_create(&thread, &attributes, load, argument);
                if (error) context.reset(argument);
            }
            pthread_attr_destroy(&attributes);
        }
        if (error) {
            contributors_.text(T("Could not start the GitHub request."));
            retry_->activate();
            return;
        }
        Fl::add_timeout(.08, poll, this);
    }

    static void poll(void *context)
    {
        auto &window = *static_cast<ProjectInfo *>(context);
        const auto &job = *window.request_;
        if (job.complete.load(std::memory_order_acquire)) {
            window.contributors_.text(job.text.c_str());
            window.retry_->activate();
        } else {
            Fl::repeat_timeout(.08, poll, context);
        }
    }

public:
    ProjectInfo(int width, int height, const char *path)
        : Fl_Double_Window(width, height, T("License and contributors"))
    {
        tabs_ = new Fl_Tabs(12, 12, width - 24, height - 68);
        auto *license_tab = new Fl_Group(12, 44, width - 24, height - 100,
                                        "Apache License 2.0");
        license_view_ = new Fl_Text_Display(12, 44, width - 24, height - 100);
        license_tab->end();
        credits_tab_ = new Fl_Group(12, 44, width - 24, height - 100, T("Contributors"));
        credits_view_ = new Fl_Text_Display(12, 44, width - 24, height - 100);
        credits_tab_->end();
        tabs_->end();
        retry_ = new Fl_Button(12, height - 44, 152, 32, T("Refresh list"));
        auto *close = new Fl_Button(width - 112, height - 44, 100, 32, T("Close"));

        if (license_.loadfile(path))
            license_.text(T("The installed Apache License text could not be opened."));
        license_view_->buffer(&license_);
        license_view_->textfont(FL_COURIER);
        license_view_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
        credits_view_->buffer(&contributors_);
        credits_view_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
        credits_tab_->hide();
        retry_->hide();
        tabs_->callback([](Fl_Widget *, void *data) {
            auto &window = *static_cast<ProjectInfo *>(data);
            if (window.tabs_->value() == window.credits_tab_) {
                window.retry_->show();
                if (!window.request_) window.refresh();
            } else window.retry_->hide();
        }, this);
        retry_->callback([](Fl_Widget *, void *data) {
            static_cast<ProjectInfo *>(data)->refresh();
        }, this);
        close->callback([](Fl_Widget *button, void *) { button->window()->hide(); });
        end();
        set_modal();
        reliefos_fltk::style(this);
    }

    ~ProjectInfo() override
    {
        Fl::remove_timeout(poll, this);
        if (request_) request_->cancelled.store(true);
        license_view_->buffer(nullptr);
        credits_view_->buffer(nullptr);
    }
};
}

void show_project_info(Fl_Widget *button, void *license_path)
{
    auto *parent = button->window();
    const int screen = parent->screen_num();
    int x, y, width, height;
    Fl::screen_work_area(x, y, width, height, screen);
    Fl_Group::current(nullptr);
    ProjectInfo info(std::min(780, width - 24), std::min(550, height - 46),
                     static_cast<const char *>(license_path));
    info.position(x + (width - info.w()) / 2, y + (height - info.h()) / 2);
    info.show();
    while (info.shown()) Fl::wait();
}
