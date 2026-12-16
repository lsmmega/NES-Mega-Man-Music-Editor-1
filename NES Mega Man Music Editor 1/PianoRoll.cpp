#include "PianoRoll.h"

#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cstddef>

namespace {
constexpr int PIXELS_PER_GRID = 96;
}

PianoRoll::PianoRoll(int X, int Y, int W, int H)
    : Fl_Widget(X, Y, W, H), viewportLeftX_(X)
{
}

void PianoRoll::setNotes(const std::vector<PianoRollNote>& notes)
{
    // Every document replacement (new/open/close or ASM refresh) starts with
    // the playhead at timeline zero. Reset the controller too, so its next
    // timer tick cannot restore a stale position from the previous document.
    playbackPosition_ = -1;
    playheadPinnedToViewport_ = false;
    if (documentResetCallback_)
        documentResetCallback_();

    fileLoaded_ = true;
    notes_ = notes;
    rebuildNoteSpatialIndex();
    updateWidth();
    if (documentUpdatedCallback_)
        documentUpdatedCallback_();
    redraw();
}

void PianoRoll::setSelectedChannel(int channel)
{
    if (channel < -1 || channel > 4 || selectedChannel_ == channel)
        return;
    selectedChannel_ = channel;
    redraw();
}

void PianoRoll::setPlaybackPosition(int position)
{
    if (playbackPosition_ == position) return;
    playbackPosition_ = position;
    damage(FL_DAMAGE_USER1);
}

void PianoRoll::setPlayheadPinnedToViewport(bool pinned)
{
    if (playheadPinnedToViewport_ == pinned)
        return;

    playheadPinnedToViewport_ = pinned;

    // Switching playhead rendering modes requires a complete repaint.
    // A partial damage update may leave the old timeline playhead visible
    // after Fl_Scroll has horizontally shifted its child widget.
    damage(FL_DAMAGE_ALL);
    redraw();
}

void PianoRoll::setViewportWidth(int width)
{
    viewportWidth_ = (std::max)(1, width);
    updateWidth();
    redraw();
}

void PianoRoll::rebuildNoteSpatialIndex()
{
    noteIndicesByStart_.resize(notes_.size());
    for (std::size_t i = 0; i < notes_.size(); ++i)
        noteIndicesByStart_[i] = i;

    // Keep the original vector untouched: its order can affect overlap drawing.
    // The auxiliary index is sorted only by horizontal start position.
    std::sort(noteIndicesByStart_.begin(), noteIndicesByStart_.end(),
        [this](std::size_t a, std::size_t b) {
            if (notes_[a].startBeat != notes_[b].startBeat)
                return notes_[a].startBeat < notes_[b].startBeat;
            return a < b;
        });

    maxNoteSpan_ = 1;
    for (const auto& note : notes_)
    {
        // Tempo and command markers are drawn as 10x10 rectangles.
        // Their spatial-index span must cover the full painted width so a
        // partially visible marker is still selected when FLTK redraws only
        // the newly exposed scroll strip. Loop points remain 1-pixel markers.
        const int span = (note.isTempoMarker || note.isCommandMarker)
            ? 10
            : (note.isLoopPoint ? 1 : (std::max)(1, note.duration));
        maxNoteSpan_ = (std::max)(maxNoteSpan_, span);
    }
}


