/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFMIND_HISTORY_H
#define RELIEFMIND_HISTORY_H

#include "assessment.h"
#include <cstdint>

struct sqlite3;

namespace mind {
struct Record {
    int64_t id;
    int64_t timestamp;
    const Scale *scale;
    Language language;
    std::vector<int> scores;
};

class History {
public:
    History() = default;
    ~History();
    History(const History &) = delete;
    History &operator=(const History &) = delete;
    bool open();
    bool add(const Scale &scale, Language lang, const std::vector<int> &scores);
    bool load(std::vector<Record> &records);
    bool erase(int64_t id);
    bool clear();
private:
    sqlite3 *db_ = nullptr;
};
} // namespace mind
#endif
