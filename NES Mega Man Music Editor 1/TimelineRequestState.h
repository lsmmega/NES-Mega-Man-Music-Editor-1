
#pragma once
#ifndef TIMELINE_REQUEST_STATE_H
#define TIMELINE_REQUEST_STATE_H

#include <atomic>
#include <cstdint>
#include <mutex>

class TimelineRequestState
{
public:
    struct Snapshot
    {
        // 本快照对应的、已验证的完整请求版本。
        std::uint64_t version = 0;

        std::uint64_t pulse1State = 0;
        std::uint64_t pulse2State = 0;
        std::uint64_t noiseState = 0;
        std::uint64_t triangleState = 0;
        int manualNoiseNote = -1;
        // 手动试听请求，与时间轴 Pulse / Triangle 请求分离。
        std::uint64_t manualPulse1State = 0;
        std::uint64_t manualPulse2State = 0;
        std::uint64_t manualTriangleState = 0;
        int noiseDutyCycle = 0;
        int noiseVolume = 0;
        bool noiseVolumeEnabled = false;
        int noisePitchEnvelopeOffset = 0;

        int pulse1Duty = 0;
        int pulse2Duty = 0;
        int pulse1Volume = 0;
        int pulse2Volume = 0;
        bool pulse1VolumeEnabled = false;
        bool pulse2VolumeEnabled = false;

        int triangleNoteLength = 0;

        int pulse1TimerOffset = 0;
        int pulse2TimerOffset = 0;
        int triangleTimerOffset = 0;

        bool pulse1Notecut = false;
        bool pulse2Notecut = false;
        bool triangleNotecut = false;
        bool noiseNotecut = false;
    };

    // 请求写入方串行化。
    std::mutex writerMutex;

    // 奇数表示正在写入，偶数表示快照完整。
    std::atomic<std::uint64_t> version{ 0 };

    // 请求状态：音符 + Trigger ID。
    std::atomic<std::uint64_t> requestedPulse1State{ 0 };
    std::atomic<std::uint64_t> requestedPulse2State{ 0 };
    std::atomic<std::uint64_t> requestedNoiseState{ 0 };
    std::atomic<std::uint64_t> requestedTriangleState{ 0 };

    // 手动试听 Noise 请求，与时间轴 Noise 请求分离。
    std::atomic<int> requestedNoiseNote{ -1 };
    // 手动试听 Pulse 1 / Pulse 2 / Triangle 请求。
    // 与时间轴请求完全独立，避免 setTimelineNotes() 覆盖。
    std::atomic<std::uint64_t> requestedManualPulse1State{ 0 };
    std::atomic<std::uint64_t> requestedManualPulse2State{ 0 };
    std::atomic<std::uint64_t> requestedManualTriangleState{ 0 };
    std::atomic<int> requestedNoiseDutyCycle{ 0 };
    std::atomic<int> requestedNoiseVolume{ 0 };
    std::atomic<bool> requestedNoiseVolumeEnabled{ false };
    std::atomic<int> requestedNoisePitchEnvelopeOffset{ 0 };

    std::atomic<int> requestedPulse1Duty{ 2 };
    std::atomic<int> requestedPulse2Duty{ 2 };
    std::atomic<int> requestedPulse1Volume{ 0 };
    std::atomic<int> requestedPulse2Volume{ 0 };
    std::atomic<bool> requestedPulse1VolumeEnabled{ false };
    std::atomic<bool> requestedPulse2VolumeEnabled{ false };

    std::atomic<int> requestedTriangleNoteLength{ 0 };

    std::atomic<int> requestedPulse1TimerOffset{ 0 };
    std::atomic<int> requestedPulse2TimerOffset{ 0 };
    std::atomic<int> requestedTriangleTimerOffset{ 0 };
    std::atomic<bool> requestedPulse1Notecut{ false };
    std::atomic<bool> requestedPulse2Notecut{ false };
    std::atomic<bool> requestedTriangleNotecut{ false };
    std::atomic<bool> requestedNoiseNotecut{ false };

    // bit 0-3 分别对应 Pulse 1、Pulse 2、Triangle、Noise。
    std::atomic<unsigned int> requestedChannelMask{ 0x0F };

    static constexpr std::uint64_t NOTE_STATE_MASK = 0x7FULL;

    static std::uint64_t makeRequestState(
        int note,
        std::uint64_t triggerId)
    {
        return (triggerId << 7) |
            static_cast<std::uint64_t>(note + 1);
    }

    static int getRequestNote(std::uint64_t state)
    {
        return static_cast<int>(
            state & NOTE_STATE_MASK
            ) - 1;
    }

    static std::uint64_t getRequestTriggerId(
        std::uint64_t state)
    {
        return state >> 7;
    }

    // 只修改音高字段，保留当前 Trigger ID。
    static void setRequestNote(
        std::atomic<std::uint64_t>& state,
        int note)
    {
        std::uint64_t current =
            state.load(std::memory_order_seq_cst);

        std::uint64_t desired = 0;

        do
        {
            desired =
                (current & ~NOTE_STATE_MASK) |
                static_cast<std::uint64_t>(note + 1);
        } while (!state.compare_exchange_weak(
            current,
            desired,
            std::memory_order_seq_cst,
            std::memory_order_seq_cst
        ));
    }
};

#endif
