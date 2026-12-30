/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFMIND_ASSESSMENT_H
#define RELIEFMIND_ASSESSMENT_H

#include <string>
#include <vector>

namespace mind {
enum Language { english, chinese, japanese };
struct Text {
    const char *en;
    const char *zh;
    const char *ja;
    const char *get(Language lang) const { return lang == chinese ? zh : lang == japanese ? ja : en; }
};

enum class ScaleId { phq9, gad7, dass21, pcl5, phq15, sds, bdi2, scl90r, mdq, hcl32, ybocs, psqi, asrs };
enum class Entry { questionnaire, external };
struct Scale {
    ScaleId id;
    const char *code;
    Text name;
    Text instructions;
    const char *source;
    const char *credit;
    Entry entry;
    int items;
    int choices;
    const Text *questions;
    const Text *options;
};
struct Prompt {
    Text text;
    const Text *options;
    int choices;
    Text instruction;
};
struct Result {
    std::vector<int> scores;
    // Responses shown in the current result only, outside its stored scores.
    bool safety_followup = false;
    int functional_impact = -1;
};
extern const std::vector<Scale> scales;
const Scale *find_scale(const char *code);
Prompt prompt(const Scale &scale, int item);
bool requires_impact(const Scale &scale, const std::vector<int> &answers);
bool score(const Scale &scale, const std::vector<int> &answers, Result &result);
std::string describe(const Scale &scale, const std::vector<int> &scores, Language lang);
} // namespace mind
#endif
