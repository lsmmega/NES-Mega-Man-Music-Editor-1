#include "MeasureRuler.h"

#include <FL/fl_draw.H>
#include <algorithm>
#include <cstdio>

#include "PianoKeyboard.h"

MeasureRuler::MeasureRuler(int X, int Y, int W, int H, const char* label)
    : Fl_Widget(X, Y, W, H, label), scroll_(nullptr), contentWidth_(W)
{
}

void MeasureRuler::setContentWidth(int width)
{
    contentWidth_ = (std::max)(0, width);
    redraw();
}

void MeasureRuler::setScroll(Fl_Scroll* scroll)
{
    scroll_ = scroll;
    redraw();
}

void MeasureRuler::draw()
{
    fl_push_clip(x(), y(), w(), h());

    fl_color(fl_rgb_color(235, 235, 235));
    fl_rectf(x(), y(), w(), h());

    fl_color(fl_rgb_color(150, 150, 150));
    fl_line(x(), y() + h() - 1, x() + w(), y() + h() - 1);

    const int scrollX = scroll_ ? scroll_->xposition() : 0;

    fl_font(FL_HELVETICA, 12);
    fl_color(FL_BLACK);

    int first = scrollX / MEASURE_WIDTH;
    if (first < 0)
        first = 0;

    const int lastVisible =
        (scrollX + w() - PianoKeyboard::KEYBOARD_WIDTH) / MEASURE_WIDTH + 1;
    // Stop at the piano roll's actual content end rather than labeling the viewport background.
    const int measureCount = contentWidth_ > 0
        ? (contentWidth_ + MEASURE_WIDTH - 1) / MEASURE_WIDTH
        : 0;
    const int last = (std::min)(lastVisible, measureCount - 1);

    for (int i = first; i <= last; ++i)
    {
        const int xx = PianoKeyboard::KEYBOARD_WIDTH + i * MEASURE_WIDTH - scrollX;
        if (xx < x() - 1 || xx > x() + w())
            continue;

        fl_color(fl_rgb_color(130, 130, 130));
        fl_line(xx, y() + 3, xx, y() + h() - 1);

        fl_color(FL_BLACK);
        char number[16];
        std::snprintf(number, sizeof(number), "%d", i + 1);
        fl_draw(number, xx + 8, y() + 14);
    }

    fl_pop_clip();
}

void syncPianoVerticalPosition(RulerSync* sync)
{
    if (!sync || !sync->scroll || !sync->piano) return;
    // Keep X fixed; only Y follows vertical piano-roll scrolling.
    sync->piano->position(0, sync->pianoTop - sync->scroll->yposition());
    sync->piano->redraw();
}

void horizontalScrollCallback(Fl_Widget* widget, void* data)
{
    Fl_Scrollbar* bar = static_cast<Fl_Scrollbar*>(widget);
    RulerSync* sync = static_cast<RulerSync*>(data);
    if (!bar || !sync || !sync->scroll || !sync->ruler) return;

    sync->scroll->scroll_to(static_cast<int>(bar->value()), sync->scroll->yposition());
    // Horizontal scrolling does not move the keyboard vertically.
    sync->scroll->redraw();
    sync->ruler->redraw();
}

void verticalScrollCallback(Fl_Widget* widget, void* data)
{
    Fl_Scrollbar* bar = static_cast<Fl_Scrollbar*>(widget);
    RulerSync* sync = static_cast<RulerSync*>(data);
    if (!bar || !sync || !sync->scroll) return;

    sync->scroll->scroll_to(sync->scroll->xposition(), static_cast<int>(bar->value()));
    syncPianoVerticalPosition(sync);
    sync->scroll->redraw();
}
