/* SPDX-License-Identifier: Apache-2.0 */
#include "assessment.h"
#include "history.h"
#include "../fltk_icons.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Round_Button.H>
#include <FL/filename.H>
#include <FL/fl_ask.H>
#include <algorithm>
#include <array>
#include <clocale>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/stat.h>

namespace {
using namespace mind;
constexpr Fl_Color background = 0xf2f6f800;
constexpr Fl_Color paper = 0xffffff00;
constexpr Fl_Color navy = 0x14374a00;
constexpr Fl_Color ink = 0x18354400;
constexpr Fl_Color secondary = 0x526c7900;
constexpr Fl_Color teal = 0x00696300;
constexpr Fl_Color light_teal = 0xdef2ed00;
constexpr Fl_Color warm = 0x903e1d00;
constexpr const char *language_names[] = {"English", "简体中文", "日本語"};
constexpr Text safety = {
    "Your answer mentions thoughts of death or self-harm. Please reach out to someone you trust and a mental health professional. If you may act on those thoughts or are in immediate danger, contact your local emergency service now.",
    "你的回答提到了死亡或自伤的想法。请与信任的人和心理健康专业人员联系。如果你可能付诸行动或正处于紧急危险，请立即联系当地急救服务。",
    "死や自傷についての考えが回答に含まれています。信頼できる人や心の健康の専門家に相談してください。行動に移しそうなときや差し迫った危険があるときは、すぐに地域の緊急窓口に連絡してください。"
};
constexpr Text disclaimer = {
    "Scores are for screening or reference. A qualified professional can interpret them in context.",
    "分数用于筛查或参考，具体含义请由专业人员结合实际情况判断。",
    "得点はスクリーニングや参考用です。解釈は状況をふまえて専門家に相談してください。"
};
constexpr Text translation_note = {
    "English source form",
    "ReliefOS 简体中文译文仅供参考，临床评估请使用正式量表",
    "ReliefOS の日本語訳は参考用です。臨床評価には正式な尺度を使用してください"
};

class MindWindow : public Fl_Double_Window {
public:
    explicit MindWindow(Language lang);
    void resize(int x, int y, int w, int h) override;
private:
    enum class View { overview, questions, result, history };
    Language lang_;
    View view_ = View::overview;
    const Scale *scale_ = &scales.front();
    int item_ = 0;
    std::vector<int> answers_;
    Result result_;
    History store_;
    std::vector<Record> records_;
    bool store_ok_ = false;
    bool saved_ = false;

    Fl_Box *sidebar_, *brand_, *directory_label_, *panel_, *notice_panel_;
    Fl_Box *eyebrow_, *heading_, *subheading_, *body_, *credit_, *notice_, *status_;
    Fl_Hold_Browser *directory_, *recent_;
    Fl_Choice *language_;
    Fl_Progress *progress_;
    Fl_Button *back_, *primary_, *source_, *history_, *erase_, *clear_;
    std::array<Fl_Round_Button *, 5> choices_;