void PianoRoll::updateWidth()
{
    constexpr int BEAT_WIDTH = 96;
    constexpr int BEATS_PER_MEASURE = 4;
    constexpr int MEASURE_WIDTH = BEAT_WIDTH * BEATS_PER_MEASURE;

    int timelineEnd = 0;

    for (const auto& note : notes_)
    {
        // Include notes and rests when determining the timeline end.
        if (note.startBeat >= 0 && note.duration > 0)
        {
            timelineEnd = (std::max)(
                timelineEnd,
                note.startBeat + note.duration);
        }

        // Zero-duration markers can also extend the timeline position.
        if ((note.isLoopPoint || note.isTempoMarker || note.isCommandMarker) &&
            note.startBeat >= 0)
        {
            timelineEnd = (std::max)(timelineEnd, note.startBeat);
        }
    }

    int contentWidth = MEASURE_WIDTH;

    if (fileLoaded_)
    {
        const int lastMeasureEnd =
            ((timelineEnd + MEASURE_WIDTH - 1) / MEASURE_WIDTH)
            * MEASURE_WIDTH;

        // Reserve at least one viewport width after the last event,
        // so playback can keep the playhead pinned near the viewport edge.
        const int tailSpace = (std::max)(
            MEASURE_WIDTH,
            viewportWidth_);

        contentWidth = (std::max)(
            MEASURE_WIDTH,
            lastMeasureEnd + tailSpace);
    }

    if (w() != contentWidth)
        resize(x(), y(), contentWidth, h());
}

bool PianoRoll::isBlackKey(int key) const
{
    switch (key % 12)
    {
    case 1:
    case 3:
    case 6:
    case 8:
    case 10:
        return true;
    default:
        return false;
    }
}

int PianoRoll::keyToY(int key) const
{
    return y() + (NUM_KEYS - 1 - key) * KEY_HEIGHT;
}

