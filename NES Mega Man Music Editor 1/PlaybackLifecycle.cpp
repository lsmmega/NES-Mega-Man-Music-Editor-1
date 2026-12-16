#include "Playback.h"
#include "MeasureRuler.h"

#include <FL/Fl.H>
#include <chrono>

PlaybackController::PlaybackController()
{
    playbackWorker_.start();
}
PlaybackController::~PlaybackController()
{
    // The UI widgets may already have been destroyed.
    // Only remove the timer here; never dereference UI pointers.
    Fl::remove_timeout(timerCallback, this);

    // Stop and join the playback worker before destroying the controller.
    playbackWorker_.shutdown();
}

void PlaybackController::detach()
{
    // 等待 Worker 停止访问 KeyboardAudio。
    // 此屏障必须先于 main() 中的 keyboardAudio.shutdown()。
    const bool unbound =
        playbackWorker_.unbindKeyboardAudioAndWait();

    if (!unbound)
    {
        // 无法确认解绑时，直接停止并等待 Worker 完全退出。
        // 这样可以确保 Worker 不会继续访问 KeyboardAudio。
        playbackWorker_.shutdown();
    }

    keyboardAudioBound_ = false;

    // Cancel any pending callback before releasing the controller's
    // references to the UI objects.
    Fl::remove_timeout(timerCallback, this);
    // 只有成功完成解绑屏障时，才继续调用 KeyboardAudio。
    if (keyboard_ && unbound) {
        keyboard_->stopTimelineAudio();
        keyboard_->setAudioPreviewEnabled(true);
    }

    playing_ = false;
    paused_ = false;
    documentLoaded_ = false;
    asmChannelEndMarkersValidated_ = false;
    // 等待 Worker 完成文档重置。
    playbackWorker_.resetDocumentAndWait();

    // 然后释放 Controller 持有的旧音符快照。
    playbackNotesSnapshot_.reset();
    playbackDocumentSnapshot_.reset();

    virtualPreviewCompleted_ = false;

    // PianoRoll is still alive when detach() is explicitly called.
    if (roll_)
    {
        roll_->setSeekCallback({});
        roll_->setDocumentResetCallback({});
        roll_->setDocumentUpdatedCallback({});
    }

    roll_ = nullptr;
    keyboard_ = nullptr;
    scroll_ = nullptr;
    horizontalBar_ = nullptr;
    ruler_ = nullptr;
    playheadOverlay_ = nullptr;
    menuBar_ = nullptr;
    statusBar_ = nullptr;

    metadata_ = PlaybackMetadata{};
    position_ = 0.0;
    elapsedPlaybackSeconds_ = 0.0;
    lastTickTime_ = {};
}

void PlaybackController::attach(PianoRoll* roll, PianoKeyboard* keyboard, Fl_Scroll* scroll, Fl_Scrollbar* horizontalBar, MeasureRuler* ruler, Fl_Widget* playheadOverlay)
{
    if (roll_ || keyboard_ || playing_ || paused_)
        detach();

    roll_ = roll;
    keyboard_ = keyboard;
    scroll_ = scroll;
    horizontalBar_ = horizontalBar;
    ruler_ = ruler;
    playheadOverlay_ = playheadOverlay;
    keyboardAudioBound_ = false;
    // 将 KeyboardAudio 对象绑定到 PlaybackWorker。
    // Worker 不会接触 PianoKeyboard。
    if (keyboard_)
    {
        KeyboardAudio* audio =
            keyboard_->getKeyboardAudio();

        if (audio)
        {
            keyboardAudioBound_ =
                playbackWorker_.bindKeyboardAudioAndWait(audio);
        }
    }
    if (playheadOverlay_) playheadOverlay_->hide();
    if (roll_) {
        roll_->setSeekCallback([this](int timelinePosition) {
            seekTo(timelinePosition);
            });
        roll_->setDocumentResetCallback([this]() {
            // Stop any pending playback from the previous document and
            // initialize the red playhead to the timeline origin.
            playing_ = false;
            paused_ = false;
            Fl::remove_timeout(timerCallback, this);

            if (keyboard_) {
                keyboard_->stopTimelineAudio();
                keyboard_->setAudioPreviewEnabled(true);
            }

           // Document Reset Callback
            if (playbackWorker_.resetDocumentAndWait())
            {
                const auto snapshot =
                    playbackWorker_.getSnapshot();

                documentLoaded_ = snapshot.documentLoaded;
                position_ = snapshot.position;
                elapsedPlaybackSeconds_ =
                    snapshot.elapsedPlaybackSeconds;
            }
            else
            {
                documentLoaded_ = false;
                position_ = 0.0;
                elapsedPlaybackSeconds_ = 0.0;
            }

           playing_ = false;
           paused_ = false;
           updatePlayMenuState();
           // 原有的 GUI 清理代码保持不变。

           playbackNotesSnapshot_.reset();
           playbackDocumentSnapshot_.reset();
           virtualPreviewCompleted_ = false;

            position_ = 0.0;
            elapsedPlaybackSeconds_ = 0.0;
            lastTickTime_ = std::chrono::steady_clock::now();
            if (keyboard_)
                keyboard_->setPlaybackNote(-1, 0);
            if (playheadOverlay_) { playheadOverlay_->hide(); playheadOverlay_->redraw(); }
            if (roll_) {
                roll_->setPlayheadPinnedToViewport(false);
                roll_->setPlaybackPosition(-1);
                roll_->redraw();
            }
            if (ruler_)
                ruler_->redraw();

            });
        // Rebuild static playback data only after PianoRoll has installed the
        // new notes. The reset callback above intentionally runs before that.
        roll_->setDocumentUpdatedCallback([this]() {
            const bool published = rebuildPlaybackMetadata();
            setDocumentLoaded(published);
            });
    }
    rebuildPlaybackMetadata();
    refreshActiveNote();
}