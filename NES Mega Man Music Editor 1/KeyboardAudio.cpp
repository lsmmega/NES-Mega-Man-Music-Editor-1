#include "KeyboardAudio.h"
#include "PlaybackNoteState.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <string>

namespace
{
    constexpr int SAMPLE_RATE = 44100;
    constexpr int MIN_NOISE_NOTE = 80; // G6
    constexpr int MAX_NOISE_NOTE = 95; // B7
    constexpr int MIN_AUDIBLE_NOTE = 9;
    constexpr int MAX_NOTE = 95;
}

KeyboardAudio::~KeyboardAudio()
{
    shutdown();
}

bool KeyboardAudio::initialize()
{
    // Prevent concurrent initialization and shutdown.
    std::lock_guard<std::mutex> lifecycleLock(
        lifecycleMutex
    );

    if (initialized.load(std::memory_order_acquire))
        return true;

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return false;

    // 初始化请求字段也属于同一份时间轴快照。
    // 此时 SDL Get Callback 尚未注册，音频生产线程也尚未启动，
    // 可以安全地发布初始请求
    {
        std::lock_guard<std::mutex> writerLock(
            timelineRequestState.writerMutex
        );

        timelineRequestState.version.fetch_add(
            1,
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedPulse1State.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );
        timelineRequestState.requestedPulse2State.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );
        timelineRequestState.requestedNoiseState.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );
        timelineRequestState.requestedTriangleState.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );
        timelineRequestState.requestedNoiseNote.store(
            -1,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedManualPulse1State.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_relaxed
        );

        timelineRequestState.requestedManualPulse2State.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_relaxed
        );

        timelineRequestState.requestedManualTriangleState.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_relaxed
        );
        timelineRequestState.requestedNoiseDutyCycle.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedNoiseVolume.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedNoiseVolumeEnabled.store(
            false,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedNoisePitchEnvelopeOffset.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse1Duty.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse2Duty.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse1Volume.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse2Volume.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse1VolumeEnabled.store(
            false,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse2VolumeEnabled.store(
            false,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedTriangleNoteLength.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedChannelMask.store(
            0x0F,
            std::memory_order_relaxed
        );

        playbackCore.currentPulse1Note = -1;
        playbackCore.currentPulse2Note = -1;
        playbackCore.currentNoiseNote = -1;
        playbackCore.currentTriangleNote = -1;
        playbackCore.currentTriangleNoteLength = 0;
        playbackCore.currentPulse1TriggerId = 0;
        playbackCore.currentPulse2TriggerId = 0;
        playbackCore.currentNoiseTriggerId = 0;
        playbackCore.currentTriangleTriggerId = 0;

        playbackCore.currentPulse1Duty = 0;
        playbackCore.currentPulse2Duty = 0;
        playbackCore.currentPulse1Volume = 0;
        playbackCore.currentPulse2Volume = 0;
        playbackCore.currentPulse1VolumeEnabled = false;
        playbackCore.currentPulse2VolumeEnabled = false;

        playbackCore.currentNoiseDutyCycle = 0;
        playbackCore.currentNoiseVolume = 0;
        playbackCore.currentNoiseVolumeEnabled = false;
        playbackCore.currentNoisePitchEnvelopeOffset = 0;
        timelineRequestState.requestedPulse1TimerOffset.store(
            0,
            std::memory_order_seq_cst
        );
        timelineRequestState.requestedPulse2TimerOffset.store(
            0,
            std::memory_order_seq_cst
        );
        timelineRequestState.requestedTriangleTimerOffset.store(
            0,
            std::memory_order_seq_cst
        );

        playbackCore.currentPulse1TimerOffset = 0;
        playbackCore.currentPulse2TimerOffset = 0;
        playbackCore.currentTriangleTimerOffset = 0;

        playbackCore.envelope = 0.0f;

        playbackCore.pulse1Enabled = false;
        playbackCore.pulse2Enabled = false;
        playbackCore.noiseEnabled = false;
        playbackCore.triangleEnabled = false;

        // Worker 尚未启动，可以安全地重置其上一份完整请求快照。
        playbackCore.currentTimelineRequest = TimelineRequestState::Snapshot{};
        timelineRequestState.version.fetch_add(
            1,
            std::memory_order_seq_cst
        );
    }
    if (!registerMonitor.initialize())
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    const auto shutdownRegisterMonitor = [this]()
    {
        std::lock_guard<std::mutex> apuLock(
            apuAccessMutex
        );
        registerMonitor.shutdown();
    };

    // 每次初始化都创建全新的 playbackCore.apu。
    try
    {
        playbackCore.apu = std::make_unique<Simple_Apu>();
    }
    catch (const std::bad_alloc&)
    {
        shutdownRegisterMonitor();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    if (playbackCore.apu->sample_rate(SAMPLE_RATE) != nullptr)
    {
        playbackCore.apu.reset();
        shutdownRegisterMonitor();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    // APU 创建并完成采样率初始化后，再初始化三个音量控制寄存器。
    playbackCore.apu->write_register(0x4000, 0);
    playbackCore.apu->write_register(0x4004, 0);
    playbackCore.apu->write_register(0x400C, 0);

    // AudioOutput 负责 PCM Ring Buffer、SDL Audio Stream
    // 以及音频回调的初始化。
    if (!audioOutput.initialize())
    {
        playbackCore.apu.reset();
        shutdownRegisterMonitor();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    workerStopRequested.store(
        false,
        std::memory_order_release
    );
    workerPauseRequested.store(
        false,
        std::memory_order_release
    );
    workerPaused.store(
        false,
        std::memory_order_release
    );

    // 初始化前清除上一次生命周期遗留的待处理命令。
    {
        std::lock_guard<std::mutex> commandLock(
            audioTimelineCommandMutex_
        );
        audioTimelineCommands_.clear();
    }

    // 初始化音频时间轴状态，必须在线程启动前完成。
    audioTimelineState_ = {};
    try
    {
        // 事件状态必须与 Audio Worker 一起初始化。
        // 后续只允许 Audio Worker 访问。
        audioNoteEventState_ =
            std::make_unique<
                PlaybackDetail::PlaybackNoteEventState
            >();

        audioWorkerThread = std::thread(
            &KeyboardAudio::audioWorkerLoop,
            this
        );
    }
    catch (...)
    {
        audioNoteEventState_.reset();
        audioOutput.shutdown();
        playbackCore.apu.reset();
        shutdownRegisterMonitor();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    // 等待至少 1024 samples 的启动预缓冲。
    bool prebufferReady = false;

    {
        std::unique_lock<std::mutex> lock(
            pcmReadyMutex
        );

        prebufferReady = pcmReadyCondition.wait_for(
            lock,
            std::chrono::seconds(2),
            [this]()
            {
                return workerStopRequested.load(
                    std::memory_order_acquire
                ) ||
                workerWaitingForTransportCommand_.load(
                    std::memory_order_acquire
                ) ||
                    audioOutput.available() >= 1024;
            }
        );
    }

    if (!prebufferReady ||
        workerStopRequested.load(std::memory_order_acquire) ||
        audioOutput.available() < 1024)
    {
        stopAudioWorker();

        audioOutput.shutdown();
        playbackCore.apu.reset();
        shutdownRegisterMonitor();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    initialized.store(
        true,
        std::memory_order_release
    );

    if (!audioOutput.resume())
    {
        initialized.store(
            false,
            std::memory_order_release
        );

        stopAudioWorker();

        audioOutput.shutdown();
        playbackCore.apu.reset();
        shutdownRegisterMonitor();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    return true;
}

bool KeyboardAudio::flushPcmBuffer()
{
    // Prevent Flush from racing with shutdown and resource destruction.
    std::lock_guard<std::mutex> controlLock(
        pcmControlMutex
    );

    if (!initialized.load(std::memory_order_acquire) ||
        !audioOutput.isInitialized())
    {
        return false;
    }

    // Stop PCM production and wait for the current batch to finish.
    if (!pauseAudioWorker())
        return false;

    if (!audioOutput.lockStream())
    {
        resumeAudioWorker();
        return false;
    }

    audioOutput.discardPcm();

    const bool unlocked =
        audioOutput.unlockStream();

    if (!unlocked)
    {
        // Keep the Worker paused because the synchronization
        // boundary could not be confirmed.
        return false;
    }

    // Must be called outside the explicit stream lock.
    if (!audioOutput.clearStream())
    {
        // Keep the Worker paused. The old SDL queue may still exist.
        return false;
    }

    // Both software PCM queues have now been cleared.
    resumeAudioWorker();

    return true;
}
bool KeyboardAudio::flushPcmBufferAndEnqueueAudioTimelineCommand(
    AudioTimelineCommandType type,
    double position)
{
    std::lock_guard<std::mutex> controlLock(
        pcmControlMutex
    );

    if (!initialized.load(std::memory_order_acquire) ||
        !audioOutput.isInitialized())
    {
        return false;
    }

    // 等待当前 PCM batch 完成，并暂停 Audio Worker。
    if (!pauseAudioWorker())
        return false;

    // 暂停期间清理 RingBuffer。
    if (!audioOutput.lockStream())
    {
        resumeAudioWorker();
        return false;
    }

    audioOutput.discardPcm();

    const bool unlocked = audioOutput.unlockStream();

    if (!unlocked)
        return false;

    // 清理 SDL AudioStream 和对应的 timeline FIFO。
    if (!audioOutput.clearStream())
        return false;

    // 关键：必须在 Audio Worker 仍暂停时提交命令。
    {
        std::lock_guard<std::mutex> commandLock(
            audioTimelineCommandMutex_
        );

        audioTimelineCommands_.push_back({
            type,
            position
            });
    }

    // Worker 恢复后会先处理刚才提交的时间轴命令。
    resumeAudioWorker();

    return true;
}
bool KeyboardAudio::resetForRegisterSequenceTest(
    std::string& error)
{
    error.clear();

    // 防止与 Flush / Shutdown 并发操作音频资源。
    std::lock_guard<std::mutex> controlLock(
        pcmControlMutex
    );

    if (!initialized.load(std::memory_order_acquire) ||
        !audioOutput.isInitialized() ||
        !playbackCore.isInitialized() ||
        !registerMonitor.hasStorage())
    {
        error = "Audio system is not initialized.";
        return false;
    }

    // 暂停在当前 PCM 批次边界。
    // 此时不持有 writerMutex，避免 Worker 在发布请求时发生死锁。
    if (!pauseAudioWorker())
    {
        error = "Failed to pause the audio worker.";
        return false;
    }

    // Worker 已暂停，不会再调用 setTimelineNotes()。
    // 现在可以安全阻止其他请求写入方修改请求状态。
    std::unique_lock<std::mutex> writerLock(
        timelineRequestState.writerMutex
    );

    // 先创建新的 playbackCore.apu。
    // 如果创建或采样率设置失败，旧 playbackCore.apu 和 PCM 队列仍保持原状。
    std::unique_ptr<Simple_Apu> newApu(
        new (std::nothrow) Simple_Apu()
    );

    if (!newApu)
    {
        error = "Failed to allocate a new playbackCore.apu instance.";
        resumeAudioWorker();
        return false;
    }

    if (newApu->sample_rate(SAMPLE_RATE) != nullptr)
    {
        error = "Failed to initialize the new playbackCore.apu sample rate.";
        resumeAudioWorker();
        return false;
    }
    // 新 APU 的音量寄存器明确初始化为 0。
    newApu->write_register_at(0, 0x4000, 0);
    newApu->write_register_at(0, 0x4004, 0);
    newApu->write_register_at(0, 0x400C, 0);

    // 新实例必须从绝对 Cycle 0 开始。
    const std::uint64_t newApuStartCycle =
        newApu->current_cycle();

    if (newApuStartCycle != 0 ||
        newApu->frame_index() != 0)
    {
        error = "The new playbackCore.apu did not start at Cycle 0.";
        resumeAudioWorker();
        return false;
    }

    // 排除 SDL Get Callback 对 Ring Buffer 的读取。
    if (!audioOutput.lockStream())
    {
        error = "Failed to lock the SDL audio stream.";
        resumeAudioWorker();
        return false;
    }

    // Worker 已暂停，Callback 已排除。
    // 保留 Ring Buffer 对象，只丢弃其中的数据。
    audioOutput.discardPcm();

    if (!audioOutput.unlockStream())
    {
        error = "Failed to unlock the SDL audio stream.";
        // 同步边界不确定，保持 Worker 暂停。
        return false;
    }

    // 必须在显式 SDL AudioStream 锁之外调用。
    if (!audioOutput.clearStream())
    {
        error = "Failed to clear the SDL audio stream.";
        // SDL 队列状态不确定，保持 Worker 暂停。
        return false;
    }

    {
        // Worker 已暂停，因此可以安全替换 playbackCore.apu 和重置
        // 所有仅由 Audio Worker 使用的播放状态。
        std::lock_guard<std::mutex> apuLock(
            apuAccessMutex
        );

        // 保留旧 playbackCore.apu 到 newApu 中，退出锁后再销毁。
        playbackCore.apu.swap(newApu);

        // -------------------------------------------------
        // 重置 Audio Worker 内部播放状态。
        // -------------------------------------------------

        playbackCore.currentPulse1Note = -1;
        playbackCore.currentPulse2Note = -1;
        playbackCore.currentNoiseNote = -1;
        playbackCore.currentTriangleNote = -1;

        playbackCore.currentPulse1TriggerId = 0;
        playbackCore.currentPulse2TriggerId = 0;
        playbackCore.currentNoiseTriggerId = 0;
        playbackCore.currentTriangleTriggerId = 0;

        playbackCore.currentTriangleNoteLength = 0;

        playbackCore.currentNoiseDutyCycle = 0;
        playbackCore.currentNoiseVolume = 0;
        playbackCore.currentNoiseVolumeEnabled = false;
        playbackCore.currentNoisePitchEnvelopeOffset = 0;

        playbackCore.currentPulse1Duty = 0;
        playbackCore.currentPulse2Duty = 0;

        playbackCore.currentPulse1Volume = 0;
        playbackCore.currentPulse2Volume = 0;
        playbackCore.currentPulse1VolumeEnabled = false;
        playbackCore.currentPulse2VolumeEnabled = false;

        playbackCore.currentPulse1TimerOffset = 0;
        playbackCore.currentPulse2TimerOffset = 0;
        playbackCore.currentTriangleTimerOffset = 0;

        playbackCore.envelope = 0.0f;

        playbackCore.pulse1Enabled = false;
        playbackCore.pulse2Enabled = false;
        playbackCore.noiseEnabled = false;
        playbackCore.triangleEnabled = false;

        // -------------------------------------------------
        // 将当前请求重新同步到 Worker 使用的快照。
        //
        // 请求本身不清空：它们是本次测试的输入，
        // 而不是上一轮 playbackCore.apu 的内部状态。
        // -------------------------------------------------

        TimelineRequestState::Snapshot request{};

        request.pulse1State =
            timelineRequestState.requestedPulse1State.load(
                std::memory_order_seq_cst
            );

        request.pulse2State =
            timelineRequestState.requestedPulse2State.load(
                std::memory_order_seq_cst
            );

        request.noiseState =
            timelineRequestState.requestedNoiseState.load(
                std::memory_order_seq_cst
            );
        request.manualNoiseNote =
            timelineRequestState.requestedNoiseNote.load(
                std::memory_order_seq_cst
            );

        request.triangleState =
            timelineRequestState.requestedTriangleState.load(
                std::memory_order_seq_cst
            );

        request.noiseDutyCycle =
            timelineRequestState.requestedNoiseDutyCycle.load(
                std::memory_order_seq_cst
            );

        request.noiseVolume =
            timelineRequestState.requestedNoiseVolume.load(
                std::memory_order_seq_cst
            );
        request.noiseVolumeEnabled =
            timelineRequestState.requestedNoiseVolumeEnabled.load(
                std::memory_order_seq_cst
            );
        request.noisePitchEnvelopeOffset =
            timelineRequestState.requestedNoisePitchEnvelopeOffset.load(
                std::memory_order_seq_cst
            );

        request.pulse1Duty =
            timelineRequestState.requestedPulse1Duty.load(
                std::memory_order_seq_cst
            );

        request.pulse2Duty =
            timelineRequestState.requestedPulse2Duty.load(
                std::memory_order_seq_cst
            );

        request.pulse1Volume =
            timelineRequestState.requestedPulse1Volume.load(
                std::memory_order_seq_cst
            );

        request.pulse2Volume =
            timelineRequestState.requestedPulse2Volume.load(
                std::memory_order_seq_cst
            );
        request.pulse1VolumeEnabled =
            timelineRequestState.requestedPulse1VolumeEnabled.load(
                std::memory_order_seq_cst
            );
        request.pulse2VolumeEnabled =
            timelineRequestState.requestedPulse2VolumeEnabled.load(
                std::memory_order_seq_cst
            );
        request.triangleNoteLength =
            timelineRequestState.requestedTriangleNoteLength.load(
                std::memory_order_seq_cst
            );

        request.pulse1TimerOffset =
            timelineRequestState.requestedPulse1TimerOffset.load(
                std::memory_order_seq_cst
            );

        request.pulse2TimerOffset =
            timelineRequestState.requestedPulse2TimerOffset.load(
                std::memory_order_seq_cst
            );

        request.triangleTimerOffset =
            timelineRequestState.requestedTriangleTimerOffset.load(
                std::memory_order_seq_cst
            );

        playbackCore.currentTimelineRequest = request;

        // -------------------------------------------------
        // 清除旧 Register Snapshot。
        // -------------------------------------------------

        registerMonitor.clearSnapshot();

        // -------------------------------------------------
        // 建立新的 Register Log Session。
        // -------------------------------------------------

        // 使用交换前已经验证过的 Cycle 0。
        if (!registerMonitor.beginSession(newApuStartCycle))
        {
            error = "Failed to begin the register log session.";

            // 新 playbackCore.apu 和 PCM 状态已经生效，不能回滚到旧 playbackCore.apu。
            // 保持 Worker 暂停，避免日志会话未建立时继续生产 PCM。
            return false;
        }
    }

    // newApu 现在持有旧 playbackCore.apu，在退出 apuAccessMutex 后销毁。
    newApu.reset();

    // 请求状态同步和 APU 重置均已完成。
    // 必须先释放 writerMutex，再恢复 Worker。
    writerLock.unlock();

    // playbackCore.apu、PCM 队列和 Register Log 已完成重置。
    resumeAudioWorker();

    return true;
}

void KeyboardAudio::setChannelEnabled(int channel, bool enabled)
{
    if (channel < 1 || channel > 4)
        return;

    const unsigned int bit =
        1u << static_cast<unsigned int>(channel - 1);

    std::lock_guard<std::mutex> writerLock(
        timelineRequestState.writerMutex
    );

    if (!initialized.load(std::memory_order_acquire))
        return;

    if (enabled)
    {
        timelineRequestState.requestedChannelMask.fetch_or(
            bit,
            std::memory_order_relaxed
        );
    }
    else
    {
        timelineRequestState.requestedChannelMask.fetch_and(
            ~bit,
            std::memory_order_relaxed
        );
    }
}
void KeyboardAudio::playNote(int note)
{
    playNote(note, 1);
}

void KeyboardAudio::playNote(int note, int channel)
{
    if (!initialized)
        return;
    if (channel < 1 || channel > 4)
        channel = 1;

    if (note < MIN_AUDIBLE_NOTE || note > MAX_NOTE)
    {
        stopNote(channel);
        return;
    }
    // 无效音符在上面的分支中调用 stopNote(channel)。
    // 必须在这里之后获取锁，避免嵌套获取同一把非递归锁。
    std::lock_guard<std::mutex> writerLock(
        timelineRequestState.writerMutex
    );

    if (!initialized.load(std::memory_order_acquire))
        return;

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );
    const auto setManualPreviewNote =
        [](std::atomic<std::uint64_t>& state, int newNote, bool trigger)
        {
            const std::uint64_t current =
                state.load(std::memory_order_relaxed);

            std::uint64_t triggerId =
                TimelineRequestState::getRequestTriggerId(current);

            if (trigger)
            {
                ++triggerId;
            }

            state.store(
                TimelineRequestState::makeRequestState(newNote, triggerId),
                std::memory_order_relaxed
            );
        };

    switch (channel)
    {
    case 1:
        setManualPreviewNote(
            timelineRequestState.requestedManualPulse1State,
            note,
            true
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualPulse2State,
            -1,
            false
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualTriangleState,
            -1,
            false
        );

        timelineRequestState.requestedNoiseNote.store(
            -1,
            std::memory_order_relaxed
        );
        break;

    case 2:
        setManualPreviewNote(
            timelineRequestState.requestedManualPulse1State,
            -1,
            false
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualPulse2State,
            note,
            true
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualTriangleState,
            -1,
            false
        );

        timelineRequestState.requestedNoiseNote.store(
            -1,
            std::memory_order_relaxed
        );
        break;

    case 3:
        setManualPreviewNote(
            timelineRequestState.requestedManualPulse1State,
            -1,
            false
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualPulse2State,
            -1,
            false
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualTriangleState,
            note,
            true
        );

        timelineRequestState.requestedNoiseNote.store(
            -1,
            std::memory_order_relaxed
        );
        break;

    case 4:
        setManualPreviewNote(
            timelineRequestState.requestedManualPulse1State,
            -1,
            false
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualPulse2State,
            -1,
            false
        );

        setManualPreviewNote(
            timelineRequestState.requestedManualTriangleState,
            -1,
            false
        );

        // 保留用户原有 Noise 范围逻辑。
        timelineRequestState.requestedNoiseNote.store(
            note >= MIN_NOISE_NOTE ? note : -1,
            std::memory_order_relaxed
        );
        break;
    }

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );
    {
        std::lock_guard<std::mutex> readyLock(
            pcmReadyMutex
        );
    }

    pcmReadyCondition.notify_all();
}

void KeyboardAudio::setTimelineNotes(
    int pulse1Note,
    int pulse2Note,
    int pulse1Duty,
    int pulse2Duty,
    int pulse1Volume,
    int pulse2Volume,
    std::uint64_t pulse1TriggerId,
    std::uint64_t pulse2TriggerId,
    int noiseNote,
    std::uint64_t noiseTriggerId,
    int noiseDutyCycle,
    int noiseVolume,
    int noisePitchEnvelopeOffset,
    int triangleNote,
    std::uint64_t triangleTriggerId,
    int triangleNoteLength,
    int pulse1TimerOffset,
    int pulse2TimerOffset,
    int triangleTimerOffset,
    bool pulse1Notecut,
    bool pulse2Notecut,
    bool triangleNotecut,
    bool noiseNotecut,
    bool pulse1VolumeEnabled,
    bool pulse2VolumeEnabled,
    bool noiseVolumeEnabled)
{
    if (!initialized)
        return;

    if (pulse1Note < MIN_AUDIBLE_NOTE || pulse1Note > MAX_NOTE)
        pulse1Note = -1;

    if (pulse2Note < MIN_AUDIBLE_NOTE || pulse2Note > MAX_NOTE)
        pulse2Note = -1;
    if (triangleNote < MIN_AUDIBLE_NOTE ||
        triangleNote > MAX_NOTE)
    {
        triangleNote = -1;
    }
    triangleNoteLength = std::clamp(
        triangleNoteLength,
        0,
        255
    );

    pulse1TimerOffset = std::clamp(
        pulse1TimerOffset,
        -2047,
        2047
    );
    pulse2TimerOffset = std::clamp(
        pulse2TimerOffset,
        -2047,
        2047
    );
    triangleTimerOffset = std::clamp(
        triangleTimerOffset,
        -2047,
        2047
    );
    noisePitchEnvelopeOffset = std::clamp(
        noisePitchEnvelopeOffset,
        -2047,
        2047
    );

    if (noiseNote < MIN_NOISE_NOTE || noiseNote > MAX_NOTE)
        noiseNote = -1;

    pulse1Duty = std::clamp(pulse1Duty, 0, 3);
    pulse2Duty = std::clamp(pulse2Duty, 0, 3);
    pulse1Volume = std::clamp(pulse1Volume, 0, 15);
    pulse2Volume = std::clamp(pulse2Volume, 0, 15);
    noiseDutyCycle = std::clamp(noiseDutyCycle, 0, 1);
	noiseVolume = std::clamp(noiseVolume, 0, 15);
    // 将音符、Trigger ID、Timer Offset 和其他参数作为一个整体发布。
    std::lock_guard<std::mutex> writerLock(
        timelineRequestState.writerMutex
    );

    if (!initialized.load(std::memory_order_acquire))
        return;

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );

    // pitch and trigger ID published as one unit
    timelineRequestState.requestedPulse1State.store(
        TimelineRequestState::makeRequestState(pulse1Note, pulse1TriggerId),
        std::memory_order_seq_cst
    );

    timelineRequestState.requestedPulse2State.store(
        TimelineRequestState::makeRequestState(pulse2Note, pulse2TriggerId),
        std::memory_order_seq_cst
    );

    // Noise 时间轴请求独立打包，避免与手动试听请求互相覆盖。
    timelineRequestState.requestedNoiseState.store(
        TimelineRequestState::makeRequestState(noiseNote, noiseTriggerId),
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedTriangleState.store(
        TimelineRequestState::makeRequestState(triangleNote, triangleTriggerId),
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedTriangleNoteLength.store(
        triangleNoteLength,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedNoiseDutyCycle.store(
        noiseDutyCycle,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedNoiseVolume.store(
        noiseVolume,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedNoiseVolumeEnabled.store(
        noiseVolumeEnabled,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedNoisePitchEnvelopeOffset.store(
        noisePitchEnvelopeOffset,
        std::memory_order_seq_cst
    );

    timelineRequestState.requestedPulse1Duty.store(pulse1Duty, std::memory_order_seq_cst);
    timelineRequestState.requestedPulse2Duty.store(pulse2Duty, std::memory_order_seq_cst);
    timelineRequestState.requestedPulse1Volume.store(pulse1Volume, std::memory_order_seq_cst);
    timelineRequestState.requestedPulse2Volume.store(pulse2Volume, std::memory_order_seq_cst);
    timelineRequestState.requestedPulse1VolumeEnabled.store(
        pulse1VolumeEnabled,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedPulse2VolumeEnabled.store(
        pulse2VolumeEnabled,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedPulse1TimerOffset.store(
        pulse1TimerOffset,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedPulse2TimerOffset.store(
        pulse2TimerOffset,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedTriangleTimerOffset.store(
        triangleTimerOffset,
        std::memory_order_seq_cst
    );
    timelineRequestState.requestedPulse1Notecut.store(
        pulse1Notecut,
        std::memory_order_seq_cst
    );

    timelineRequestState.requestedPulse2Notecut.store(
        pulse2Notecut,
        std::memory_order_seq_cst
    );

    timelineRequestState.requestedTriangleNotecut.store(
        triangleNotecut,
        std::memory_order_seq_cst
    );

    timelineRequestState.requestedNoiseNotecut.store(
        noiseNotecut,
        std::memory_order_seq_cst
    );
    timelineRequestState.version.fetch_add(1, std::memory_order_seq_cst);
    // writerLock 在函数作用域结束时释放。
}

void KeyboardAudio::stopNote()
{
    stopNote(1);
}

void KeyboardAudio::stopNote(int channel)
{
    std::lock_guard<std::mutex> writerLock(
        timelineRequestState.writerMutex
    );

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );

    switch (channel)
    {
    case 1:
        TimelineRequestState::setRequestNote(
            timelineRequestState.requestedManualPulse1State,
            -1
        );
        break;

    case 2:
        TimelineRequestState::setRequestNote(
            timelineRequestState.requestedManualPulse2State,
            -1
        );
        break;

    case 3:
        TimelineRequestState::setRequestNote(
            timelineRequestState.requestedManualTriangleState,
            -1
        );
        break;

    case 4:
        timelineRequestState.requestedNoiseNote.store(
            -1,
            std::memory_order_relaxed
        );
        break;

    default:
        break;
    }

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );
    {
        std::lock_guard<std::mutex> readyLock(
            pcmReadyMutex
        );
    }

    pcmReadyCondition.notify_all();
}
void KeyboardAudio::clearAllNotesForTransportStop()
{
    std::lock_guard<std::mutex> writerLock(
        timelineRequestState.writerMutex
    );

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );

    // 清除时间轴音符
    TimelineRequestState::setRequestNote(
        timelineRequestState.requestedPulse1State,
        -1
    );

    TimelineRequestState::setRequestNote(
        timelineRequestState.requestedPulse2State,
        -1
    );

    TimelineRequestState::setRequestNote(
        timelineRequestState.requestedTriangleState,
        -1
    );

    timelineRequestState.requestedNoiseState.store(
        TimelineRequestState::makeRequestState(-1, 0),
        std::memory_order_seq_cst
    );

    // 清除手动试听音符
    TimelineRequestState::setRequestNote(
        timelineRequestState.requestedManualPulse1State,
        -1
    );

    TimelineRequestState::setRequestNote(
        timelineRequestState.requestedManualPulse2State,
        -1
    );

    TimelineRequestState::setRequestNote(
        timelineRequestState.requestedManualTriangleState,
        -1
    );

    timelineRequestState.requestedNoiseNote.store(
        -1,
        std::memory_order_relaxed
    );

    // 清除原有音量状态
    timelineRequestState.requestedPulse1Volume.store(
        0,
        std::memory_order_relaxed
    );

    timelineRequestState.requestedPulse2Volume.store(
        0,
        std::memory_order_relaxed
    );

    timelineRequestState.requestedNoiseVolume.store(
        0,
        std::memory_order_relaxed
    );

    timelineRequestState.requestedPulse1VolumeEnabled.store(
        false,
        std::memory_order_relaxed
    );

    timelineRequestState.requestedPulse2VolumeEnabled.store(
        false,
        std::memory_order_relaxed
    );

    timelineRequestState.requestedNoiseVolumeEnabled.store(
        false,
        std::memory_order_relaxed
    );

    timelineRequestState.version.fetch_add(
        1,
        std::memory_order_seq_cst
    );
}

bool KeyboardAudio::stopNoteAndWaitForAudioWorker()
{
    if (!initialized.load(std::memory_order_acquire))
        return false;

    std::uint64_t targetVersion = 0;

    {
        // 与 PCM flush、shutdown 串行化。
        std::lock_guard<std::mutex> pcmControlLock(
            pcmControlMutex
        );

        if (!initialized.load(std::memory_order_acquire))
            return false;

        // 先让 Audio Worker 在批次边界停下来。
        // 避免它在静音请求发布后又发布旧的时间轴音符状态。
        if (!pauseAudioWorker())
            return false;

        // 清除全部时间轴及手动试听请求。
        clearAllNotesForTransportStop();

        /// 全局清理函数已经完成 version 的奇偶发布。
        targetVersion = timelineRequestState.version.load(
            std::memory_order_seq_cst
        );

        // 重新启动 Worker，让它处理暂停命令并生成静音 PCM。
        resumeAudioWorker();
    }

    // 不持有 pcmControlMutex 等待，避免阻塞 shutdown。
    std::unique_lock<std::mutex> lock(pcmReadyMutex);

    const bool completed = pcmReadyCondition.wait_for(
        lock,
        std::chrono::seconds(2),
        [this, targetVersion]()
        {
            return workerStopRequested.load(
                std::memory_order_acquire
            ) ||
                workerWaitingForTransportCommand_.load(
                    std::memory_order_acquire
                ) ||
                audioWorkerAppliedRequestVersion.load(
                    std::memory_order_acquire
                ) >= targetVersion;
        }
    );

    if (!completed)
        return false;

    if (workerStopRequested.load(std::memory_order_acquire))
        return false;

    // A transport-paused Worker cannot generate a PCM batch to publish
    // this request version. The request is retained and will be applied
    // before PCM generation resumes, so do not wait for an impossible
    // batch while the transport remains paused.
    return workerWaitingForTransportCommand_.load(
        std::memory_order_acquire
    ) ||
        audioWorkerAppliedRequestVersion.load(
            std::memory_order_acquire
        ) >= targetVersion;
}
bool KeyboardAudio::isInitialized() const
{
    return initialized.load(std::memory_order_acquire);
}

void KeyboardAudio::shutdown()
{
    // Serialize shutdown with initialization and other shutdown calls.
    std::lock_guard<std::mutex> lifecycleLock(
        lifecycleMutex
    );

    registerMonitor.disableRecording();

    const bool wasInitialized =
        initialized.exchange(
            false,
            std::memory_order_acq_rel
        );

    // Serialize shutdown with any ongoing PCM flush.
    std::lock_guard<std::mutex> pcmControlLock(
        pcmControlMutex
    );

    // 先停止 PCM 生产线程，并等待其完全退出。
    // 注意：此时绝不能持有 writerMutex。
    stopAudioWorker();

    // Worker 已退出，不再可能调用 setTimelineNotes()。
    // 现在可以安全清理请求状态。
    {
        std::lock_guard<std::mutex> writerLock(
            timelineRequestState.writerMutex
        );

        timelineRequestState.version.fetch_add(
            1,
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedPulse1State.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedPulse2State.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedNoiseState.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedTriangleState.store(
            TimelineRequestState::makeRequestState(-1, 0),
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedNoiseNote.store(
            -1,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedPulse1Duty.store(
            0,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedPulse2Duty.store(
            0,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedNoiseDutyCycle.store(
            0,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedNoiseVolume.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedNoiseVolumeEnabled.store(
            false,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedNoisePitchEnvelopeOffset.store(
            0,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedPulse1Volume.store(
            0,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedPulse2Volume.store(
            0,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse1VolumeEnabled.store(
            false,
            std::memory_order_relaxed
        );
        timelineRequestState.requestedPulse2VolumeEnabled.store(
            false,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedTriangleNoteLength.store(
            0,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedChannelMask.store(
            0x0F,
            std::memory_order_relaxed
        );

        timelineRequestState.requestedPulse1TimerOffset.store(
            0,
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedPulse2TimerOffset.store(
            0,
            std::memory_order_seq_cst
        );

        timelineRequestState.requestedTriangleTimerOffset.store(
            0,
            std::memory_order_seq_cst
        );

        timelineRequestState.version.fetch_add(
            1,
            std::memory_order_seq_cst
        );
    }

    // Worker 已退出。
    // AudioOutput 随后注销 SDL Callback 并销毁输出资源。
    audioOutput.shutdown();

    // 生产线程和 SDL Callback 都已停止，
    // 现在可以安全释放音频资源。
    {
        std::lock_guard<std::mutex> apuLock(
            apuAccessMutex
        );

        playbackCore.apu.reset();
        registerMonitor.shutdown();
    }

    playbackCore.currentPulse1Note = -1;
    playbackCore.currentPulse2Note = -1;
    playbackCore.currentNoiseNote = -1;
    playbackCore.currentTriangleNote = -1;
    playbackCore.currentPulse1Duty = 0;
    playbackCore.currentPulse2Duty = 0;

    playbackCore.currentPulse1Volume = 0;
    playbackCore.currentPulse2Volume = 0;
    playbackCore.currentPulse1VolumeEnabled = false;
    playbackCore.currentPulse2VolumeEnabled = false;

    playbackCore.currentNoiseDutyCycle = 0;
    playbackCore.currentNoiseVolume = 0;
    playbackCore.currentNoiseVolumeEnabled = false;
    playbackCore.currentNoisePitchEnvelopeOffset = 0;

    playbackCore.currentTriangleNoteLength = 0;

    playbackCore.currentPulse1TimerOffset = 0;
    playbackCore.currentPulse2TimerOffset = 0;
    playbackCore.currentTriangleTimerOffset = 0;
    playbackCore.currentPulse1TriggerId = 0;
    playbackCore.currentPulse2TriggerId = 0;
    playbackCore.currentNoiseTriggerId = 0;
    playbackCore.currentTriangleTriggerId = 0;

    playbackCore.envelope = 0.0f;

    playbackCore.pulse1Enabled = false;
    playbackCore.pulse2Enabled = false;
    playbackCore.noiseEnabled = false;
    playbackCore.triangleEnabled = false;
    playbackCore.currentTimelineRequest = TimelineRequestState::Snapshot{};

    if (wasInitialized)
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