void PianoRoll::draw()
{
    fl_push_clip(x(), y(), w(), h());

    // FLTK keeps the parent viewport's clip region active while a scroll child
    // is drawn. Restrict work to that visible horizontal slice instead of
    // painting the entire (potentially very long) song on every scroll step.
    int clipX = x();
    int clipY = y();
    int clipW = w();
    int clipH = h();
    fl_clip_box(x(), y(), w(), h(), clipX, clipY, clipW, clipH);
    const int visibleLeft = (std::max)(x(), clipX);
    const int visibleRight = (std::min)(x() + w(), clipX + clipW);

    if (visibleRight <= visibleLeft)
    {
        fl_pop_clip();
        return;
    }

    fl_color(fl_rgb_color(245, 245, 245));
    fl_rectf(visibleLeft, y(), visibleRight - visibleLeft, h());

    drawRows(visibleLeft, visibleRight);
    drawVerticalGrid(visibleLeft, visibleRight);

    // Query the horizontal note index for this clip slice. During playback the
    // damaged area is normally only the old/new playhead strips, so this visits
    // nearby candidate notes rather than scanning every note in notes_.
    // Candidate indices are sorted back into source order to preserve the exact
    // original overlap/drawing priority within each channel.
    std::vector<const PianoRollNote*> visibleNotes;
    visibleNotes.reserve((std::min)(notes_.size(), static_cast<std::size_t>(256)));
    const int localLeft = visibleLeft - x();
    const int localRight = visibleRight - x();
    const int earliestPossibleStart = localLeft - maxNoteSpan_;
    const auto first = std::lower_bound(
        noteIndicesByStart_.begin(), noteIndicesByStart_.end(), earliestPossibleStart,
        [this](std::size_t index, int start) {
            return notes_[index].startBeat < start;
        });

    std::vector<std::size_t> candidateIndices;
    for (auto it = first; it != noteIndicesByStart_.end(); ++it)
    {
        const auto& note = notes_[*it];
        const int start = note.startBeat;
        if (start >= localRight)
            break;
        // Match the actual horizontal drawing extent of each event.
        // Marker rectangles are 10 px wide; loop points are 1 px wide.
        const int end = (note.isTempoMarker || note.isCommandMarker)
            ? start + 10
            : (note.isLoopPoint ? start + 1
                                : start + (std::max)(0, note.duration));
        if (end > localLeft)
            candidateIndices.push_back(*it);
    }
    std::sort(candidateIndices.begin(), candidateIndices.end());
    for (const std::size_t index : candidateIndices)
        visibleNotes.push_back(&notes_[index]);

    // Draw lowest priority first and highest priority last:
    // noise (gray), triangle (green), pulse_2 (red), pulse_1 (blue).
    for (int channelToDraw : { 4, 3, 2, 1 })
    {
        for (const PianoRollNote* notePtr : visibleNotes)
        {
            const auto& note = *notePtr;
            if (note.channel != channelToDraw)
                continue;

            if (note.isTempoMarker || note.isCommandMarker)
            {
                // Draw tempo and command markers in a separate pass after notes.
                continue;
            }

            if (note.isLoopPoint)
            {
                const int markerX = x() + note.startBeat;
                const int markerY = y() + 2;
                // Loop-point markers use the same channel palette as notes.
                // Drawing order is noise < triangle < pulse_2 < pulse_1, so
                // overlapping markers obey the same priority as channel notes.
                if (note.channel == 1)
                    fl_color(fl_rgb_color(55, 135, 230));
                else if (note.channel == 2)
                    fl_color(fl_rgb_color(225, 75, 75));
                else if (note.channel == 3)
                    fl_color(fl_rgb_color(55, 175, 95));
                else
                    fl_color(fl_rgb_color(145, 145, 145));
                fl_line_style(FL_SOLID, 2);
                fl_line(markerX, markerY, markerX, y() + h() - 2);
                fl_line(markerX, markerY, markerX + 8, markerY + 6);
                fl_line(markerX, markerY + 10, markerX + 8, markerY + 4);
                fl_line_style(0);
                continue;
            }

            if (note.duration <= 0)
                continue;

            // startBeat and duration are stored in pixels by the ASM parser.
            // Using pixel positions directly allows exact triplet widths and
            // keeps adjacent events aligned to the same integer-pixel boundary.
            const int noteX = x() + note.startBeat;
            const int noteEndX = noteX + note.duration;
            const int noteWidth = (std::max)(1, noteEndX - noteX);
            // Tie Group 使用组内第一个有效音符的音高显示。
            // 原始 note.key 保持不变。
            int displayKey = note.key;
            bool hasTieDisplayKey = false;

            if (note.sourceNoteIndex < tieDisplayKeys_.size())
            {
                const int mappedKey =
                    tieDisplayKeys_[note.sourceNoteIndex];

                if (mappedKey >= 0 && mappedKey < NUM_KEYS)
                {
                    displayKey = mappedKey;
                    hasTieDisplayKey = true;
                }
            }
            // 普通 Rest 仍不绘制。
            // 只有属于 Tie Group 并取得统一音高的 Rest 才绘制。
            if (note.isRest && !hasTieDisplayKey)
                continue;

            if (displayKey < 0 || displayKey >= NUM_KEYS)
                continue;

            const int noteY = keyToY(displayKey) + 2;
            const int noteH = KEY_HEIGHT - 4;

            // With no channel selected, all notes are filled. Once a channel is
            // selected, only that channel stays filled and the others are hollow.
            const bool channelFilled =
                (selectedChannel_ < 0 ||
                    selectedChannel_ == note.channel);

            const bool filled = channelFilled;
            if (filled)
            {
                if (note.isVirtual)
                {
                    if (note.channel == 1)
                        fl_color(fl_rgb_color(180, 207, 239));
                    else if (note.channel == 2)
                        fl_color(fl_rgb_color(244, 190, 190));
                    else if (note.channel == 3)
                        fl_color(fl_rgb_color(181, 224, 193));
                    else
                        fl_color(fl_rgb_color(210, 210, 210));
                }
                else if (note.channel == 1)
                    fl_color(fl_rgb_color(55, 135, 230));
                else if (note.channel == 2)
                    fl_color(fl_rgb_color(225, 75, 75));
                else if (note.channel == 3)
                    fl_color(fl_rgb_color(55, 175, 95));
                else
                    fl_color(fl_rgb_color(145, 145, 145));
                fl_rectf(noteX, noteY, noteWidth, noteH);
            }

            // Filled notes use a black outline. Hollow notes use their channel color.
            if (filled)
                fl_color(FL_BLACK);
            else if (note.channel == 1)
                fl_color(fl_rgb_color(55, 135, 230));
            else if (note.channel == 2)
                fl_color(fl_rgb_color(225, 75, 75));
            else if (note.channel == 3)
                fl_color(fl_rgb_color(55, 175, 95));
            else
                fl_color(fl_rgb_color(145, 145, 145));
            if (note.isVirtual)
                fl_line_style(FL_DASH, 1);
            fl_line(noteX, noteY, noteEndX - 1, noteY);
            fl_line(noteX, noteY + noteH - 1, noteEndX - 1, noteY + noteH - 1);
            fl_line(noteX, noteY, noteX, noteY + noteH - 1);
            fl_line(noteEndX - 1, noteY, noteEndX - 1, noteY + noteH - 1);
            if (note.isVirtual)
                fl_line_style(0);
        }
    }

    // Draw tempo and command markers compactly above each note.
    // Order: volume -> duty_cycle -> pitch_envelope -> tempo -> note.
    auto markerOrder = [](const PianoRollNote& note)
    {
    // Top to bottom:
    // number_of_note_tied
    // modulator
    // volume_envelope
    // base_note
    // volume / triangle_note_length
    // duty_cycle / noise_duty_cycle
    // pitch_envelope
    // tempo
    // note duration

    if (note.isCommandMarker)
    {
        if (note.commandName == "number_of_note_tied")
            return 0;

        if (note.commandName == "modulator")
            return 1;

        if (note.commandName == "volume_envelope")
            return 2;

        if (note.commandName == "base_note")
            return 3;

        if (note.commandName == "volume" ||
            note.commandName == "triangle_note_length")
            return 4;

        if (note.commandName == "duty_cycle" ||
            note.commandName == "noise_duty_cycle")
            return 5;

        if (note.commandName == "pitch_envelope")
            return 6;
    }

    if (note.isTempoMarker)
        return 7;

    return 8; // note duration
    };
    const auto getMarkerDisplayKey =
        [this](const PianoRollNote& note)
        {
            if (note.sourceNoteIndex < tieDisplayKeys_.size())
            {
                const int mappedKey =
                    tieDisplayKeys_[note.sourceNoteIndex];

                if (mappedKey >= 0 && mappedKey < NUM_KEYS)
                    return mappedKey;
            }

            return note.key;
        };
    std::vector<const PianoRollNote*> markers;
    for (const PianoRollNote* notePtr : visibleNotes)
    {
        const auto& note = *notePtr;

        // Only show markers when a channel is explicitly selected
        // via MenuBar -> Edit -> Channel.
        if (selectedChannel_ < 0 ||
            note.channel != selectedChannel_)
        {
            continue;
        }
        // Hide trailing pitch_envelope markers that are anchored
        // to the previous note instead of the following note.
        // Markers before a note keep their original display behavior.
        if (note.isCommandMarker &&
    (note.commandName == "pitch_envelope" ||
     note.commandName == "duty_cycle" ||
     note.commandName == "volume" ||
     note.commandName == "triangle_note_length" ||
     note.commandName == "volume_envelope" ||
     note.commandName == "modulator" ||
     note.commandName == "noise_duty_cycle"))
        {
            const bool hasFollowingNote = std::any_of(
                notes_.begin(), notes_.end(),
                [&note](const PianoRollNote& candidate)
                {
                    return !candidate.isRest &&
                        !candidate.isLoopPoint &&
                        !candidate.isTempoMarker &&
                        !candidate.isCommandMarker &&
                        candidate.channel == note.channel &&
                        candidate.sourceNoteIndex == note.sourceNoteIndex &&
                        candidate.isVirtual == note.isVirtual &&
                        candidate.startBeat == note.startBeat;
                });

            if (!hasFollowingNote)
                continue;
        }

        if ((note.isTempoMarker || note.isCommandMarker) &&
            note.key >= 0 && note.key < NUM_KEYS)
        {
            markers.push_back(notePtr);
        }
    }

    // Group by note position and channel, then sort each group.
    std::stable_sort(markers.begin(), markers.end(),
        [&](const PianoRollNote* a, const PianoRollNote* b)
        {
            if (a->channel != b->channel)
                return a->channel < b->channel;
            if (a->startBeat != b->startBeat)
                return a->startBeat < b->startBeat;
            if (a->key != b->key)
                return a->key < b->key;
            if (a->channel == 4)
                return markerOrder(*a) > markerOrder(*b);

            return markerOrder(*a) < markerOrder(*b);
        });

    for (size_t i = 0; i < markers.size(); )
    {
        size_t groupEnd = i + 1;
        while (groupEnd < markers.size() &&
               markers[groupEnd]->channel == markers[i]->channel &&
               markers[groupEnd]->startBeat == markers[i]->startBeat &&
               markers[groupEnd]->key == markers[i]->key)
        {
            ++groupEnd;
        }

        const int markerCount = static_cast<int>(groupEnd - i);

        for (size_t j = i; j < groupEnd; ++j)
        {
            const auto& note = *markers[j];
            const int markerX = x() + note.startBeat;
            const int markerIndex = static_cast<int>(j - i);
            const int markerDisplayKey =
                getMarkerDisplayKey(note);
            const int noteY = keyToY(markerDisplayKey) + 2;
            int markerY;

            if (note.channel == 4)
            {
                // Noise channel: draw markers below the note.
                // Order from top to bottom:
                // tempo -> pitch_envelope -> duty_cycle -> volume.
                markerY = noteY + KEY_HEIGHT - 4
                    + markerIndex * 10;
            }
            else
            {
                // Other channels: keep markers above the note.
                markerY = noteY
                    - (markerCount - markerIndex) * 10;
            }

            // Preserve the original channel-selection behavior:
            // selected channel is filled; other channels are hollow.
            const bool filled =
                (selectedChannel_ < 0 || selectedChannel_ == note.channel);

            if (note.isCommandMarker)
            {
                if (note.commandName == "number_of_note_tied")
                    fl_color(fl_rgb_color(0, 200, 255));
                else if (note.commandName == "modulator")
                    fl_color(fl_rgb_color(0, 200, 160));
                else if (note.commandName == "volume_envelope")
                    fl_color(fl_rgb_color(154, 205, 50));
                else if (note.commandName == "base_note")
                    fl_color(fl_rgb_color(255, 165, 0));
                else if (note.commandName == "volume" || note.commandName == "triangle_note_length")
                fl_color(fl_rgb_color(255, 0, 128));
                else if (note.commandName == "duty_cycle" || note.commandName == "noise_duty_cycle")
                    fl_color(fl_rgb_color(0, 255, 255));
                else if (note.commandName == "pitch_envelope")
                    fl_color(fl_rgb_color(255, 255, 0));
                else
                    fl_color(FL_GRAY);
            }
            else
            {
                fl_color(fl_rgb_color(255, 0, 255));
            }


            const Fl_Color markerColor = fl_color();

            if (note.isVirtual)
            {
                // Virtual command markers use a lighter version of their
                // original command color, matching virtual note blocks.
                const Fl_Color virtualMarkerColor =
                    fl_color_average(markerColor, FL_WHITE, 0.5f);

                if (filled)
                {
                    fl_color(virtualMarkerColor);
                    fl_rectf(markerX, markerY, 10, 10);
                }

                fl_color(filled ? FL_BLACK : virtualMarkerColor);
                fl_line_style(FL_DASH, 1);
            }
            else
            {
                if (filled)
                    fl_rectf(markerX, markerY, 10, 10);

                fl_color(filled ? FL_BLACK : markerColor);
                fl_line_style(FL_SOLID, 0);
            }

            fl_rect(markerX, markerY, 10, 10);
            fl_line_style(FL_SOLID, 0);

        }

        i = groupEnd;
    }

    fl_color(fl_rgb_color(150, 150, 150));
    fl_rect(x(), y(), w(), h());

    // Keep the playhead as a logically separate overlay pass. It is painted
    // last, so notes and the roll border cannot obscure it at the right edge.
    drawPlayheadOverlay(visibleLeft, visibleRight);
    fl_pop_clip();
}

