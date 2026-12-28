/* SPDX-License-Identifier: Apache-2.0 */
#include "assessment.h"
#include "history.h"

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <sys/stat.h>
#include <utility>

using namespace mind;

int main(int argc, char **argv)
{
    assert(argc == 2);
    std::set<std::string> codes;
    assert(scales.size() == 13);
    for (const auto &scale : scales) {
        assert(codes.insert(scale.code).second);
        assert(find_scale(scale.code) == &scale);
        assert(scale.source && std::string(scale.source).find("https://") == 0);
        for (Language lang : {english, chinese, japanese}) {
            assert(*scale.name.get(lang));
            for (int item = 0; item < scale.items; ++item) {
                const auto q = prompt(scale, item);
                assert(*q.text.get(lang) && *q.instruction.get(lang));
                assert(q.choices >= 2 && q.choices <= 5);
                for (int choice = 0; choice < q.choices; ++choice) assert(*q.options[choice].get(lang));
            }
        }
        Result result;
        std::vector<int> values(scale.items + 1, -1);
        assert(!score(scale, values, result));
        std::fill(values.begin(), values.end(), 0);
        assert(score(scale, values, result));
        values[0] = prompt(scale, 0).choices;
        assert(!score(scale, values, result));
    }

    const auto check = [](const char *code, const std::vector<int> &values, const std::vector<int> &expected,
                          bool safety = false) {
        Result result;
        const auto *scale = find_scale(code);
        assert(scale && score(*scale, values, result));
        assert(result.scores == expected && result.safety_followup == safety);
    };
    auto phq = std::vector<int>(9, 3);
    Result incomplete;
    assert(!score(*find_scale("PHQ-9"), phq, incomplete));
    phq.push_back(2); // Functional impact is recorded during the form only.
    check("PHQ-9", phq, {27}, true);
    assert(score(*find_scale("PHQ-9"), phq, incomplete) && incomplete.functional_impact == 2);
    check("GAD-7", std::vector<int>(8, 3), {21});
    assert(describe(*find_scale("GAD-7"), {15}, english).find("Severe") != std::string::npos);

    auto somatic = std::vector<int>(15, 2);
    somatic[13] = somatic[14] = 3;
    check("PHQ-15", somatic, {30, 30});
    somatic[3] = 3;
    check("PHQ-15", somatic, {28, 28});

    auto dass = std::vector<int>(21, 3);
    check("DASS-21", dass, {42, 42, 42});
    dass.assign(21, 0);
    dass[2] = 3;
    dass[1] = 2;
    dass[13] = 1;
    check("DASS-21", dass, {6, 4, 2});
    check("PCL-5", std::vector<int>(20, 4), {80, 20, 8, 28, 24});

    auto zung = std::vector<int>(20, 3);
    for (int item : {2, 5, 6, 11, 12, 14, 16, 17, 18, 20}) zung[item - 1] = 0;
    check("SDS", zung, {80, 10000});
    for (int &choice : zung) choice = 3 - choice;
    check("SDS", zung, {20, 2500});
    check("BDI-II", std::vector<int>(21, 3), {63});
    check("HCL-32", std::vector<int>(32, 1), {32});
    check("Y-BOCS", {4, 4, 4, 4, 4, 1, 1, 1, 1, 1}, {25, 20, 5});
    check("PSQI", std::vector<int>(7, 3), {21});

    auto scl = std::vector<int>(90, 0);
    check("SCL-90-R", scl, {0, 0, -1});
    scl[1] = 3;
    scl[2] = 4;
    check("SCL-90-R", scl, {8, 2, 350});

    auto mdq = std::vector<int>(15, 0);
    std::fill_n(mdq.begin(), 7, 1);
    mdq[13] = 1;
    mdq[14] = 2;
    check("MDQ", mdq, {7, 1});
    mdq[13] = 0;
    check("MDQ", mdq, {7, 0});
    mdq[13] = 1;
    mdq[14] = 1;
    check("MDQ", mdq, {7, 0});

    auto asrs = std::vector<int>(18, 4);
    std::fill_n(asrs.begin(), 6, 2);
    check("ASRS-v1.1", asrs, {3});
    asrs[3] = 3;
    check("ASRS-v1.1", asrs, {4});

    assert(setenv("XDG_STATE_HOME", argv[1], 1) == 0);
    std::vector<Record> records;
    const auto *scale = find_scale("PHQ-9");
    {
        History history;
        assert(history.open() && history.add(*scale, chinese, {19}));
        assert(history.add(*find_scale("DASS-21"), japanese, {42, 4, 2}));
    }
    const auto state = std::filesystem::path(argv[1]) / "reliefmind";
    struct stat st {};
    assert(stat(state.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);
    assert(stat((state / "history.sqlite3").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    History history;
    assert(history.open() && history.load(records) && records.size() == 2);
    assert(records[0].language == japanese && records[1].scale == scale && records[1].scores == std::vector<int>{19});
    assert(history.erase(records[0].id));
    assert(history.load(records) && records.size() == 1);
    assert(history.clear() && history.load(records) && records.empty());

    const auto bad = state.parent_path() / "bad";
    std::filesystem::create_directories(bad);
    std::filesystem::create_directory_symlink(state, bad / "reliefmind");
    assert(setenv("XDG_STATE_HOME", bad.c_str(), 1) == 0);
    History rejected;
    assert(!rejected.open());
}