    const char *tr(Text text) const { return text.get(lang_); }
    void label(Fl_Widget *widget, Text text) { widget->copy_label(tr(text)); }
    void layout();
    void refresh();
    void show_overview();
    void show_question();
    void show_result();
    void show_history();
    void show_record();
    void read_history();
    void select_scale();
    void choose_answer(Fl_Widget *widget);
    void previous();
    void advance();
    void open_source();
    void delete_record(bool all);
    bool confirm_discard();
    int item_count() const { return scale_->items + requires_impact(*scale_, answers_); }
};

MindWindow::MindWindow(Language lang) : Fl_Double_Window(1060, 775, "ReliefMind"), lang_(lang)
{
    xclass("reliefos-reliefmind");
    color(background);
    auto box = [](Fl_Color color, int size, bool bold = false) {
        auto *widget = new Fl_Box(0, 0, 1, 1);
        widget->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
        widget->labelcolor(color);
        widget->labelsize(size);
        if (bold) widget->labelfont(FL_HELVETICA_BOLD);
        return widget;
    };
    auto surface = [&](Fl_Color color) {
        auto *widget = box(color, 14);
        widget->box(FL_FLAT_BOX);
        widget->color(color);
        return widget;
    };
    auto button = [](bool accent) {
        auto *widget = new Fl_Button(0, 0, 1, 1);
        widget->labelsize(15);
        widget->color(accent ? light_teal : paper);
        widget->labelcolor(accent ? teal : ink);
        return widget;
    };
    sidebar_ = surface(navy);
    brand_ = box(paper, 27, true);
    brand_->label("ReliefMind");
    directory_label_ = box(0xc8dfe800, 15, true);
    directory_ = new Fl_Hold_Browser(0, 0, 1, 1);
    directory_->box(FL_FLAT_BOX);
    directory_->color(navy);
    directory_->selection_color(teal);
    directory_->textcolor(paper);
    directory_->textsize(17);
    directory_->has_scrollbar(Fl_Browser_::VERTICAL);
    for (const auto &scale : scales) directory_->add(scale.code);
    directory_->select(1);

    language_ = new Fl_Choice(0, 0, 1, 1);
    language_->textsize(15);
    for (const char *language : language_names) language_->add(language);
    language_->value(lang);
    history_ = button(false);
    panel_ = surface(paper);
    eyebrow_ = box(teal, 15, true);
    heading_ = box(ink, 36, true);
    subheading_ = box(secondary, 16);
    subheading_->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_WRAP);
    body_ = box(ink, 19, true);
    body_->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_WRAP);
    credit_ = box(secondary, 14);
    credit_->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_BOTTOM | FL_ALIGN_WRAP);
    progress_ = new Fl_Progress(0, 0, 1, 1);
    progress_->box(FL_FLAT_BOX);
    progress_->color(background);
    progress_->selection_color(teal);
    progress_->minimum(0);
    progress_->maximum(1);

    for (auto &choice : choices_) {
        choice = new Fl_Round_Button(0, 0, 1, 1);
        choice->box(FL_FLAT_BOX);
        choice->down_box(FL_ROUND_DOWN_BOX);
        choice->color(background);
        choice->selection_color(teal);
        choice->labelcolor(ink);
        choice->labelsize(15);
        choice->type(FL_RADIO_BUTTON);
        choice->callback([](Fl_Widget *w, void *p) { static_cast<MindWindow *>(p)->choose_answer(w); }, this);
    }

    recent_ = new Fl_Hold_Browser(0, 0, 1, 1);
    recent_->textsize(15);
    recent_->color(background);
    recent_->selection_color(light_teal);
    recent_->format_char('\0');
    recent_->has_scrollbar(Fl_Browser_::VERTICAL);

    notice_panel_ = surface(light_teal);
    notice_ = box(teal, 14);
    status_ = box(secondary, 14);
    back_ = button(false);
    primary_ = button(true);
    source_ = button(false);
    erase_ = button(false);
    clear_ = button(false);

    directory_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->select_scale(); }, this);
    language_->callback([](Fl_Widget *w, void *p) {
        auto &app = *static_cast<MindWindow *>(p);
        app.lang_ = static_cast<Language>(static_cast<Fl_Choice *>(w)->value());
        app.refresh();
    }, this);
    history_->callback([](Fl_Widget *, void *p) {
        auto &app = *static_cast<MindWindow *>(p);
        if (!app.confirm_discard()) return;
        app.answers_.clear();
        if (app.view_ == View::history) app.view_ = View::overview;
        else {
            app.view_ = View::history;
            app.read_history();
        }
        app.refresh();
    }, this);
    recent_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->show_record(); }, this);
    back_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->previous(); }, this);
    primary_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->advance(); }, this);
    source_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->open_source(); }, this);
    erase_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->delete_record(false); }, this);
    clear_->callback([](Fl_Widget *, void *p) { static_cast<MindWindow *>(p)->delete_record(true); }, this);
    callback([](Fl_Widget *, void *p) {
        auto &app = *static_cast<MindWindow *>(p);
        if (app.confirm_discard()) app.hide();
    }, this);
    end();
    size_range(800, 660);
    refresh();
}