void PianoRoll::drawPlayheadOverlay(
    int visibleLeft,
    int visibleRight)
{
    // During playback, the fixed viewport-level PlayheadOverlay is the sole
    // owner of the red playhead. Do not paint a second line inside the
    // scrollable PianoRoll. Pause/Stop/Seek clear this flag and retain the
    // normal timeline-coordinate playhead behavior.
    if (playheadPinnedToViewport_ || playbackPosition_ < 0 || w() <= 0)
        return;

    // Normal editing / paused / seek mode: draw in timeline coordinates.
    if (playbackPosition_ > w())
        return;

    const int px = x() + (std::min)(
        playbackPosition_,
        w() - 1
        );

    // Only draw inside the current visible clip.
    if (px < visibleLeft - 2 ||
        px > visibleRight + 1)
        return;

    fl_color(fl_rgb_color(255, 80, 30));
    fl_line_style(FL_SOLID, 2);

    fl_line(
        px,
        y(),
        px,
        y() + h() - 1
    );

    fl_line_style(FL_SOLID, 0);
}

void PianoRoll::drawRows(int visibleLeft, int visibleRight)
{
    const Fl_Color gridColor = fl_rgb_color(205, 205, 205);
    const int visibleWidth = visibleRight - visibleLeft;

    for (int key = 0; key < NUM_KEYS; ++key)
    {
        const int yy = keyToY(key);
        fl_color(isBlackKey(key)
            ? fl_rgb_color(192, 192, 192)
            : fl_rgb_color(245, 245, 245));
        fl_rectf(visibleLeft, yy, visibleWidth, KEY_HEIGHT);

        fl_color(gridColor);
        fl_line(visibleLeft, yy + KEY_HEIGHT - 1,
            visibleRight, yy + KEY_HEIGHT - 1);
    }
}


