#include "StatusBar.h"
#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
namespace
{
    constexpr int CHANNEL_BUTTON_WIDTHS[4] = {
        28, 28, 34, 34
    };

    constexpr int CHANNEL_BUTTON_GAP = 4;
    constexpr int CHANNEL_BUTTON_HEIGHT = 18;

    const char* CHANNEL_BUTTON_LABELS[4] = {
        "P1", "P2", "TRI", "NOI"
    };

    int channelButtonsStartX(int widgetX)
    {
        // 时间戳 138px，Tempo 72px，BPM 80px。
        return widgetX + 8 + 138 + 72 + 80 + 4;
    }

    int channelButtonX(int startX, int channel)
    {
        int result = startX;

        for (int i = 0; i < channel; ++i)
            result += CHANNEL_BUTTON_WIDTHS[i] + CHANNEL_BUTTON_GAP;

        return result;
    }
}
StatusBar::StatusBar(int X, int Y, int W, int H)
    : Fl_Widget(X, Y, W, H)
{
    box(FL_FLAT_BOX);
    color(fl_rgb_color(238, 238, 238));
}
void StatusBar::setChannelToggleCallback(
    ChannelToggleCallback callback,
    void* userdata)
{
    channelToggleCallback_ = callback;
    channelToggleUserdata_ = userdata;
}
void StatusBar::setTimestamp(double seconds)
{
    seconds = (std::max)(0.0, seconds);
    const long long millis = static_cast<long long>(std::llround(seconds * 1000.0));
    const long long minutes = millis / 60000;
    const long long secs = (millis / 1000) % 60;
    const long long ms = millis % 1000;
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << minutes << ':'
        << std::setw(2) << secs << '.' << std::setw(3) << ms;
    timestamp_ = out.str();
    redraw();
}

void StatusBar::setDuration(double seconds)
{
    seconds = (std::max)(0.0, seconds);
    const long long millis = static_cast<long long>(std::llround(seconds * 1000.0));
    const long long minutes = millis / 60000;
    const long long secs = (millis / 1000) % 60;
    const long long ms = millis % 1000;
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << minutes << ':'
        << std::setw(2) << secs << '.' << std::setw(3) << ms;
    duration_ = out.str();
    redraw();
}

void StatusBar::setTempo(int tempo)
{
    tempo_ = tempo > 0 ? std::to_string(tempo) : "—";

    if (tempo > 0)
    {
        const double bpm = 900.0 / static_cast<double>(tempo);

        std::ostringstream out;
        out << std::fixed << std::setprecision(1) << bpm;
        bpm_ = out.str();
    }
    else
    {
        bpm_ = "—";
    }

    redraw();
}

void StatusBar::updateBpmFromTempo(int tempo)
{
    if (tempo > 0) {
        const double bpm = 900.0 / static_cast<double>(tempo);

        std::ostringstream out;
        out << std::fixed << std::setprecision(1) << bpm;
        bpm_ = out.str();
    }
    else {
        bpm_ = "—";
    }

    redraw();
}

void StatusBar::setFilename(const std::string& filename)
{
    filename_ = filename.empty() ? "(no file)" : filename;
    redraw();
}

void StatusBar::setInfo(
    double seconds,
    int tempo,
    double /*bpm*/,
    const std::string& filename)
{
    setTimestamp(seconds);
    setTempo(tempo);
    updateBpmFromTempo(tempo);
    setFilename(filename);
}

