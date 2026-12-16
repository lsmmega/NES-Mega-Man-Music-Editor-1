#pragma once
#ifndef KEYBOARD_AUDIO_H
#define KEYBOARD_AUDIO_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <thread>
#include <mutex>
#include <deque>
#include <string>
#include "ApuPlaybackCore.h"
#include "AudioPlaybackEngine.h"
#include "AudioOutput.h"
#include "RegisterMonitor.h"
#include "TimelineRequestState.h"
namespace PlaybackDetail
{
    struct PlaybackDocumentSnapshot;
    struct PlaybackNoteEventState;
}

class KeyboardAudio
{
public:
    std::uint64_t getPcmUnderrunSamples() const
    {
        return audioOutput.getUnderrunSamples();
    }
    KeyboardAudio() = default;
    ~KeyboardAudio();

    KeyboardAudio(const KeyboardAudio&) = delete;
    KeyboardAudio& operator=(const KeyboardAudio&) = delete;
    KeyboardAudio(KeyboardAudio&&) = delete;
    KeyboardAudio& operator=(KeyboardAudio&&) = delete;
    bool initialize();
    // 手动试听仍然使用 Pulse 1。
    void playNote(int note);
    void playNote(int note, int channel);
    // 时间轴播放：两个参数分别对应 Pulse 1、Pulse 2。
    void setTimelineNotes(
        int pulse1Note,
        int pulse2Note,
        int pulse1Duty = 0,
        int pulse2Duty = 0,
        int pulse1Volume = 0,
        int pulse2Volume = 0,
        std::uint64_t pulse1TriggerId = 0,
        std::uint64_t pulse2TriggerId = 0,
        int noiseNote = -1,
        std::uint64_t noiseTriggerId = 0,
        int noiseDutyCycle = 0,
        int noiseVolume = 0,
        int noisePitchEnvelopeOffset = 0,
        int triangleNote = -1,
        std::uint64_t triangleTriggerId = 0,
        int triangleNoteLength = 0,
        int pulse1TimerOffset = 0,
        int pulse2TimerOffset = 0,
        int triangleTimerOffset = 0,
        bool pulse1Notecut = false,
        bool pulse2Notecut = false,
        bool triangleNotecut = false,
        bool noiseNotecut = false,
        bool pulse1VolumeEnabled = false,
        bool pulse2VolumeEnabled = false,
        bool noiseVolumeEnabled = false
    );
    // 音乐时间轴传输命令。
    // 命令由调用线程提交，由 audioWorkerLoop 在线程批次边界处理。
    enum class AudioTimelineCommandType
    {
        Start,
        Pause,
        Resume,
        Stop,
        Seek,
        SetDocumentSnapshot
    };

    void enqueueAudioTimelineCommand(
        AudioTimelineCommandType type,
        double position = 0.0);
    // 清理旧 PCM，并在 Audio Worker 仍暂停时提交新的时间轴命令。
    // 用于 Start、Seek、Stop，确保新旧音乐时间轴隔离。
    bool flushPcmBufferAndEnqueueAudioTimelineCommand(
        AudioTimelineCommandType type,
        double position = 0.0);


    void enqueueAudioTimelineDocumentSnapshot(
        std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
            snapshot
    );
    // 独立控制四个 APU 声道的音频输出。
    // channel: 1=Pulse 1, 2=Pulse 2, 3=Triangle, 4=Noise。
    void setChannelEnabled(int channel, bool enabled);
    void stopNote();
    void stopNote(int channel);

    // 清除当前请求，并等待 Audio Worker 实际应用静音请求。
    bool stopNoteAndWaitForAudioWorker();
    // Discard pending PCM from both the ring buffer and SDL stream.
    // Returns false if the flush cannot be completed.
    bool flushPcmBuffer();

    // Returns true when PCM timeline tracking is valid.
    // An uninitialized audio output has no pending PCM to track.
    bool isPcmOutputTrackingValid() const
    {
        if (!initialized.load(std::memory_order_acquire))
            return true;

        return audioOutput.isStreamTimelineTrackingValid();
    }
    // True when SDL rejected a PCM submission.
    bool isPcmOutputSubmissionFailed() const
    {
        if (!initialized.load(std::memory_order_acquire))
            return false;

        return audioOutput.isPcmSubmissionFailed();
    }


    // Returns true when all pending PCM has left the software
    // output queues. This does not guarantee physical speaker completion.
    bool isPcmOutputDrained()
    {
        if (!initialized.load(std::memory_order_acquire))
            return true;

        return audioOutput.isPcmOutputDrained();
    }
    void shutdown();
    bool isInitialized() const;

    // 获取最近一次由音频生产线程采集的 APU 寄存器快照。
    // 输出顺序：$4000-$4013、$4015、$4017。
    bool getRegisterSnapshot(std::uint8_t (&out)[22]) const;

    // 开始一个新的寄存器写入日志会话。
    bool beginRegisterLogSession();
    // 仅供 Register Sequence 基准测试使用。
    // 暂停 Audio Worker，重建 APU 并重置播放状态，
    // 从新的 Cycle 0 开始记录寄存器写入。
    bool resetForRegisterSequenceTest(std::string& error);

