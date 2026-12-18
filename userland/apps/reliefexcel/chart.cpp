#include "chart.h"
#include "chart_data.h"
#include "../fltk_support.h"

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Return_Button.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rx {
namespace {
Fl_Color series_color(size_t index) {
    constexpr uint32_t colors[] = {0x2467a8, 0xb34524, 0x26805c, 0x724a93, 0xa17509, 0x157b85,
        0xad4774, 0x58657a, 0x577827, 0x734b29, 0x814333, 0x5165bb};
    uint32_t rgb = colors[index % (sizeof(colors) / sizeof(colors[0]))];
    return fl_rgb_color((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

void text_at(const char *text, int x, int y, int width, int height, Fl_Align align) {
    if (width > 0 && height > 0)
        fl_draw(text, x, y, width, height, align | FL_ALIGN_CLIP | FL_ALIGN_INSIDE, nullptr, 0);
}

struct Plot { int x, y, w, h; };

class ChartView : public Fl_Widget {
    void draw_pie(Plot plot) const;
    void draw_axes(Plot plot, bool horizontal) const;
    void draw_columns(Plot plot, bool horizontal) const;
    void draw_line(Plot plot) const;
    void legend(const Array<Text> &labels, int x, int y, int width, int height) const;
    void notice(const char *message, Plot plot) const {
        fl_color(fl_rgb_color(75, 83, 89));
        text_at(message, plot.x, plot.y, plot.w, plot.h, FL_ALIGN_CENTER | FL_ALIGN_WRAP);
    }
public:
    ChartData data;
    ChartStatus status = ChartStatus::Empty;
    ChartKind kind = ChartKind::Column;
    const char *chart_title = "";
    ChartView(int x, int y, int w, int h) : Fl_Widget(x, y, w, h) {}
    void draw() override;
};

void ChartView::legend(const Array<Text> &labels, int lx, int ly, int width, int height) const {
    if (labels.empty() || width < 35 || height < 16) return;
    size_t available = size_t(height / 19);
    size_t visible = std::min(labels.size(), available);
    if (visible < labels.size()) --visible;
    for (size_t i = 0; i < visible; ++i) {
        int at = ly + int(i) * 19;
        fl_color(series_color(i));
        fl_rectf(lx, at + 3, 12, 12);
        fl_color(fl_rgb_color(39, 47, 52));
        text_at(labels[i].c_str(), lx + 19, at, width - 19, 18, FL_ALIGN_LEFT);
    }
    if (visible < labels.size()) {
        fl_color(fl_rgb_color(75, 83, 89));
        char remaining[48];
        snprintf(remaining, sizeof(remaining), T("+%u more"), unsigned(labels.size() - visible));
        text_at(remaining, lx, ly + int(visible) * 19, width, 18, FL_ALIGN_LEFT);
    }
}

void ChartView::draw_axes(Plot p, bool horizontal) const {
    constexpr int intervals = 4;
    int categories = int(data.categories.size());
    for (int tick = 0; tick <= intervals; ++tick) {
        double share = double(tick) / intervals;
        int offset = (horizontal ? p.w : p.h) * tick / intervals;
        double value = data.low * (1.0 - share) + data.high * share;
        char label[32];
        snprintf(label, sizeof(label), "%.4g", value);
        fl_color(fl_rgb_color(218, 225, 229));
        if (horizontal) fl_yxline(p.x + offset, p.y, p.y + p.h);
        else fl_xyline(p.x, p.y + p.h - offset, p.x + p.w);
        fl_color(fl_rgb_color(70, 79, 85));
        if (horizontal) text_at(label, p.x + offset - 30, p.y + p.h + 5, 60, 17, FL_ALIGN_CENTER);
        else text_at(label, p.x - 60, p.y + p.h - offset - 9, 53, 18, FL_ALIGN_RIGHT);
    }

    int step = std::max(1, (categories * (horizontal ? 18 : 85) + (horizontal ? p.h : p.w) - 1) /
                             (horizontal ? p.h : p.w));
    for (int i = 0; i < categories; i += step) {
        if (horizontal) {
            int mid = p.y + (2 * i + 1) * p.h / (2 * categories);
            text_at(data.categories[size_t(i)].c_str(), p.x - 79, mid - 8, 72, 16, FL_ALIGN_RIGHT);
        } else {
            int center = p.x + (2 * i + 1) * p.w / (2 * categories);
            int half = std::min({42, center - x() - 4, p.x + p.w + 12 - center});
            text_at(data.categories[size_t(i)].c_str(), center - half, p.y + p.h + 5, 2 * half, 17, FL_ALIGN_CENTER);
        }
    }
}

void ChartView::draw_columns(Plot p, bool horizontal) const {
    int length = horizontal ? p.w : p.h;
    int axis = horizontal ? p.h : p.w;
    int zero = int(std::lround(length * chart_fraction(0, data.low, data.high)));
    int categories = int(data.categories.size());
    int series = int(data.series.size());
    double group = double(axis) / categories;
    double slot = group * 0.76 / series;
    fl_push_clip(p.x, p.y, p.w + 1, p.h + 1);
    for (int row = 0; row < categories; ++row) {
        for (int col = 0; col < series; ++col) {
            const ChartPoint &point = data.point(size_t(row), size_t(col));
            if (!point.present) continue;
            int offset = int(std::lround(group * (row + 0.12) + slot * col));
            int thickness = std::max(1, int(std::lround(slot * 0.85)));
            int end = int(std::lround(length * chart_fraction(point.value, data.low, data.high)));
            if (end == zero) continue;
            fl_color(series_color(size_t(col)));
            if (horizontal) fl_rectf(p.x + std::min(zero, end), p.y + offset, std::abs(end - zero), thickness);
            else fl_rectf(p.x + offset, p.y + p.h - std::max(zero, end), thickness, std::abs(end - zero));
        }
    }
    fl_color(fl_rgb_color(96, 109, 115));
    if (horizontal) fl_yxline(p.x + zero, p.y, p.y + p.h);
    else fl_xyline(p.x, p.y + p.h - zero, p.x + p.w);
    fl_pop_clip();
}

void ChartView::draw_line(Plot p) const {
    int categories = int(data.categories.size());
    fl_push_clip(p.x - 3, p.y - 3, p.w + 7, p.h + 7);
    for (size_t col = 0; col < data.series.size(); ++col) {
        int previous_x = 0, previous_y = 0;
        bool previous = false;
        fl_color(series_color(col));
        fl_line_style(FL_SOLID, 2);
        for (int row = 0; row < categories; ++row) {
            const ChartPoint &point = data.point(size_t(row), col);
            if (!point.present) {
                previous = false;
                continue;
            }
            int px = p.x + (2 * row + 1) * p.w / (2 * categories);
            int py = p.y + p.h - int(std::lround(p.h * chart_fraction(point.value, data.low, data.high)));
            if (previous) fl_line(previous_x, previous_y, px, py);
            fl_pie(px - 2, py - 2, 5, 5, 0, 360);
            previous_x = px;
            previous_y = py;
            previous = true;
        }
        fl_line_style(0);
    }
    fl_pop_clip();
}

void ChartView::draw_pie(Plot p) const {
    if (data.series.size() != 1 || data.low < 0) {
        notice(T("Pie charts need one numeric series with no negative values."), p);
        return;
    }
    if (data.categories.size() > 12) {
        notice(T("Select up to 12 categories for a pie chart."), p);
        return;
    }
    double sum = 0;
    for (size_t row = 0; row < data.categories.size(); ++row)
        if (data.point(row, 0).present) sum += data.point(row, 0).value / data.high;
    if (!(sum > 0)) {
        notice(T("Pie charts need at least one positive value."), p);
        return;
    }

    int diameter = std::min(p.w, p.h) - 16;
    int px = p.x + (p.w - diameter) / 2, py = p.y + (p.h - diameter) / 2;
    double start = 0;
    fl_push_clip(p.x, p.y, p.w, p.h);
    for (size_t row = 0; row < data.categories.size(); ++row) {
        const ChartPoint &point = data.point(row, 0);
        if (!point.present || point.value <= 0) continue;
        double end = std::min(360.0, start + 360 * (point.value / data.high) / sum);
        fl_color(series_color(row));
        fl_pie(px, py, diameter, diameter, start, end);
        start = end;
    }
    fl_pop_clip();
    legend(data.categories, p.x + p.w + 8, p.y, x() + w() - p.x - p.w - 16, p.h);
}

void ChartView::draw() {
    fl_color(FL_WHITE);
    fl_rectf(x(), y(), w(), h());
    fl_color(fl_rgb_color(198, 207, 211));
    fl_rect(x(), y(), w(), h());
    fl_font(FL_HELVETICA_BOLD, 18);
    fl_color(fl_rgb_color(33, 43, 49));
    text_at(chart_title, x() + 10, y() + 10, w() - 20, 26, FL_ALIGN_CENTER);
    fl_font(FL_HELVETICA, 13);
    Plot whole{x() + 14, y() + 40, w() - 28, h() - 52};
    switch (status) {
    case ChartStatus::Ready: break;
    case ChartStatus::Empty: notice(T("Select data rows and at least one value column."), whole); return;
    case ChartStatus::SelectionTooLarge:
        notice(T("Select up to 120 data rows and 12 numeric series."), whole); return;
    case ChartStatus::NoNumbers: notice(T("The selection contains no numeric values."), whole); return;
    case ChartStatus::OutOfMemory: notice(T("Not enough memory"), whole); return;
    }
    int legend_width = std::clamp(w() / 5, 96, 170);
    Plot p{x() + (kind == ChartKind::Bar ? 83 : 65), y() + 51, w() - legend_width - 96, h() - 98};
    if (p.w < 48 || p.h < 48) return;
    if (kind == ChartKind::Pie) {
        draw_pie(p);
        return;
    }
    if (kind != ChartKind::Line) {
        int length = kind == ChartKind::Bar ? p.h : p.w;
        if (length * 0.76 < data.categories.size() * data.series.size()) {
            notice(T("Use a larger window, fewer data points or a line chart."), whole);
            return;
        }
    }
    draw_axes(p, kind == ChartKind::Bar);
    if (kind == ChartKind::Line) draw_line(p);
    else draw_columns(p, kind == ChartKind::Bar);
    legend(data.series, p.x + p.w + 26, p.y, x() + w() - p.x - p.w - 34, p.h);
}

void run_dialog(Fl_Double_Window &dialog) {
    reliefos_fltk::style(&dialog);
    dialog.set_modal();
    dialog.show();
    while (dialog.shown()) Fl::wait();
}

int choose_chart(const Sheet &sheet) {
    if (sheet.charts.empty()) {
        fl_message("%s", T("This worksheet has no saved charts"));
        return -1;
    }
    Fl_Double_Window dialog(520, 340, T("Saved charts"));
    Fl_Hold_Browser list(16, 16, 488, 265);
    list.format_char(0);
    for (size_t i = 0; i < sheet.charts.size(); ++i) {
        const ChartDefinition &chart = sheet.charts[i];
        char a[8], b[8], label[340];
        column_label(chart.source.c1, a, sizeof(a));
        column_label(chart.source.c2, b, sizeof(b));
        snprintf(label, sizeof(label), "%s    %s%d:%s%d",
                 chart.title.empty() ? T("Chart") : chart.title.c_str(), a, chart.source.r1 + 1,
                 b, chart.source.r2 + 1);
        list.add(label);
    }
    list.value(1);
    Fl_Button cancel(300, 296, 94, 28, T("Cancel"));
    Fl_Return_Button open(410, 296, 94, 28, T("Open"));
    struct Choice {
        Fl_Window &window;
        Fl_Hold_Browser &list;
        int result = -1;
    } choice{dialog, list};
    cancel.shortcut(FL_Escape);
    cancel.callback([](Fl_Widget *, void *state) { static_cast<Choice *>(state)->window.hide(); }, &choice);
    open.callback([](Fl_Widget *, void *state) {
        auto &value = *static_cast<Choice *>(state);
        if (value.list.value() > 0) {
            value.result = value.list.value() - 1;
            value.window.hide();
        }
    }, &choice);
    dialog.end();
    run_dialog(dialog);
    return choice.result;
}

struct DialogState {
    Workbook &book;
    uint32_t sheet;
    ChartView &view;
    Fl_Choice &kind;
    Fl_Check_Button &headings, &labels;
    Fl_Input &title, &source;
    int result = 0;

    void update() {
        view.kind = static_cast<ChartKind>(kind.value());
        view.chart_title = title.value();
        Range range;
        view.status = parse_cell_range(source.value(), range)
            ? chart_data(book, sheet, range, {headings.value() != 0, labels.value() != 0}, view.data)
            : ChartStatus::Empty;
        view.redraw();
    }
};
}

bool show_chart(Editor &editor, uint32_t sheet, Range selection, bool existing) {
    const Sheet *worksheet = editor.book.sheet(sheet);
    if (!worksheet) return false;
    Fl_Group *previous = Fl_Group::current();
    Fl_Group::current(nullptr);
    const int index = existing ? choose_chart(*worksheet) : -1;
    if (existing && index < 0) {
        Fl_Group::current(previous);
        return false;
    }
    if (!existing && worksheet->charts.size() >= MaxCharts) {
        fl_alert("%s", T("Invalid or too many charts"));
        Fl_Group::current(previous);
        return false;
    }

    ChartDefinition chart;
    if (existing) chart = worksheet->charts[index];
    else {
        const ChartOptions defaults = chart_defaults(editor.book, sheet, selection);
        chart.source = selection;
        chart.headings = defaults.headings;
        chart.labels = defaults.labels;
        chart.title.set(T("Chart"));
    }
    Fl_Double_Window dialog(790, 560, T("Worksheet chart"));
    dialog.size_range(670, 450);
    Fl_Choice type(96, 14, 139, 27, T("Chart type"));
    type.add(T("Column")); type.add(T("Bar")); type.add(T("Line")); type.add(T("Pie"));
    type.value(static_cast<int>(chart.kind));
    Fl_Input title(373, 14, 397, 27, T("Chart title"));
    title.value(chart.title.c_str());
    title.maximum_size(MaxChartTitleBytes);
    title.when(FL_WHEN_CHANGED);
    Fl_Input source(112, 49, 216, 27, T("Source range:"));
    char first[8], last[8], address[48];
    column_label(chart.source.c1, first, sizeof(first));
    column_label(chart.source.c2, last, sizeof(last));
    snprintf(address, sizeof(address), "%s%d:%s%d", first, chart.source.r1 + 1,
             last, chart.source.r2 + 1);
    source.value(address);
    source.maximum_size(31);
    source.when(FL_WHEN_CHANGED);
    Fl_Check_Button headings(340, 48, 220, 27, T("First row contains headings"));
    Fl_Check_Button labels(563, 48, 218, 27, T("First column contains labels"));
    headings.value(chart.headings);
    labels.value(chart.labels);
    ChartView view(14, 86, 762, 421);
    Fl_Button remove(16, 519, 110, 29, T("Delete chart"));
    if (!existing) remove.hide();
    Fl_Button cancel(566, 519, 94, 29, T("Cancel"));
    Fl_Return_Button save(674, 519, 102, 29, T("Save chart"));
    cancel.shortcut(FL_Escape);
    dialog.resizable(view);
    dialog.end();
    Fl_Group::current(previous);

    DialogState state{editor.book, sheet, view, type, headings, labels, title, source};
    auto rebuild = [](Fl_Widget *, void *context) { static_cast<DialogState *>(context)->update(); };
    headings.callback(rebuild, &state);
    labels.callback(rebuild, &state);
    source.callback(rebuild, &state);
    auto redraw = [](Fl_Widget *, void *context) {
        auto &d = *static_cast<DialogState *>(context);
        d.view.chart_title = d.title.value();
        d.view.kind = static_cast<ChartKind>(d.kind.value());
        d.view.redraw();
    };
    title.callback(redraw, &state);
    type.callback(redraw, &state);
    cancel.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    remove.callback([](Fl_Widget *widget, void *context) {
        static_cast<DialogState *>(context)->result = -1;
        widget->window()->hide();
    }, &state);
    save.callback([](Fl_Widget *widget, void *context) {
        auto &d = *static_cast<DialogState *>(context);
        Range range;
        if (!parse_cell_range(d.source.value(), range)) {
            fl_alert("%s", T("Enter a cell or range between A1 and XFD1048576"));
            return;
        }
        if (strlen(d.title.value()) > MaxChartTitleBytes) {
            fl_alert("%s", T("Chart title is too long"));
            return;
        }
        d.result = 1;
        widget->window()->hide();
    }, &state);
    state.update();
    run_dialog(dialog);
    if (!state.result) return false;
    Array<ChartDefinition> charts;
    if (!charts.clone_from(worksheet->charts)) {
        fl_alert("%s", T("Not enough memory"));
        return false;
    }
    if (state.result < 0) charts.erase(static_cast<size_t>(index));
    else {
        if (!parse_cell_range(source.value(), chart.source) || !chart.title.set(title.value())) {
            fl_alert("%s", T("Invalid or too many charts"));
            return false;
        }
        chart.kind = static_cast<ChartKind>(type.value());
        chart.headings = headings.value() != 0;
        chart.labels = labels.value() != 0;
        if (existing) charts[index] = static_cast<ChartDefinition &&>(chart);
        else if (!charts.push(static_cast<ChartDefinition &&>(chart))) {
            fl_alert("%s", T("Not enough memory"));
            return false;
        }
    }
    if (editor.set_charts(sheet, charts)) return true;
    fl_alert("%s", T(editor.error.c_str()));
    return false;
}
}
