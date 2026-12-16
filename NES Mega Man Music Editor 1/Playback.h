#pragma once

#include <FL/Fl_Widget.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Scrollbar.H>
#include <vector>
#include <chrono>
#include <cstdint>
#include <memory>
#include "PianoRoll.h"
#include "PianoKeyboard.h"
#include "PlaybackMetadata.h"
#include "PlaybackDocumentSnapshot.h"
#include "PlaybackWorker.h"
#include "PlaybackNoteState.h"
#include <string>

class MeasureRuler;
class StatusBar;

namespace PlaybackDetail
{
    // 播放运行状态。
    //
    // 将播放位置、时间基准及播放运行状态集中管理，
    // 为后续分离播放调度与 GUI 更新建立边界。
    //
    // 本结构不负责播放逻辑，也不改变任何状态转换规则。
    struct PlaybackRuntimeState
    {

        bool documentLoaded_ = false;
        double position_ = 0.0;

        // Continuous elapsed playback time, independent of timeline seek position.
        double elapsedPlaybackSeconds_ = 0.0;
        std::chrono::steady_clock::time_point lastTickTime_{};

        bool playing_ = false;
        bool paused_ = false;

        // 首次播放时允许越过 loopEnd，播放 Parser 生成的虚拟预览音符。
        // 到达 playbackEnd 后跳回 loopStart，并恢复普通 loop 0 行为。
        // Pause/Resume 保留该状态；Stop、Seek 和元数据重建会重置。
        bool virtualPreviewCompleted_ = false;
    };
}

class PlaybackController : private PlaybackDetail::PlaybackRuntimeState
{
public:
    PlaybackController();
    ~PlaybackController();

    void attach(PianoRoll* roll, PianoKeyboard* keyboard, Fl_Scroll* scroll, Fl_Scrollbar* horizontalBar, MeasureRuler* ruler, Fl_Widget* playheadOverlay = nullptr);
    void detach();
    void setMenuBar(Fl_Menu_Bar* menuBar);
    void setStatusBar(StatusBar* statusBar);
    void setDocumentLoaded(bool loaded);
    void setAsmChannelEndMarkersValidated(bool validated);
    void play();
    void pause();
    void toggle(); // Retained for compatibility with existing callers.
    void stop();
    void seekTo(int timelinePosition);
    static void playCallback(Fl_Widget*, void* data);
    static void pauseCallback(Fl_Widget*, void* data);
    static void toggleCallback(Fl_Widget*, void* data);
    static void stopCallback(Fl_Widget*, void* data);
    // Read-only playback state for stability monitoring.
    bool isPlaying() const
    {
        return playing_;
    }

    bool isPaused() const
    {
        return paused_;
    }
    // 当前文档 Tie Group 音高不一致警告。
    bool hasTiePitchMismatch() const
    {
        return tiePitchMismatchGroupCount_ > 0;
    }

    std::size_t getTiePitchMismatchGroupCount() const
    {
        return tiePitchMismatchGroupCount_;
    }

    std::size_t getTiePitchMismatchNoteCount() const
    {
        return tiePitchMismatchNoteCount_;
    }
    const std::vector<std::size_t>&
        getTiePitchMismatchSourceLines() const
    {
        return tiePitchMismatchSourceLines_;
    }
private:
    // PlaybackWorker 是否已成功绑定 KeyboardAudio。
    bool keyboardAudioBound_ = false;

    // Validation state belonging to the currently installed ASM document.
    bool asmChannelEndMarkersValidated_ = false;
    // 当前文档中音高不一致的 Tie Group 数量及成员音符数量。
    std::size_t tiePitchMismatchGroupCount_ = 0;
    std::size_t tiePitchMismatchNoteCount_ = 0;
    // 保留旧类型名称，兼容拆分后的 Playback*.cpp 文件。
    using TempoPoint = PlaybackDetail::TempoPoint;
    using PlaybackMetadata = PlaybackDetail::PlaybackMetadata;
    static void timerCallback(void* data);
    void tick();
    void refreshActiveNote();
    bool rebuildPlaybackMetadata();
    void updatePlayMenuState();
    PlaybackDetail::PlaybackMetadata metadata_;
    std::shared_ptr<const std::vector<PianoRollNote>> playbackNotesSnapshot_;
    // GUI 高亮专用快照：保留真实音符和 Parser 生成的虚拟音符。
    // 不传递给 Worker，也不参与音频事件计算。
    std::shared_ptr<const std::vector<PianoRollNote>>
        pianoRollNotesSnapshot_;
    // Metadata 和 Notes 的统一不可变文档快照。
    std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
        playbackDocumentSnapshot_;
    // 独立播放线程基础设施
    PlaybackWorker playbackWorker_;

    std::uint64_t lastObservedGeneration_ = 0;
    std::uint64_t lastObservedLoopWrapCount_ = 0;

    // GUI 控件指针，仅由主线程访问
    PianoRoll* roll_ = nullptr;
    PianoKeyboard* keyboard_ = nullptr;
    Fl_Scroll* scroll_ = nullptr;
    Fl_Scrollbar* horizontalBar_ = nullptr;
    MeasureRuler* ruler_ = nullptr;
    Fl_Widget* playheadOverlay_ = nullptr;
    Fl_Menu_Bar* menuBar_ = nullptr;
    StatusBar* statusBar_ = nullptr;
    std::vector<std::size_t> tiePitchMismatchSourceLines_;
};

void playbackPlayCallback(Fl_Widget*, void* data);
void playbackPauseCallback(Fl_Widget*, void* data);
void playbackToggleCallback(Fl_Widget*, void* data);
void playbackStopCallback(Fl_Widget*, void* data);