    // 暂停或恢复寄存器写入日志记录。
    void setRegisterLogRecording(bool enabled);
    // 获取当前寄存器写入日志是否正在记录。
    bool isRegisterLogRecording() const
    {
        return registerMonitor.isRecording();
    }
    // 将当前缓存的寄存器写入事件导出到指定文件。
    bool saveRegisterLog(const char* path, std::string& error) const;

    // 将原始寄存器写入事件按实际写入顺序导出，不进行 Frame 汇总。
    bool saveRawRegisterSequence(
        const char* path,
        std::string& error
    ) const;
private:
    void clearAllNotesForTransportStop();
    // 仅由 audioWorkerLoop 所在线程访问。
    // 此结构暂时只建立时间轴状态，不负责播放控制。
    struct AudioTimelineState
    {
        // 每次开始新的音乐时间轴 epoch 时递增。
        std::uint64_t epoch = 0;

        // 音频 Worker 生命周期内累计成功生成的 PCM 样本数。
        std::uint64_t apuGeneratedSamples = 0;

        // 当前音乐 epoch 内生成的样本数。
        std::uint64_t generatedSamplePosition = 0;

        // 当前音乐时间轴的累计时间和横向位置。
        double generatedElapsedSeconds = 0.0;
        double generatedPosition = 0.0;

        // 当前音乐 epoch 内的 Loop 回绕次数。
        std::uint64_t loopWrapCount = 0;
        // True after the audio producer completes the first virtual-preview pass.
        bool virtualPreviewCompleted = false;
        // 音乐时间轴传输状态。
        bool transportActive = false;
        bool transportPaused = false;
        double transportPositionAnchor = 0.0;

        // 音频线程持有的不可变文档快照。
        std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
            documentSnapshot;

        // 以下游标只允许音频 Worker 线程访问。
        std::size_t audioEventCursor = 0;
        std::size_t audioCommandCursor = 0;
    };

    AudioTimelineState audioTimelineState_;
    // True after the audio producer has generated the final
    // PCM batch for the current natural playback end.
    std::atomic<bool> audioTimelineProducerFinished_{ false };
    // 音符事件身份状态只由 Audio Worker 访问。
    // 内部裸指针指向 audioTimelineState_ 持有的不可变 Notes 快照。
    std::unique_ptr<PlaybackDetail::PlaybackNoteEventState>
        audioNoteEventState_;

    struct AudioTimelineCommand
    {
        AudioTimelineCommandType type =
            AudioTimelineCommandType::Stop;
        double position = 0.0;
        std::shared_ptr<const PlaybackDetail::PlaybackDocumentSnapshot>
            documentSnapshot;
    };

    // 命令队列只由 mutex 保护；AudioTimelineState 仍只由音频线程访问。
    std::mutex audioTimelineCommandMutex_;
    std::deque<AudioTimelineCommand> audioTimelineCommands_;

    void processAudioTimelineCommands();
    void updateAudioTimelineNoteState();
    void advanceAudioTimeline(std::size_t sampleCount);
    // 计算当前时间轴位置到下一个事件边界之间允许生成的样本数。
    // 返回值不超过 maxSamples。
    std::size_t getNextAudioTimelineBatchSize(
        std::size_t maxSamples) const;
    // 寄存器日志管理。
    RegisterMonitor registerMonitor;

    // 时间轴请求状态管理。
    TimelineRequestState timelineRequestState;

    // SDL Audio Stream and PCM Ring Buffer ownership.
    AudioOutput audioOutput;
    // APU 播放核心及 Worker-only 播放状态。
    ApuPlaybackCore playbackCore;
    AudioPlaybackEngine playbackEngine;
    // 独立 PCM 生产线程。
    void audioWorkerLoop();
    void requestAudioWorkerStop();
    void stopAudioWorker();
    bool pauseAudioWorker();
    void resumeAudioWorker();

    std::thread audioWorkerThread;
    std::atomic<bool> workerStopRequested{ false };
    std::atomic<bool> workerPauseRequested{ false };
    std::atomic<bool> workerPaused{ false };
    // True while the Worker is waiting for a transport command rather
    // than an external pause request. In this state it must not be awaited
    // as though it could resume PCM generation on its own.
    std::atomic<bool> workerWaitingForTransportCommand_{ false };
    // Audio Worker 已完整生成并应用的请求快照版本。
    std::atomic<std::uint64_t>
        audioWorkerAppliedRequestVersion{ 0 };
    // Serializes complete initialize/shutdown lifecycle operations.
    std::mutex lifecycleMutex;
    // Serializes PCM flush and shutdown resource teardown.
    std::mutex pcmControlMutex;
    // Used for startup prebuffering and Worker pause/resume signaling.
    std::mutex pcmReadyMutex;
    std::condition_variable pcmReadyCondition;

    // APU、Blip_Buffer 和寄存器日志的访问保护。
    // SDL Audio Callback 不获取此锁。
    mutable std::mutex apuAccessMutex;
    std::atomic<bool> initialized{ false };
};

#endif