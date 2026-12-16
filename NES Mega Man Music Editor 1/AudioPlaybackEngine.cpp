#include "AudioPlaybackEngine.h"
#include "AudioPlaybackShared.h"
#include "ApuPlaybackCore.h"
#include "TimelineRequestState.h"
#include "AudioOutput.h"
#include "RegisterMonitor.h"
#include "apu_snapshot.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>

namespace
{
    constexpr int SAMPLE_RATE = 44100;
    constexpr int MAX_NOTE = 95;
    constexpr int BUFFER_SAMPLES = 1024;
    constexpr float OUTPUT_VOLUME = 0.50f;
    constexpr float ATTACK_STEP =
        1.0f / (SAMPLE_RATE * 0.005f);
    constexpr float RELEASE_STEP =
        1.0f / (SAMPLE_RATE * 0.010f);
}

bool AudioPlaybackEngine::generateAudio(
    int sampleCount,
    std::uint64_t timelineEpoch,
    std::uint64_t firstMusicSamplePosition,
    bool isMusicPcm,
    bool manualPreviewEnabled,
    ApuPlaybackCore& playbackCore,
    TimelineRequestState& timelineRequestState,
    AudioOutput& audioOutput,
    RegisterMonitor& registerMonitor
)
{
    // 无论函数从哪个分支返回，都在本次 PCM 生产批次结束时
    // 发布一次真实 playbackCore.apu 快照。
    // 自定义 deleter 不释放 this，只负责执行快照发布。
    int snapshotGuardToken = 0;

    const auto snapshotDeleter =
        [&playbackCore, &registerMonitor](int*)
        {
            apu_snapshot_t snapshot{};

            if (playbackCore.saveSnapshot(snapshot))
            {
                registerMonitor.publishSnapshot(
                    snapshot.w40xx,
                    snapshot.w4015,
                    snapshot.w4017
                );
            }
        };

    std::unique_ptr<int, decltype(snapshotDeleter)>
        snapshotGuard(&snapshotGuardToken, snapshotDeleter);
    const auto writeRegister =
        [&playbackCore, &registerMonitor](
            cpu_addr_t address,
            int data)
        {
            std::uint64_t cycle = 0;

            playbackCore.writeRegister(address, data, cycle);

            registerMonitor.recordWrite(
                cycle,
                static_cast<std::uint16_t>(address),
                static_cast<std::uint8_t>(data)
            );
        };
    if (!playbackCore.isInitialized())
        return true;

    // 音频生产线程不等待 GUI 请求写入者。
    // 最多尝试三次读取完整快照；如果期间持续有写入，
    // 就继续使用上一次成功读取的完整快照。
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        const std::uint64_t versionBefore =
            timelineRequestState.version.load(
                std::memory_order_seq_cst
            );

        if (versionBefore & 1)
            continue;

        TimelineRequestState::Snapshot candidate{};

        candidate.pulse1State =
            timelineRequestState.requestedPulse1State.load(std::memory_order_seq_cst);

        candidate.pulse2State =
            timelineRequestState.requestedPulse2State.load(std::memory_order_seq_cst);

        candidate.noiseState =
            timelineRequestState.requestedNoiseState.load(std::memory_order_seq_cst);
        candidate.manualNoiseNote =
            timelineRequestState.requestedNoiseNote.load(
                std::memory_order_seq_cst
            );

        candidate.manualPulse1State =
            timelineRequestState.requestedManualPulse1State.load(
                std::memory_order_seq_cst
            );

        candidate.manualPulse2State =
            timelineRequestState.requestedManualPulse2State.load(
                std::memory_order_seq_cst
            );

        candidate.manualTriangleState =
            timelineRequestState.requestedManualTriangleState.load(
                std::memory_order_seq_cst
            );
        candidate.triangleState =
            timelineRequestState.requestedTriangleState.load(std::memory_order_seq_cst);

        candidate.noiseDutyCycle =
            timelineRequestState.requestedNoiseDutyCycle.load(std::memory_order_seq_cst);

        candidate.noiseVolume =
            timelineRequestState.requestedNoiseVolume.load(std::memory_order_seq_cst);
        candidate.noiseVolumeEnabled =
            timelineRequestState.requestedNoiseVolumeEnabled.load(
                std::memory_order_seq_cst
            );
        candidate.noisePitchEnvelopeOffset =
            timelineRequestState.requestedNoisePitchEnvelopeOffset.load(
                std::memory_order_seq_cst
            );

        candidate.pulse1Duty =
            timelineRequestState.requestedPulse1Duty.load(std::memory_order_seq_cst);

        candidate.pulse2Duty =
            timelineRequestState.requestedPulse2Duty.load(std::memory_order_seq_cst);

        candidate.pulse1Volume =
            timelineRequestState.requestedPulse1Volume.load(std::memory_order_seq_cst);

        candidate.pulse2Volume =
            timelineRequestState.requestedPulse2Volume.load(std::memory_order_seq_cst);
        candidate.pulse1VolumeEnabled =
            timelineRequestState.requestedPulse1VolumeEnabled.load(
                std::memory_order_seq_cst
            );
        candidate.pulse2VolumeEnabled =
            timelineRequestState.requestedPulse2VolumeEnabled.load(
                std::memory_order_seq_cst
            );
        candidate.triangleNoteLength =
            timelineRequestState.requestedTriangleNoteLength.load(std::memory_order_seq_cst);

        candidate.pulse1TimerOffset =
            timelineRequestState.requestedPulse1TimerOffset.load(std::memory_order_seq_cst);

        candidate.pulse2TimerOffset =
            timelineRequestState.requestedPulse2TimerOffset.load(std::memory_order_seq_cst);

        candidate.triangleTimerOffset =
            timelineRequestState.requestedTriangleTimerOffset.load(std::memory_order_seq_cst);
        candidate.pulse1Notecut =
            timelineRequestState.requestedPulse1Notecut.load(
                std::memory_order_seq_cst
            );

        candidate.pulse2Notecut =
            timelineRequestState.requestedPulse2Notecut.load(
                std::memory_order_seq_cst
            );

        candidate.triangleNotecut =
            timelineRequestState.requestedTriangleNotecut.load(
                std::memory_order_seq_cst
            );

        candidate.noiseNotecut =
            timelineRequestState.requestedNoiseNotecut.load(
                std::memory_order_seq_cst
            );
        const std::uint64_t versionAfter =
            timelineRequestState.version.load(
                std::memory_order_seq_cst
            );

        if (versionBefore == versionAfter &&
            !(versionAfter & 1))
        {
            candidate.version = versionAfter;
            playbackCore.currentTimelineRequest = candidate;
            break;
        }
    }

    // 以下全部使用同一份已经验证的快照。
    const TimelineRequestState::Snapshot& request =
        playbackCore.currentTimelineRequest;

    const std::uint64_t pulse1RequestState =
        manualPreviewEnabled
        ? request.manualPulse1State
        : request.pulse1State;

    const std::uint64_t pulse2RequestState =
        manualPreviewEnabled
        ? request.manualPulse2State
        : request.pulse2State;

    const std::uint64_t noiseRequestState =
        request.noiseState;

    const std::uint64_t triangleRequestState =
        manualPreviewEnabled
        ? request.manualTriangleState
        : request.triangleState;

    const int requestedPulse1 =
        TimelineRequestState::getRequestNote(pulse1RequestState);

    const int requestedPulse2 =
        TimelineRequestState::getRequestNote(pulse2RequestState);

    const int pulse1TimerOffsetRequest = std::clamp(
        manualPreviewEnabled ? 0 : request.pulse1TimerOffset,
        -2047,
        2047
    );

    const int pulse2TimerOffsetRequest = std::clamp(
        manualPreviewEnabled ? 0 : request.pulse2TimerOffset,
        -2047,
        2047
    );

    const int triangleTimerOffsetRequest = std::clamp(
        manualPreviewEnabled ? 0 : request.triangleTimerOffset,
        -2047,
        2047
    );
    const int requestedTriangle =
        TimelineRequestState::getRequestNote(triangleRequestState);
    const int triangleNoteLengthRequest =
        manualPreviewEnabled
        ? 0xFF
        : std::clamp(request.triangleNoteLength, 0, 255);
    const int requestedManualNoise =
        request.manualNoiseNote;
    const int requestedTimelineNoise =
        TimelineRequestState::getRequestNote(noiseRequestState);
    // 时间轴有有效 Noise Note 时优先使用时间轴请求；
    // 没有时间轴 Noise Note 时继续使用手动试听请求。
    const bool timelineNoiseHasNote =
        requestedTimelineNoise >= 80 &&
        requestedTimelineNoise <= MAX_NOTE;
    // 手动试听始终使用 Noise Mode 0。
    // 只有有效的时间轴 Noise Note 才使用时间轴模式设置。
    const int requestedTimelineNoiseDutyCycle =
        timelineNoiseHasNote
        ? std::clamp(
            request.noiseDutyCycle,
            0,
            1
        )
        : 0;
    // 只有有效的时间轴 Noise Note 才使用时间轴音量。
    // 手动试听保持默认音量 15。
    const bool manualNoiseHasNote =
        requestedManualNoise >= 80 &&
        requestedManualNoise <= MAX_NOTE;
    const int requestedTimelineNoiseVolume =
        timelineNoiseHasNote
        ? std::clamp(
            request.noiseVolume,
            0,
            15
        )
        : (manualNoiseHasNote ? 15 : 0);
    const bool requestedTimelineNoiseVolumeEnabled =
        timelineNoiseHasNote
        ? request.noiseVolumeEnabled
        : manualNoiseHasNote;
    // 只有有效的时间轴 Noise Note 才使用 Pitch Envelope 偏移。
    // 手动试听保持偏移为 0。
    const int requestedTimelineNoisePitchEnvelopeOffset =
        timelineNoiseHasNote
        ? std::clamp(
            request.noisePitchEnvelopeOffset,
            -2047,
            2047
        )
        : 0;
    const int requestedNoise =
        timelineNoiseHasNote
        ? requestedTimelineNoise
        : requestedManualNoise;
    const std::uint64_t requestedPulse1TriggerId =
        TimelineRequestState::getRequestTriggerId(pulse1RequestState);

    const std::uint64_t requestedPulse2TriggerId =
        TimelineRequestState::getRequestTriggerId(pulse2RequestState);
    const std::uint64_t requestedNoiseTriggerId =
        TimelineRequestState::getRequestTriggerId(noiseRequestState);
    const std::uint64_t requestedTriangleTriggerId =
        TimelineRequestState::getRequestTriggerId(triangleRequestState);

    const int pulse1DutyRequest = std::clamp(
        manualPreviewEnabled ? 2 : request.pulse1Duty,
        0,
        3
    );

    const int pulse2DutyRequest = std::clamp(
        manualPreviewEnabled ? 2 : request.pulse2Duty,
        0,
        3
    );
    const int pulse1VolumeRequest = std::clamp(
        manualPreviewEnabled ? 15 : request.pulse1Volume,
        0,
        15
    );

    const int pulse2VolumeRequest = std::clamp(
        manualPreviewEnabled ? 15 : request.pulse2Volume,
        0,
        15
    );

    const unsigned int channelMask =
        timelineRequestState.requestedChannelMask.load(std::memory_order_relaxed);

    AudioPlaybackRequest audioRequest{};

    audioRequest.pulse1Note = requestedPulse1;
    audioRequest.pulse2Note = requestedPulse2;
    audioRequest.noiseNote = requestedNoise;
    audioRequest.triangleNote = requestedTriangle;

    audioRequest.pulse1TriggerId = requestedPulse1TriggerId;
    audioRequest.pulse2TriggerId = requestedPulse2TriggerId;
    audioRequest.noiseTriggerId = requestedNoiseTriggerId;
    audioRequest.triangleTriggerId = requestedTriangleTriggerId;

    audioRequest.pulse1Duty = pulse1DutyRequest;
    audioRequest.pulse2Duty = pulse2DutyRequest;
    audioRequest.pulse1Volume = pulse1VolumeRequest;
    audioRequest.pulse2Volume = pulse2VolumeRequest;
    audioRequest.pulse1VolumeEnabled =
        manualPreviewEnabled ? true : request.pulse1VolumeEnabled;

    audioRequest.pulse2VolumeEnabled =
        manualPreviewEnabled ? true : request.pulse2VolumeEnabled;

    audioRequest.manualPreview = manualPreviewEnabled;
    audioRequest.noiseDutyCycle =
        requestedTimelineNoiseDutyCycle;
    audioRequest.noiseVolume =
        requestedTimelineNoiseVolume;
    audioRequest.noiseVolumeEnabled =
        requestedTimelineNoiseVolumeEnabled;
    audioRequest.noisePitchEnvelopeOffset =
        requestedTimelineNoisePitchEnvelopeOffset;

    audioRequest.triangleNoteLength =
        triangleNoteLengthRequest;

    audioRequest.pulse1TimerOffset =
        pulse1TimerOffsetRequest;
    audioRequest.pulse2TimerOffset =
        pulse2TimerOffsetRequest;
    audioRequest.triangleTimerOffset =
        triangleTimerOffsetRequest;

    audioRequest.channelMask = channelMask;
    audioRequest.timelineNoiseHasNote = timelineNoiseHasNote;

    audioRequest.pulse1Notecut =
        manualPreviewEnabled ? false : request.pulse1Notecut;

    audioRequest.pulse2Notecut =
        manualPreviewEnabled ? false : request.pulse2Notecut;

    audioRequest.triangleNotecut =
        manualPreviewEnabled ? false : request.triangleNotecut;

    // Notecut 只作用于时间轴 Noise，不影响手动试听。
    audioRequest.noiseNotecut =
        timelineNoiseHasNote && request.noiseNotecut;

    struct RegisterWriteContext
    {
        ApuPlaybackCore* playbackCore;
        RegisterMonitor* registerMonitor;

    };

    RegisterWriteContext writeContext{
        &playbackCore,
        &registerMonitor
    };

    const auto registerWriteCallback =
        [](void* opaque, cpu_addr_t address, int data)
        {
            auto* context =
                static_cast<RegisterWriteContext*>(opaque);

            std::uint64_t cycle = 0;

            context->playbackCore->writeRegister(
                address,
                data,
                cycle
            );

            context->registerMonitor->recordWrite(
                cycle,
                static_cast<std::uint16_t>(address),
                static_cast<std::uint8_t>(data)
            );
        };
    const auto timerHighUpdateCallback =
        [](void* opaque, cpu_addr_t address, int data)
        {
            auto* context =
                static_cast<RegisterWriteContext*>(opaque);

            std::uint64_t cycle = 0;

            context->playbackCore->updateTimerHigh(
                address,
                data,
                cycle
            );

            context->registerMonitor->recordWrite(
                cycle,
                static_cast<std::uint16_t>(address),
                static_cast<std::uint8_t>(data)
            );
        };
    AudioPlaybackShared::applyRegisterState(
        playbackCore,
        audioRequest,
        registerWriteCallback,
        timerHighUpdateCallback,
        &writeContext
    );
    float buffer[BUFFER_SAMPLES];
    Simple_Apu::sample_t apuBuffer[BUFFER_SAMPLES];
    PcmSampleMetadata metadataBuffer[BUFFER_SAMPLES];
    int remainingSamples = sampleCount;
    std::uint64_t generatedSamples = 0;
    while (remainingSamples > 0)
    {
        const long maxSamples = std::min(
            static_cast<long>(BUFFER_SAMPLES),
            static_cast<long>(remainingSamples)
        );

        long samplesRead = 0;

        if (!playbackCore.readSamples(
            apuBuffer,
            maxSamples,
            samplesRead))
        {
            return false;
        }

        for (long i = 0; i < samplesRead; ++i)
        {
            const bool hasNote =
                playbackCore.pulse1Enabled ||
                playbackCore.pulse2Enabled ||
                playbackCore.triangleEnabled ||
                playbackCore.noiseEnabled;

            if (hasNote)
            {
                playbackCore.envelope = std::min(
                    1.0f,
                    playbackCore.envelope + ATTACK_STEP
                );
            }
            else
            {
                playbackCore.envelope = std::max(
                    0.0f,
                    playbackCore.envelope - RELEASE_STEP
                );
            }

            // Nes_Snd_Emu 输出有符号 PCM，
            // 转换为 SDL3 所需的 F32。
            float sample =
                static_cast<float>(apuBuffer[i]) /
                static_cast<float>(
                    std::numeric_limits<
                    Simple_Apu::sample_t
                    >::max()
                    );

            sample *= OUTPUT_VOLUME * playbackCore.envelope;

            buffer[i] = sample;
        }

        const std::size_t metadataCount =
            static_cast<std::size_t>(samplesRead);

        for (std::size_t i = 0; i < metadataCount; ++i)
        {
            if (isMusicPcm)
            {
                metadataBuffer[i].epoch = timelineEpoch;
                metadataBuffer[i].musicSamplePosition =
                    firstMusicSamplePosition + generatedSamples + i;
                metadataBuffer[i].isMusic = true;
            }
            else
            {
                metadataBuffer[i] = {};
            }
        }

        const std::size_t samplesWritten =
            audioOutput.writeWithMetadata(
                buffer,
                metadataBuffer,
                metadataCount
            );

        if (samplesWritten !=
            static_cast<std::size_t>(samplesRead))
        {
            return false;
        }

        remainingSamples -= static_cast<int>(samplesRead);
        generatedSamples += static_cast<std::uint64_t>(samplesRead);
    }
    return true;
}