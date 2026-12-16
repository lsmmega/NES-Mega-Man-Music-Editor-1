#include "Playback.h"
#include "PlaybackInternal.h"
#include "StatusBar.h"
#include "MeasureRuler.h"

#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <FL/fl_ask.H>
#include <chrono>

using PlaybackInternal::TIMER_INTERVAL;

void PlaybackController::setMenuBar(Fl_Menu_Bar* menuBar)
{
    menuBar_ = menuBar;
    updatePlayMenuState();
}
void PlaybackController::setDocumentLoaded(bool loaded)
{
    documentLoaded_ = loaded;
    updatePlayMenuState();
}
void PlaybackController::setStatusBar(StatusBar* statusBar)
{
    statusBar_ = statusBar;
}

void PlaybackController::updatePlayMenuState()
{
    if (!menuBar_)
        return;

    const int playIndex = menuBar_->find_index("Play/Play");
    const int pauseIndex = menuBar_->find_index("Play/Pause");
    const int stopIndex = menuBar_->find_index("Play/Stop");

    if (playIndex >= 0)
        menuBar_->mode(playIndex, (!documentLoaded_ || playing_) ? FL_MENU_INACTIVE : 0);
    if (pauseIndex >= 0)
        menuBar_->mode(pauseIndex, (!documentLoaded_ || !playing_) ? FL_MENU_INACTIVE : 0);
    if (stopIndex >= 0)
        menuBar_->mode(stopIndex, (!documentLoaded_ || (!playing_ && !paused_)) ? FL_MENU_INACTIVE : 0);
    menuBar_->redraw();
}

void PlaybackController::play()
{
    if (!documentLoaded_ || !roll_ || !keyboard_ || playing_)
        return;

    // Ask the Playback Worker to start playback.
    // Wait until its state and snapshot have been updated.
    if (!playbackWorker_.requestPlayAndWait())
        return;

    const auto snapshot = playbackWorker_.getSnapshot();

    // The Worker may reject playback if no document is loaded.
    if (snapshot.state != PlaybackDetail::PlaybackWorkerState::Playing)
    {
        position_ = snapshot.position;
        elapsedPlaybackSeconds_ = snapshot.elapsedPlaybackSeconds;
        playing_ = false;
        paused_ = (snapshot.state == PlaybackDetail::PlaybackWorkerState::Paused);
        documentLoaded_ = snapshot.documentLoaded;
        updatePlayMenuState();
        return;
    }

    // Synchronize the Controller's GUI-facing state with the Worker.
    position_ = snapshot.position;
    elapsedPlaybackSeconds_ = snapshot.elapsedPlaybackSeconds;
    playing_ = true;
    paused_ = false;
    documentLoaded_ = snapshot.documentLoaded;

    keyboard_->setAudioPreviewEnabled(false);
    refreshActiveNote();

    // Playback uses the fixed viewport-level overlay, not the timeline-
    // coordinate playhead retained by PianoRoll from a previous seek/pause.
    // Clear that stored position before switching render modes so an old
    // playhead inside the visible measures cannot reappear during playback.
    roll_->setPlaybackPosition(-1);
    roll_->setPlayheadPinnedToViewport(true);

    // Repaint the scroll container as well as the PianoRoll child. The old
    // timeline-coordinate playhead may already have been painted into the
    // scroll viewport (for example after positioning at measure 3). A child-
    // only redraw can leave that previous line visible as stale pixels.
    if (scroll_)
        scroll_->redraw();

    if (playheadOverlay_)
    {
        // Defer showing the viewport overlay until the first playback tick.
        // Showing it here during the Play transition can trigger an unwanted
        // repaint of the scrollable PianoRoll at the previous timeline position.
        playheadOverlay_->redraw();
    }

    // The FLTK timer now refreshes the GUI from Worker snapshots.
    // It must no longer advance the playback clock.
    Fl::remove_timeout(timerCallback, this);
    Fl::add_timeout(TIMER_INTERVAL, timerCallback, this);

    updatePlayMenuState();
}

void PlaybackController::pause()
{
    if (!playing_)
        return;

    // Wait until the Worker settles its playback clock and processes Pause.
    if (!playbackWorker_.requestPauseAndWait())
        return;

    const auto snapshot = playbackWorker_.getSnapshot();
    // Draining cannot be paused. Keep GUI refresh active until
    // the Worker finishes draining the PCM output queues.
    if (snapshot.state ==
        PlaybackDetail::PlaybackWorkerState::Draining)
        return;

    // Synchronize the GUI-facing state with the Worker.
    position_ = snapshot.position;
    elapsedPlaybackSeconds_ = snapshot.elapsedPlaybackSeconds;
    documentLoaded_ = snapshot.documentLoaded;

    // Playback may have naturally finished while the Worker was
    // settling the clock. Leave the GUI timer active so tick() can
    // handle the natural-finish cleanup.
    if (snapshot.playbackFinished)
        return;

    playing_ = (snapshot.state == PlaybackDetail::PlaybackWorkerState::Playing);
    paused_ = (snapshot.state == PlaybackDetail::PlaybackWorkerState::Paused);

    // Stop GUI refresh scheduling only after the Worker has paused.
    Fl::remove_timeout(timerCallback, this);

    if (keyboard_)
    {
        // 必须等待 Audio Worker 真正应用静音请求，
        // 然后才重新开放手动试听。
        if (keyboard_->stopTimelineAudioAndWait())
            keyboard_->setAudioPreviewEnabled(true);
    }

    if (keyboard_)
        keyboard_->setPlaybackNote(-1, 0);

    // Playback uses the fixed viewport overlay. Once paused, hide that
    // overlay before returning to PianoRoll's timeline-coordinate playhead.
    // Without this transition the overlay remains visible across Pause -> Play
    // and can overlap the playhead after the user changes the keyboard edge.
    if (playheadOverlay_)
    {
        playheadOverlay_->hide();
        playheadOverlay_->redraw();
    }

    if (roll_)
    {
        roll_->setPlayheadPinnedToViewport(false);
        roll_->setPlaybackPosition(static_cast<int>(position_));
        roll_->redraw();
    }

    updatePlayMenuState();
}