void MindWindow::resize(int x, int y, int w, int h)
{
    Fl_Double_Window::resize(x, y, w, h);
    layout();
}

void MindWindow::layout()
{
    constexpr int rail = 205;
    const int left = rail + 24, right = w() - 24;
    const int x = left + 25, width = right - x - 25;
    const int buttons = h() - 62;
    const int compact = std::max(0, 732 - h());
    const int panel_top = 79 - compact / 4;
    const int list_top = 257 - 2 * compact / 3;
    const bool narrow = width < 570;
    sidebar_->resize(0, 0, rail, h());
    brand_->resize(22, 32, rail - 34, 37);
    directory_label_->resize(24, 110, rail - 40, 24);
    directory_->resize(21, 146, rail - 42, h() - 170);
    history_->resize(right - 266, 23, 128, 36);
    language_->resize(right - 123, 23, 123, 36);
    panel_->resize(left, panel_top, right - left, h() - panel_top - 78);
    eyebrow_->resize(x, panel_top + 22 - compact / 12, width, 23);
    heading_->resize(x, 133 - compact / 2, width, 57);
    subheading_->labelsize(narrow ? 14 : 16);
    subheading_->resize(x, 200 - 2 * compact / 3, width, 63);
    body_->labelsize(narrow ? 16 : 19);
    body_->resize(x, 275 - 3 * compact / 4, width, view_ == View::questions ? 111 - compact / 6 : 150);
    progress_->resize(x, 266 - 3 * compact / 4, width, 4);
    recent_->resize(x, list_top, width, h() - list_top - 275);
    if (view_ == View::history) body_->resize(x, h() - 265, width, 87);
    credit_->resize(x, h() - 227, width, 45);
    for (size_t i = 0; i < choices_.size(); ++i) {
        choices_[i]->labelsize(narrow ? 14 : 15);
        choices_[i]->resize(x, 390 - compact + static_cast<int>(i) * 33, width, 30);
    }
    notice_panel_->resize(x, h() - 170, width, 79);
    notice_->labelsize(narrow ? 13 : 14);
    notice_->resize(x + 12, h() - 168, width - 24, 75);
    status_->resize(left, 23, std::max(1, right - left - 284), 36);
    back_->resize(left, buttons, 114, 40);
    source_->resize(left + 126, buttons, 144, 40);
    primary_->resize(right - 151, buttons, 151, 40);
    erase_->resize(left, buttons, 153, 40);
    clear_->resize(right - 151, buttons, 151, 40);
}

void MindWindow::refresh()
{
    label(directory_label_, {"Questionnaires", "量表目录", "尺度一覧"});
    label(history_, view_ == View::history ? Text{"Questionnaires", "量表目录", "尺度一覧"}
                                          : Text{"History", "测评记录", "得点履歴"});
    label(source_, {"Open source form", "打开量表来源", "原典を開く"});
    label(status_, {"On-device assessment", "本机测评", "端末内で評価"});
    notice_->labelcolor(teal);
    for (Fl_Widget *widget : {static_cast<Fl_Widget *>(back_), static_cast<Fl_Widget *>(primary_),
           static_cast<Fl_Widget *>(source_), static_cast<Fl_Widget *>(erase_), static_cast<Fl_Widget *>(clear_),
           static_cast<Fl_Widget *>(recent_), static_cast<Fl_Widget *>(progress_)}) widget->hide();
    if (view_ != View::questions)
        for (auto *choice : choices_) choice->hide();
    credit_->hide();
    if (view_ == View::questions) language_->deactivate();
    else language_->activate();
    switch (view_) {
    case View::overview: show_overview(); break;
    case View::questions: show_question(); break;
    case View::result: show_result(); break;
    case View::history: show_history(); break;
    }
    layout();
    redraw();
}

