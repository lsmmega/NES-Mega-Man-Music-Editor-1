#pragma once

#include <FL/Fl_Widget.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Scrollbar.H>

class PianoKeyboard;

// Draws measure numbers and bar lines above the piano roll.
class MeasureRuler : public Fl_Widget
{
public:
    enum
    {
        HEADER_HEIGHT = 20,
        BEAT_WIDTH = 96,
        BEATS_PER_MEASURE = 4,
        MEASURE_WIDTH = BEAT_WIDTH * BEATS_PER_MEASURE
    };

    MeasureRuler(int X, int Y, int W, int H, const char* label = nullptr);

    void setContentWidth(int width);
    void setScroll(Fl_Scroll* scroll);
    void draw() override;

private:
    Fl_Scroll* scroll_;
    int contentWidth_;
};

// Shared state used by the horizontal/vertical scrollbar callbacks.
struct RulerSync
{
    Fl_Scroll* scroll;
    MeasureRuler* ruler;
    PianoKeyboard* piano;
    int pianoTop;
};

void syncPianoVerticalPosition(RulerSync* sync);
void horizontalScrollCallback(Fl_Widget* widget, void* data);
void verticalScrollCallback(Fl_Widget* widget, void* data);
