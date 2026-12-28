/* SPDX-License-Identifier: Apache-2.0 */
#include "history.h"

#include <charconv>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mind {
namespace {
class Statement {
public:
    Statement(sqlite3 *db, const char *sql)
    {
        if (db) sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr);
    }
    ~Statement() { sqlite3_finalize(stmt); }
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;
    sqlite3_stmt *stmt = nullptr;
};

bool private_dir(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 0077);
}

bool private_file(const char *path)
{
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    struct stat st;
    const bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid()
        && st.st_nlink == 1 && !(st.st_mode & 0077);
    return close(fd) == 0 && ok;
}

std::vector<int> decode_scores(const unsigned char *value)
{
    if (!value) return {};
    const auto *first = reinterpret_cast<const char *>(value);
    const auto *last = first + std::strlen(first);
    std::vector<int> scores;
    while (first < last && scores.size() < 5) {
        int number;
        const auto decoded = std::from_chars(first, last, number);
        if (decoded.ec != std::errc{} || number < -1 || number > 10000) return {};
        scores.push_back(number);
        if (decoded.ptr == last) return scores;
        if (*decoded.ptr != ',') return {};
        first = decoded.ptr + 1;
    }
    return {};
}
}

History::~History()
{
    sqlite3_close(db_);
}

bool History::open()
{
    if (db_) return true;
    const char *state = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    std::filesystem::path base;
    if (state && *state == '/') base = state;
    else if (home && *home == '/') base = std::filesystem::path(home) / ".local/state";
    else return false;

    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    if (ec) return false;
    const auto directory = base / "reliefmind";
    if ((mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) || !private_dir(directory.c_str())) return false;

    const auto path = directory / "history.sqlite3";
    if (!private_file(path.c_str())) return false;
    if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOFOLLOW, nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(db_, 500);
        constexpr char setup[] = "PRAGMA journal_mode=DELETE; PRAGMA secure_delete=ON; PRAGMA temp_store=MEMORY;"
            "CREATE TABLE IF NOT EXISTS results (id INTEGER PRIMARY KEY, date INTEGER NOT NULL,"
            " scale TEXT NOT NULL, language INTEGER NOT NULL, scores TEXT NOT NULL);";
        if (sqlite3_exec(db_, setup, nullptr, nullptr, nullptr) == SQLITE_OK) return true;
    }
    sqlite3_close(db_);
    db_ = nullptr;
    return false;
}

bool History::add(const Scale &scale, Language lang, const std::vector<int> &scores)
{
    std::string encoded;
    for (int value : scores) {
        if (!encoded.empty()) encoded += ',';
        encoded += std::to_string(value);
    }
    Statement insert(db_, "INSERT INTO results(date,scale,language,scores) VALUES(strftime('%s','now'),?,?,?);");
    return insert.stmt
        && sqlite3_bind_text(insert.stmt, 1, scale.code, -1, SQLITE_STATIC) == SQLITE_OK
        && sqlite3_bind_int(insert.stmt, 2, lang) == SQLITE_OK
        && sqlite3_bind_text(insert.stmt, 3, encoded.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK
        && sqlite3_step(insert.stmt) == SQLITE_DONE;
}

bool History::load(std::vector<Record> &records)
{
    records.clear();
    Statement query(db_, "SELECT id,date,scale,language,scores FROM results ORDER BY id DESC LIMIT 200;");
    if (!query.stmt) return false;
    int status;
    while ((status = sqlite3_step(query.stmt)) == SQLITE_ROW) {
        const auto *code = reinterpret_cast<const char *>(sqlite3_column_text(query.stmt, 2));
        const int lang = sqlite3_column_int(query.stmt, 3);
        auto scores = decode_scores(sqlite3_column_text(query.stmt, 4));
        const auto *scale = code ? find_scale(code) : nullptr;
        if (scale && lang >= english && lang <= japanese && !describe(*scale, scores, english).empty())
            records.push_back({sqlite3_column_int64(query.stmt, 0), sqlite3_column_int64(query.stmt, 1),
                               scale, static_cast<Language>(lang), std::move(scores)});
    }
    return status == SQLITE_DONE;
}

bool History::erase(int64_t id)
{
    Statement remove(db_, "DELETE FROM results WHERE id=?;");
    return remove.stmt
        && sqlite3_bind_int64(remove.stmt, 1, id) == SQLITE_OK
        && sqlite3_step(remove.stmt) == SQLITE_DONE;
}

bool History::clear()
{
    return db_ && sqlite3_exec(db_, "DELETE FROM results;", nullptr, nullptr, nullptr) == SQLITE_OK;
}
} // namespace mind