void MindWindow::show_overview()
{
    const bool embedded = scale_->entry == Entry::questionnaire;
    label(eyebrow_, embedded ? Text{"IN-APP QUESTIONNAIRE", "内置问卷", "アプリ内質問票"}
                            : Text{"MANUAL SCORING", "手工计分", "手入力で採点"});
    heading_->copy_label(scale_->code);
    subheading_->copy_label(scale_->name.get(lang_));
    std::string instructions = scale_->instructions.get(lang_);
    if (embedded && scale_->id == ScaleId::pcl5)
        instructions += std::string("\n\n") + tr({"Intended for qualified health professionals and researchers.",
            "原版面向具备资质的健康专业人员及研究者。", "原版は有資格の医療専門職・研究者向けです。"});
    body_->copy_label(instructions.c_str());
    credit_->copy_label(scale_->credit);
    credit_->show();
    std::string footer = tr(embedded ? translation_note : Text{
        "Open the source to get the official form and instructions.",
        "请从来源获取正式题本与说明。", "出典から正規の質問票と手引きを入手してください。"});
    footer += std::string("\n") + tr(disclaimer);
    notice_->copy_label(footer.c_str());
    source_->show();
    label(primary_, embedded ? Text{"Begin", "开始答题", "回答を始める"} : Text{"Enter scores", "开始录入", "入力を始める"});
    primary_->activate();
    primary_->show();
}

void MindWindow::show_question()
{
    const auto current = prompt(*scale_, item_);
    const int answered = static_cast<int>(std::count_if(answers_.begin(), answers_.begin() + item_count(),
        [](int v) { return v >= 0; }));
    const Text question = scale_->entry == Entry::questionnaire ? Text{"Question", "题目", "項目"} : Text{"Entry", "录入项", "入力項目"};
    const auto indicator = std::string(tr(question)) + "  " + std::to_string(item_ + 1) + " / " + std::to_string(item_count());
    eyebrow_->copy_label(indicator.c_str());
    heading_->copy_label(scale_->code);
    subheading_->copy_label(current.instruction.get(lang_));
    body_->copy_label(current.text.get(lang_));
    progress_->value(static_cast<float>(answered) / item_count());
    progress_->show();
    for (int i = 0; i < static_cast<int>(choices_.size()); ++i) {
        auto *choice = choices_[i];
        if (i >= current.choices) {
            choice->hide();
            continue;
        }
        choice->copy_label(current.options[i].get(lang_));
        choice->color(answers_[item_] == i ? light_teal : background);
        choice->value(answers_[item_] == i);
        choice->shortcut(FL_ALT | ('1' + i));
        choice->show();
    }
    if (scale_->id == ScaleId::phq9 && item_ == 8 && answers_[8] > 0) {
        notice_->labelcolor(warm);
        label(notice_, safety);
    } else {
        label(notice_, {"Choose a response to continue. Alt+1 through Alt+5 also select options.",
            "请选择一个选项后继续。也可用 Alt+1 至 Alt+5 选择。",
            "回答を選択して進んでください。Alt+1〜Alt+5でも選択できます。"});
    }
    label(back_, item_ == 0 ? Text{"Exit", "退出答题", "回答を終了"} : Text{"Previous", "上一项", "前へ"});
    back_->show();
    source_->show();
    label(primary_, item_ + 1 == item_count() ? Text{"See result", "查看结果", "結果を見る"} : Text{"Next", "下一项", "次へ"});
    if (answers_[item_] >= 0) primary_->activate();
    else primary_->deactivate();
    primary_->show();
}

