
#pragma once

#ifndef PLAYBACK_WORKER_H
#define PLAYBACK_WORKER_H

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <chrono>
#include <future>
#include <utility>
#include <vector>
#include "PlaybackDocumentSnapshot.h"
#include "PlaybackNoteState.h"
class KeyboardAudio;
namespace PlaybackDetail
{
    enum class PlaybackCommandType
    {
        Play,
        Pause,
        Toggle,
        Stop,
        Seek,
        ResetDocument,
        LoadDocument,
        BindKeyboardAudio,
        UnbindKeyboardAudio,
        Shutdown
    };

    struct PlaybackCommand
    {
        PlaybackCommandType type = PlaybackCommandType::Stop;
        int position = 0;
        std::shared_ptr<const PlaybackDocumentSnapshot> document;
        // Reports whether command processing and its required audio operation succeeded.
        std::shared_ptr<std::promise<bool>> completion;
        ::KeyboardAudio* keyboardAudio = nullptr;
    };

    enum class PlaybackWorkerState
    {
        Stopped,
        Playing,
        Paused,
        Draining
    };

    struct PlaybackWorkerSnapshot
    {
        PlaybackWorkerState state =
            PlaybackWorkerState::Stopped;
        double position = 0;
        double elapsedPlaybackSeconds = 0;
        int activeTempo = 0;
        bool documentLoaded = false;
        bool playbackFinished = false;
        // True when automatic audio-output recovery failed.
        bool audioOutputRecoveryFailed = false;
        std::uint64_t loopWrapCount = 0;
        std::uint64_t generation = 0;
        std::vector<std::pair<int, int>> activeNotes;

        // True after the first virtual-preview pass reaches playbackEnd.
        bool virtualPreviewCompleted = false;
    };
}

class PlaybackWorker
{
public:
    // 绑定音频对象，并等待 Worker 完成绑定。
    bool bindKeyboardAudioAndWait(KeyboardAudio* audio);

    // 解除绑定，并等待 Worker 确认不再访问原音频对象。
    bool unbindKeyboardAudioAndWait();
    bool resetDocumentAndWait();
    PlaybackWorker();
    ~PlaybackWorker();

    PlaybackWorker(const PlaybackWorker&) = delete;
    PlaybackWorker& operator=(const PlaybackWorker&) = delete;

    void start();
    void shutdown();

    // 发布完整不可变文档快照，并等待 Worker 完成处理。
    // nullptr 表示当前文档被清除。
    bool setDocumentSnapshotAndWait(
        std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot> document
    );

    // 播放控制命令接口。
    void requestPlay();
    bool requestPlayAndWait();

    void requestPause();
    bool requestPauseAndWait();

    void requestToggle();

    void requestStop();
    bool requestStopAndWait();

    void requestSeek(int position);
    bool requestSeekAndWait(int position);

    PlaybackDetail::PlaybackWorkerSnapshot getSnapshot() const;

private:
    PlaybackDetail::PlaybackNoteEventState noteEventState_;

    std::vector<std::pair<int, int>> workerActiveNotes_;

    void updateNoteState();
    void clearNoteEventPointers();
    // 仅由 Worker 线程访问，不拥有 KeyboardAudio 对象。
    ::KeyboardAudio* workerKeyboardAudio_ = nullptr;
    using Command = PlaybackDetail::PlaybackCommand;

    void enqueueCommand(const Command& command);

    bool waitForCommand(
        std::stop_token stopToken,
        Command& command
    );

    bool waitForCommandOrInterval(
        std::stop_token stopToken,
        Command& command
    );

    void workerLoop(std::stop_token stopToken);
    bool processCommand(const Command& command);

    void advancePlayback(double elapsedSeconds);
    void settlePlaybackClock();
    void updateSnapshot();
    // 向绑定的 KeyboardAudio 发布音乐时间轴传输命令。
    // 只由 PlaybackWorker 线程调用。
    enum class AudioTransportEvent
    {
        Start,
        Pause,
        Resume,
        Stop,
        Seek
    };

    bool notifyAudioTimeline(
        AudioTransportEvent event,
        double position = 0.0);

    void notifyAudioTimelineDocumentSnapshot(
        std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
            snapshot);
    int findActiveTempo(double position) const;
    double calculateElapsedTimeAtPosition(double position) const;

    mutable std::mutex mutex_;
    std::condition_variable_any condition_;

    std::deque<Command> commands_;

    PlaybackDetail::PlaybackWorkerSnapshot snapshot_;

    // 只由 Worker 线程访问的完整文档快照。
    std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
        workerDocumentSnapshot_;

    // 以下字段只由 Worker 线程访问。
    // updateSnapshot() 负责将它们发布到线程安全快照。
    bool documentLoaded_ = false;
    bool playbackFinished_ = false;
    // Only accessed by the PlaybackWorker thread.
    bool audioOutputRecoveryFailed_ = false;
    std::uint64_t loopWrapCount_ = 0;
    std::uint64_t generation_ = 0;
    std::jthread workerThread_;

    std::mutex lifecycleMutex_;

    // 以下状态只允许 Worker 线程访问。
    PlaybackDetail::PlaybackWorkerState state_ =
        PlaybackDetail::PlaybackWorkerState::Stopped;

    double position_ = 0.0;
    double elapsedPlaybackSeconds_ = 0.0;

    bool virtualPreviewCompleted_ = false;

    std::chrono::steady_clock::time_point lastTickTime_{};

    bool started_ = false;
    bool shuttingDown_ = false;
};

#endif
