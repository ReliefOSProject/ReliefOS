/* SPDX-License-Identifier: Apache-2.0 */
#include "assessment.h"

#include <algorithm>
#include <cstring>
#include <numeric>

namespace mind {

const Scale *find_scale(const char *code)
{
    for (const auto &scale : scales)
        if (std::strcmp(scale.code, code) == 0) return &scale;
    return nullptr;
}

bool requires_impact(const Scale &scale, const std::vector<int> &answers)
{
    return (scale.id == ScaleId::phq9 || scale.id == ScaleId::gad7)
        && answers.size() >= static_cast<size_t>(scale.items)
        && std::any_of(answers.begin(), answers.begin() + scale.items, [](int value) { return value > 0; });
}

bool score(const Scale &scale, const std::vector<int> &answers, Result &result)
{
    result = {};
    const int expected = scale.items + requires_impact(scale, answers);
    if (answers.size() < static_cast<size_t>(expected)) return false;
    for (int item = 0; item < expected; ++item)
        if (answers[item] < 0 || answers[item] >= prompt(scale, item).choices) return false;
    if (expected > scale.items) result.functional_impact = answers[scale.items];

    const auto first = answers.begin();
    const int total = std::accumulate(first, first + scale.items, 0);
    switch (scale.id) {
    case ScaleId::phq9:
        result.scores = {total};
        result.safety_followup = answers[8] > 0;
        break;
    case ScaleId::gad7:
    case ScaleId::bdi2:
    case ScaleId::hcl32:
    case ScaleId::psqi:
        result.scores = {total};
        break;
    case ScaleId::phq15: {
        const bool menstrual_item_skipped = answers[3] == 3;
        const int adjusted = total - (menstrual_item_skipped ? 3 : 0)
            - (answers[13] == 3) - (answers[14] == 3);
        result.scores = {adjusted, menstrual_item_skipped ? 28 : 30};
        break;
    }
    case ScaleId::dass21: {
        constexpr int groups[][7] = {{3, 5, 10, 13, 16, 17, 21}, {2, 4, 7, 9, 15, 19, 20}, {1, 6, 8, 11, 12, 14, 18}};
        for (const auto &group : groups) {
            int subscore = 0;
            for (int item : group) subscore += answers[item - 1];
            result.scores.push_back(2 * subscore);
        }
        break;
    }
    case ScaleId::pcl5:
        result.scores = {total, std::accumulate(first, first + 5, 0), std::accumulate(first + 5, first + 7, 0),
                         std::accumulate(first + 7, first + 14, 0), total - std::accumulate(first, first + 14, 0)};
        break;
    case ScaleId::sds: {
        constexpr int inverted[] = {2, 5, 6, 11, 12, 14, 16, 17, 18, 20};
        int raw = total + scale.items;
        for (int item : inverted) raw += 3 - 2 * answers[item - 1];
        result.scores = {raw, 125 * raw}; // raw × 100 / 80, in hundredths
        break;
    }
    case ScaleId::scl90r: {
        const int positive = static_cast<int>(std::count_if(first, first + scale.items, [](int value) { return value > 0; }));
        result.scores = {(total * 100 + scale.items / 2) / scale.items, positive,
                         positive > 0 ? (total * 100 + positive / 2) / positive : -1};
        break;
    }
    case ScaleId::mdq: {
        const int endorsed = std::accumulate(first, first + 13, 0);
        result.scores = {endorsed, endorsed >= 7 && answers[13] == 1 && answers[14] >= 2};
        break;
    }
    case ScaleId::ybocs: {
        const int obsessions = std::accumulate(first, first + 5, 0);
        result.scores = {total, obsessions, total - obsessions};
        break;
    }
    case ScaleId::asrs: {
        int endorsed = 0;
        for (int item = 0; item < 6; ++item) endorsed += answers[item] >= (item < 3 ? 2 : 3);
        result.scores = {endorsed};
        break;
    }
    }
    return true;
}

namespace {
constexpr Text minimal = {"Minimal", "极轻", "ごく軽度"};
constexpr Text mild = {"Mild", "轻度", "軽度"};
constexpr Text moderate = {"Moderate", "中度", "中等度"};
constexpr Text severe = {"Severe", "重度", "重度"};
constexpr Text positive = {"Meets the screening rule", "达到筛查判据", "スクリーニング基準を満たす"};
constexpr Text negative = {"Below the screening rule", "未达到筛查判据", "スクリーニング基準未満"};

std::string fraction(int value, int max)
{
    return std::to_string(value) + " / " + std::to_string(max);
}

std::string decimal(int value)
{
    const int remainder = value % 100;
    return std::to_string(value / 100) + (remainder < 10 ? ".0" : ".") + std::to_string(remainder);
}
}

std::string describe(const Scale &scale, const std::vector<int> &values, Language lang)
{
    if (values.empty()) return {};
    const int total = values[0];
    switch (scale.id) {
    case ScaleId::phq9: {
        const Text moderately_severe = {"Moderately severe", "中重度", "中等度から重度"};
        const auto level = total >= 20 ? severe : total >= 15 ? moderately_severe
            : total >= 10 ? moderate : total >= 5 ? mild : minimal;
        return fraction(total, 27) + "  ·  " + level.get(lang);
    }
    case ScaleId::gad7: {
        const auto level = total >= 15 ? severe : total >= 10 ? moderate : total >= 5 ? mild : minimal;
        return fraction(total, 21) + "  ·  " + level.get(lang);
    }
    case ScaleId::phq15:
        if (values.size() == 2) return fraction(total, values[1]);
        break;
    case ScaleId::dass21:
        if (values.size() == 3) {
            const Text labels[] = {{"Depression", "抑郁", "抑うつ"}, {"Anxiety", "焦虑", "不安"}, {"Stress", "压力", "ストレス"}};
            std::string summary;
            for (int index = 0; index < 3; ++index)
                summary += (index ? "\n" : "") + std::string(labels[index].get(lang)) + "   " + fraction(values[index], 42);
            return summary;
        }
        break;
    case ScaleId::pcl5:
        if (values.size() == 5) return fraction(total, 80) + "\nB  " + fraction(values[1], 20)
            + "    C  " + fraction(values[2], 8) + "    D  " + fraction(values[3], 28) + "    E  " + fraction(values[4], 24);
        break;
    case ScaleId::sds:
        if (values.size() == 2) {
            const Text raw = {"Raw score", "原始分", "粗点"};
            const Text index = {"Index", "指数", "指数"};
            return std::string(raw.get(lang)) + "   " + fraction(total, 80) + "\n" + index.get(lang) + "   " + decimal(values[1]);
        }
        break;
    case ScaleId::bdi2:
        return fraction(total, 63);
    case ScaleId::scl90r:
        if (values.size() == 3)
            return "GSI   " + decimal(total) + "\nPST   " + fraction(values[1], 90) + "\nPSDI   "
                + (values[2] >= 0 ? decimal(values[2]) : "—");
        break;
    case ScaleId::mdq:
        if (values.size() == 2) return fraction(total, 13) + "\n" + (values[1] ? positive : negative).get(lang);
        break;
    case ScaleId::hcl32:
        return fraction(total, 32);
    case ScaleId::ybocs:
        if (values.size() == 3) {
            const Text obs = {"Obsessions", "强迫观念", "強迫観念"};
            const Text comp = {"Compulsions", "强迫行为", "強迫行為"};
            return fraction(total, 40) + "\n" + obs.get(lang) + "   " + fraction(values[1], 20)
                + "\n" + comp.get(lang) + "   " + fraction(values[2], 20);
        }
        break;
    case ScaleId::psqi:
        return fraction(total, 21);
    case ScaleId::asrs: {
        const Text part_a = {"Part A", "A 部分", "A部"};
        return std::string(part_a.get(lang)) + "   " + fraction(total, 6) + "\n" + (total >= 4 ? positive : negative).get(lang);
    }
    }
    return {};
}

} // namespace mind