void PianoRoll::drawVerticalGrid(int visibleLeft, int visibleRight)
{
    const Fl_Color gridColor = fl_rgb_color(205, 205, 205);

    // One grid unit is 96 pixels.
    // Start at the first grid line at or immediately before visibleLeft.
    const int localLeft = visibleLeft - x();
    const int firstGrid =
        (localLeft / PIXELS_PER_GRID) * PIXELS_PER_GRID;

    fl_color(gridColor);

    for (int localX = firstGrid;
        x() + localX < visibleRight;
        localX += PIXELS_PER_GRID)
    {
        const int xx = x() + localX;

        if (xx >= visibleLeft)
            fl_line(xx, y(), xx, y() + h());
    }
}


int PianoRoll::handle(int event)
{
    switch (event)
    {
    case FL_PUSH:
    {
        const int mouseX = Fl::event_x();
        const int mouseY = Fl::event_y();
        const bool inside = mouseX >= x() && mouseX < x() + w() &&
                            mouseY >= y() && mouseY < y() + h();
        if (!inside)
            break;

        // Right-click to place the red playback playhead at the clicked
        // timeline position. x() is the scrolled widget's current screen
        // origin, so subtracting it gives the content-relative pixel offset.
        if (Fl::event_button() == FL_RIGHT_MOUSE)
        {
            const int timelinePosition = (std::max)(0, mouseX - x());
            if (seekCallback_)
                seekCallback_(timelinePosition);
            else
                setPlaybackPosition(timelinePosition);
            redraw();
            return 1;
        }

        if (Fl::event_button() == FL_LEFT_MOUSE)
            return 1;
        break;
    }
    default:
        break;
    }
    return Fl_Widget::handle(event);
}