void MindWindow::show_result()
{
    label(eyebrow_, {"ASSESSMENT RESULT", "测评结果", "評価結果"});
    heading_->copy_label(scale_->code);
    subheading_->copy_label(scale_->name.get(lang_));
    std::string summary = describe(*scale_, result_.scores, lang_);
    if (result_.functional_impact >= 0) {
        const auto impact = prompt(*scale_, scale_->items);
        summary += "\n\n" + std::string(tr({"Impact on daily life", "对日常生活的影响", "日常生活への影響"}))
            + "   " + impact.options[result_.functional_impact].get(lang_);
    }
    body_->copy_label(summary.c_str());
    if (result_.safety_followup) {
        label(notice_, safety);
        notice_->labelcolor(warm);
    } else label(notice_, disclaimer);

    label(status_, saved_ ? Text{"Saved on this device", "已保存在本机", "端末に保存しました"}
                         : Text{"Result could not be saved", "结果未能保存", "結果を保存できませんでした"});
    label(primary_, {"Done", "完成", "完了"});
    primary_->activate();
    primary_->show();
    source_->show();
}

void MindWindow::read_history()
{
    store_ok_ = store_.open() && store_.load(records_);
    recent_->clear();
    for (const auto &record : records_) {
        std::time_t stamp = static_cast<std::time_t>(record.timestamp);
        std::tm time{};
        char date[32] = {};
        if (localtime_r(&stamp, &time)) std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &time);
        const std::string line = std::string(date) + "      " + record.scale->code + "     /     " + language_names[record.language];
        recent_->add(line.c_str());
    }
    if (recent_->size()) recent_->select(1);
}

void MindWindow::show_history()
{
    label(eyebrow_, {"STORED ON THIS DEVICE", "本机存储", "端末内の保存データ"});
    label(heading_, {"Assessment history", "测评记录", "評価履歴"});
    label(subheading_, {"The latest 200 results are shown here. Individual answers are excluded.",
                        "这里显示最近 200 条评分结果，仅保存汇总分数。",
                        "最新200件の結果を表示します。保存されるのは集計得点です。"});
    if (store_ok_) label(notice_, disclaimer);
    else label(notice_, {"History is unavailable. Check the permissions on your personal state directory.",
        "测评记录不可用，请检查个人状态目录的权限。", "履歴を開けません。状態保存ディレクトリの権限を確認してください。"});
    recent_->show();
    label(erase_, {"Delete selected", "删除选中记录", "選択した履歴を削除"});
    label(clear_, {"Clear all history", "清除全部记录", "履歴をすべて消去"});
    erase_->show();
    clear_->show();
    if (store_ok_) clear_->activate();
    else clear_->deactivate();
    show_record();
}

void MindWindow::show_record()
{
    const int row = recent_->value();
    if (row > 0 && static_cast<size_t>(row) <= records_.size()) {
        const auto &record = records_[row - 1];
        body_->copy_label(describe(*record.scale, record.scores, lang_).c_str());
        erase_->activate();
    } else {
        label(body_, {"No assessment records to show.", "目前没有测评记录。", "表示できる評価履歴がありません。"});
        erase_->deactivate();
    }
}

bool MindWindow::confirm_discard()
{
    if (view_ != View::questions || std::none_of(answers_.begin(), answers_.end(), [](int v) { return v >= 0; })) return true;
    return fl_choice("%s", tr({"Keep answering", "继续答题", "回答を続ける"}), tr({"Discard", "放弃答题", "破棄する"}), nullptr,
        tr({"Leave this questionnaire and discard its current answers?",
            "要退出并放弃本次填写的答案吗？", "この質問票を終了して、現在の回答を破棄しますか。"})) == 1;
}