void PlaybackController::toggle()
{
    if (playing_)
        pause();
    else
        play();
}

void PlaybackController::stop()
{
    // Wait until the Worker has processed Stop and reset its playback state.
    const bool audioStopSucceeded =
        playbackWorker_.requestStopAndWait();

    const auto snapshot = playbackWorker_.getSnapshot();
    // A failed audio flush must not leave the GUI in the Playing state.
    // The Worker still publishes Stopped, while audio preview remains disabled.
    if (!audioStopSucceeded &&
        snapshot.state != PlaybackDetail::PlaybackWorkerState::Stopped)
    {
        return;
    }

    // Synchronize the Controller's GUI-facing state.
    playing_ = false;
    paused_ = false;
    documentLoaded_ = snapshot.documentLoaded;
    position_ = snapshot.position;
    elapsedPlaybackSeconds_ = snapshot.elapsedPlaybackSeconds;

    Fl::remove_timeout(timerCallback, this);

    virtualPreviewCompleted_ = false;

    if (keyboard_)
    {
        keyboard_->stopTimelineAudio();
        keyboard_->setAudioPreviewEnabled(audioStopSucceeded);
    }

    position_ = 0.0;
    elapsedPlaybackSeconds_ = 0.0;

    if (statusBar_)
        statusBar_->setTimestamp(0.0);

    if (scroll_)
        scroll_->scroll_to(0, scroll_->yposition());

    if (horizontalBar_)
        horizontalBar_->value(0);

    if (ruler_)
        ruler_->redraw();

    if (playheadOverlay_)
    {
        playheadOverlay_->hide();
        playheadOverlay_->redraw();
    }

    if (roll_)
    {
        roll_->setPlayheadPinnedToViewport(false);
        roll_->setPlaybackPosition(-1);

        // Stop must erase the playhead that was drawn at the paused position.
        // After Pause, playheadPinnedToViewport_ is already false, so the
        // mode setter may return without requesting a full repaint. The
        // position setter only marks FL_DAMAGE_USER1; force a full repaint
        // here so the old timeline-coordinate line is painted over.
        roll_->damage(FL_DAMAGE_ALL);
        roll_->redraw();
    }

    // The playhead is drawn inside the scrollable child. After Stop resets the
    // horizontal scroll position, Fl_Scroll may reuse/blit its previous
    // viewport pixels. Invalidate the scroll viewport as well as the child so
    // the paused playhead cannot survive as stale pixels in the viewport.
    if (scroll_)
    {
        scroll_->damage(FL_DAMAGE_ALL);
        scroll_->redraw();
    }

    // Final safety net: repaint the owning window after both the child and
    // scroll viewport have been invalidated. This clears any pixels left by
    // Fl_Scroll's scroll_to() copy operation.
    if (roll_ && roll_->window())
        roll_->window()->redraw();

    if (keyboard_)
        keyboard_->setPlaybackNote(-1, 0);

    updatePlayMenuState();

    if (!audioStopSucceeded)
    {
        fl_alert(
            "Audio output could not be cleared. "
            "Audio preview has been disabled to avoid further audio access."
        );
    }
}

void PlaybackController::playCallback(Fl_Widget*, void* data)
{
    if (data) static_cast<PlaybackController*>(data)->play();
}
void PlaybackController::pauseCallback(Fl_Widget*, void* data)
{
    if (data)
    {
        auto* controller =
            static_cast<PlaybackController*>(data);
        controller->pause();
    }
}
void PlaybackController::toggleCallback(Fl_Widget*, void* data)
{
    if (data)
    {
        auto* controller =
            static_cast<PlaybackController*>(data);
        controller->toggle();
    }
}
void PlaybackController::stopCallback(Fl_Widget*, void* data)
{
    if (data)
    {
        auto* controller =
            static_cast<PlaybackController*>(data);
        controller->stop();
    }
}
void playbackPlayCallback(Fl_Widget* w, void* data) { PlaybackController::playCallback(w, data); }
void playbackPauseCallback(Fl_Widget* w, void* data) { PlaybackController::pauseCallback(w, data); }
void playbackToggleCallback(Fl_Widget* w, void* data) { PlaybackController::toggleCallback(w, data); }
void playbackStopCallback(Fl_Widget* w, void* data) { PlaybackController::stopCallback(w, data); }