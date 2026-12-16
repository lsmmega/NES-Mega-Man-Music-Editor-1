#include "AsmEditor.h"
#include "AsmEditorInternal.h"
#include "AsmParser.h"
#include "PianoKeyboard.h"
#include "PianoRoll.h"
#include "StatusBar.h"
#include "MeasureRuler.h"
#include "Playback.h"
#include <FL/fl_ask.H>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

using AsmEditorInternal::calculateMediaDuration;
using AsmEditorInternal::prepareAsmForPianoRoll;

void refreshPianoRollFromNotes(
    AsmEditorContext* context,
    const std::vector<PianoRollNote>& notes)
{
    if (!context)
        return;
    // All callers provide notes produced by prepareAsmForPianoRoll().
    // Set the state before setNotes() triggers playback snapshot rebuilding.
    if (context->playback)
        context->playback->setAsmChannelEndMarkersValidated(true);

    if (!context->roll)
        return;
    // Keep the user's current vertical position while refreshing the notes.
    // The new song content may have a smaller height, so clamp only if the old
    // offset is no longer reachable after FLTK recalculates the scroll range.
    const int previousY = context->scroll ? context->scroll->yposition() : 0;

    context->roll->setNotes(notes);
    // Update StatusBar from the newly parsed ASM data.
    if (context->statusBar)
    {
        context->statusBar->setDuration(calculateMediaDuration(notes));

        int activeTempo = 0;
        int latestTempoPosition = -1;

        for (const auto& note : notes)
        {
            if (!note.isTempoMarker ||
                note.tempoValue <= 0 ||
                note.startBeat > 0)
                continue;

            if (note.startBeat >= latestTempoPosition)
            {
                latestTempoPosition = note.startBeat;
                activeTempo = note.tempoValue;
            }
        }

        context->statusBar->setTempo(activeTempo);
    }

    if (context->scroll)
    {
        context->scroll->init_sizes();
        const int maxY = (std::max)(0, context->roll->h() - context->scroll->h());
        const int targetY = (std::min)(maxY, (std::max)(0, previousY));
        // Preserve vertical scrolling; the horizontal preview continues to reset
        // to the beginning as before.
        context->scroll->scroll_to(0, targetY);
        context->scroll->init_sizes();
        context->scroll->redraw();
    }
    if (context->ruler)
        context->ruler->setContentWidth(context->roll->w());
    if (context->horizontalBar && context->scroll)
    {
        const int contentWidth = (std::max)(1, context->roll->w());
        const int viewportWidth = (std::max)(1, context->scroll->w());
        const int maxScroll = (std::max)(0, contentWidth - viewportWidth);
        context->horizontalBar->bounds(0, maxScroll);
        context->horizontalBar->slider_size(
            (std::min)(1.0, static_cast<double>(viewportWidth) / contentWidth));
        context->horizontalBar->value(0);
        context->horizontalBar->redraw();
    }
}
bool refreshPianoRollFromAsm(
    AsmEditorContext* context,
    const std::string& content)
{
    if (!context || !context->roll)
        return false;

    std::vector<PianoRollNote> notes;
    std::string preparationError;
    std::vector<std::string> validationWarnings;

    if (!prepareAsmForPianoRoll(
        content,
        notes,
        preparationError,
        validationWarnings))
    {
        fl_alert("%s", preparationError.c_str());
        return false;
    }

    refreshPianoRollFromNotes(context, notes);
    return true;
}
// Refresh the piano-roll preview from the text currently in Text Editor.
// This deliberately does not write the buffer to disk.
void refreshAsmPreviewCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context = static_cast<AsmEditorContext*>(data);
    if (!context || !context->preview)
        return;
    // An untitled document created with File > New is a valid editing state.
    // Refresh its text into the piano roll without requiring a disk-backed path.
    char* text = context->preview->editorBufferText();
    const std::string content = text ? text : "";
    std::free(text);

    if (!refreshPianoRollFromAsm(context, content))
        return;

    updateChannelMenuAvailability(context, content);
}