void MindWindow::select_scale()
{
    const int index = directory_->value() - 1;
    if (index < 0 || static_cast<size_t>(index) >= scales.size()) return;
    const auto *selected = &scales[index];
    if (view_ == View::questions && selected == scale_) return;
    if (!confirm_discard()) {
        directory_->select(static_cast<int>(scale_ - scales.data()) + 1);
        return;
    }
    scale_ = selected;
    answers_.clear();
    view_ = View::overview;
    refresh();
}

void MindWindow::choose_answer(Fl_Widget *widget)
{
    const auto found = std::find(choices_.begin(), choices_.end(), widget);
    if (found == choices_.end()) return;
    answers_[item_] = static_cast<int>(found - choices_.begin());
    if (!requires_impact(*scale_, answers_)) answers_.back() = -1;
    refresh();
}

void MindWindow::previous()
{
    if (item_ > 0) --item_;
    else {
        if (!confirm_discard()) return;
        answers_.clear();
        view_ = View::overview;
    }
    refresh();
}

void MindWindow::advance()
{
    if (view_ == View::overview) {
        answers_.assign(scale_->items + 1, -1);
        item_ = 0;
        view_ = View::questions;
    } else if (view_ == View::result) view_ = View::overview;
    else if (answers_[item_] >= 0) {
        if (item_ + 1 < item_count()) ++item_;
        else if (score(*scale_, answers_, result_)) {
            saved_ = store_.open() && store_.add(*scale_, lang_, result_.scores);
            answers_.clear();
            view_ = View::result;
        } else {
            const auto first = std::find(answers_.begin(), answers_.begin() + item_count(), -1);
            if (first != answers_.begin() + item_count()) item_ = static_cast<int>(first - answers_.begin());
        }
    }
    refresh();
}

void MindWindow::open_source()
{
    char detail[160];
    if (!fl_open_uri(scale_->source, detail, sizeof(detail)))
        fl_alert("%s", tr({"The source could not be opened in your browser.", "无法在浏览器中打开量表来源。", "ブラウザーで出典を開けませんでした。"}));
}

void MindWindow::delete_record(bool all)
{
    const int current = recent_->value() - 1;
    const auto question = all ? Text{"Clear all assessment history on this device?", "要清除这台设备上的全部测评记录吗？", "端末の評価履歴をすべて消去しますか。"}
                              : Text{"Delete the selected result?", "要删除选中的测评记录吗？", "選択した結果を削除しますか。"};
    if (!all && (current < 0 || static_cast<size_t>(current) >= records_.size())) return;
    if (fl_choice("%s", tr({"Cancel", "取消", "キャンセル"}), tr({"Delete", "删除", "削除"}), nullptr, tr(question)) != 1) return;
    if (!(all ? store_.clear() : store_.erase(records_[current].id)))
        fl_alert("%s", tr({"History could not be updated.", "无法更新本机记录。", "履歴を更新できませんでした。"}));
    read_history();
    refresh();
}

Language locale_language()
{
    setlocale(LC_ALL, "");
    const char *locale = setlocale(LC_MESSAGES, nullptr);
    if (locale && std::strncmp(locale, "zh", 2) == 0) return chinese;
    if (locale && std::strncmp(locale, "ja", 2) == 0) return japanese;
    return english;
}
} // namespace

int main()
{
    const char *display = getenv("DISPLAY");
    if (!display || !*display) return 1;
    umask(0077);
    Fl::scheme("gtk+");
    Fl::set_font(FL_HELVETICA, "Noto Sans CJK SC");
    Fl::set_font(FL_HELVETICA_BOLD, "BNoto Sans CJK SC");
    fl_message_font(FL_HELVETICA, 15);
    reliefos_fltk::app_icons("reliefmind");
    MindWindow window(locale_language());
    int screen_x, screen_y, screen_w, screen_h;
    Fl::screen_work_area(screen_x, screen_y, screen_w, screen_h);
    window.size(std::clamp(screen_w - 20, 800, window.w()), std::clamp(screen_h - 48, 660, window.h()));
    window.show();
    return Fl::run();
}