void StatusBar::draw()
{
    fl_push_clip(x(), y(), w(), h());
    fl_color(color());
    fl_rectf(x(), y(), w(), h());
    fl_color(fl_rgb_color(180, 180, 180));
    fl_line(x(), y(), x() + w(), y());

    const int pad = 8;
    const int right = x() + w() - pad;
    int left = x() + pad;
    fl_font(FL_HELVETICA, 12);

    fl_color(fl_rgb_color(90, 90, 90));
    fl_color(FL_BLACK);
    const std::string timeText = timestamp_ + " / " + duration_;
    fl_draw(timeText.c_str(), left, y() + 17);
    left += 138;
    fl_color(fl_rgb_color(200, 200, 200));
    fl_line(left - 8, y() + 4, left - 8, y() + h() - 4);

    const int widths[] = { 72, 80 };
    const int tempoValueOffset = 8;
    const int bpmValueOffset = 8;
    const int tempoEmptyOffset = 8;
    const int bpmEmptyOffset = 16;
    const char* labels[] = { "Tempo", "BPM" };
    const std::string values[] = { tempo_, bpm_ };
    for (int i = 0; i < 2; ++i) {
        fl_color(fl_rgb_color(90, 90, 90));
        fl_draw(labels[i], left, y() + 17);

        const int labelWidth =
            static_cast<int>(std::ceil(fl_width(labels[i])));
        const int labelEndX = left + labelWidth;
        const bool isEmpty = values[i] == "—" || values[i] == "-";
        const int valueOffset = isEmpty
            ? (i == 0 ? tempoEmptyOffset : bpmEmptyOffset)
            : (i == 0 ? tempoValueOffset : bpmValueOffset);

        fl_color(FL_BLACK);
        fl_draw(values[i].c_str(),
            labelEndX + valueOffset, y() + 17);

        left += widths[i];
        fl_color(fl_rgb_color(200, 200, 200));
        fl_line(left - 8, y() + 4, left - 8, y() + h() - 4);
    }
    // Channel switches: P1, P2, TRI, NOI.
    const int buttonsStartX = channelButtonsStartX(x());
    const int buttonY = y() + 3;

    for (int i = 0; i < 4; ++i)
    {
        const int buttonX = channelButtonX(buttonsStartX, i);
        const int buttonWidth = CHANNEL_BUTTON_WIDTHS[i];

        if (channelEnabled_[i])
            fl_color(fl_rgb_color(215, 230, 215));
        else
            fl_color(fl_rgb_color(225, 225, 225));

        fl_rectf(
            buttonX,
            buttonY,
            buttonWidth,
            CHANNEL_BUTTON_HEIGHT
        );

        fl_color(fl_rgb_color(165, 165, 165));

        fl_rect(
            buttonX,
            buttonY,
            buttonWidth,
            CHANNEL_BUTTON_HEIGHT
        );

        if (channelEnabled_[i])
            fl_color(fl_rgb_color(35, 90, 35));
        else
            fl_color(fl_rgb_color(145, 145, 145));

        const int textWidth = static_cast<int>(
            std::ceil(fl_width(CHANNEL_BUTTON_LABELS[i]))
            );

        fl_draw(
            CHANNEL_BUTTON_LABELS[i],
            buttonX + (buttonWidth - textWidth) / 2,
            y() + 16
        );
    }

    const int buttonsEndX =
        channelButtonX(buttonsStartX, 3) +
        CHANNEL_BUTTON_WIDTHS[3];

    const int filenameX = buttonsEndX + 12;
    const int textY = y() + 17;
    const int available = (std::max)(0, right - filenameX);

    // Separator before filename.
    fl_color(fl_rgb_color(200, 200, 200));
    fl_line(filenameX - 8, y() + 4,
        filenameX - 8, y() + h() - 4);

    if (available > 0) {
        fl_color(FL_BLACK);
        fl_draw(filename_.c_str(), filenameX, textY);
    }
    fl_pop_clip();
}
int StatusBar::handle(int event)
{
    if (event != FL_PUSH ||
        Fl::event_button() != FL_LEFT_MOUSE)
    {
        return Fl_Widget::handle(event);
    }

    const int startX = channelButtonsStartX(x());
    const int buttonY = y() + 3;
    const int mouseX = Fl::event_x();
    const int mouseY = Fl::event_y();

    if (mouseY < buttonY ||
        mouseY >= buttonY + CHANNEL_BUTTON_HEIGHT)
    {
        return Fl_Widget::handle(event);
    }

    for (int i = 0; i < 4; ++i)
    {
        const int buttonX = channelButtonX(startX, i);
        const int buttonWidth = CHANNEL_BUTTON_WIDTHS[i];

        if (mouseX < buttonX ||
            mouseX >= buttonX + buttonWidth)
        {
            continue;
        }

        channelEnabled_[i] = !channelEnabled_[i];

        if (channelToggleCallback_)
        {
            channelToggleCallback_(
                i + 1,
                channelEnabled_[i],
                channelToggleUserdata_
            );
        }

        redraw();
        return 1;
    }

    return Fl_Widget::handle(event);
}