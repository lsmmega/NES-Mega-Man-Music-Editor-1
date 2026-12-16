#pragma once
#ifndef APU_PLAYBACK_CORE_H
#define APU_PLAYBACK_CORE_H

#include <cstdint>
#include <memory>
#include <string>

#include "Simple_Apu.h"
#include "TimelineRequestState.h"

class ApuPlaybackCore
{
public:
    ApuPlaybackCore() = default;
    ~ApuPlaybackCore();

    ApuPlaybackCore(const ApuPlaybackCore&) = delete;
    ApuPlaybackCore& operator=(const ApuPlaybackCore&) = delete;
    ApuPlaybackCore(ApuPlaybackCore&&) = delete;
    ApuPlaybackCore& operator=(ApuPlaybackCore&&) = delete;

    // 创建 APU 并设置采样率。
    bool initialize();

    // 创建新的 APU 实例，并重置播放状态。
    // 成功后从新的 APU Cycle 0 开始。
    bool reset(std::string& error);

    // 释放 APU 并重置播放状态。
    // 调用方必须保证没有其他线程正在访问 APU。
    void shutdown();
    bool isInitialized() const;
private:
    friend class KeyboardAudio;
    friend class AudioPlaybackEngine;
    friend class AudioPlaybackShared;
    bool updateTimerHigh(
        cpu_addr_t address,
        int data,
        std::uint64_t& writeCycle
    );
    std::unique_ptr<Simple_Apu> apu;
    // 读取当前 APU 寄存器快照。
    // 调用方必须保证没有其他线程同时访问 APU。
    bool saveSnapshot(apu_snapshot_t& snapshot) const;
    // 写入 APU 寄存器并返回实际写入 Cycle。
    // 调用方必须保证没有其他线程同时访问 APU。
    bool writeRegister(
        cpu_addr_t address,
        int data,
        std::uint64_t& writeCycle
    );
    // 获取当前 APU Cycle。
    // 调用方必须保证没有其他线程同时访问 APU。
    bool currentCycle(std::uint64_t& cycle) const;
    // 推进 APU 帧并读取 PCM 样本。
    // 调用方必须保证没有其他线程同时访问 APU。
    bool readSamples(
        Simple_Apu::sample_t* buffer,
        long maxSamples,
        long& samplesRead
    );
    // 正常播放期间由 Audio Worker 独占访问。
    // 生命周期初始化、重置和关闭操作只能在 Worker 未运行或已暂停时访问。
    TimelineRequestState::Snapshot currentTimelineRequest{};

    int currentPulse1Note = -1;
    int currentPulse2Note = -1;
    int currentNoiseNote = -1;
    int currentTriangleNote = -1;
    int currentTriangleNoteLength = 0xFF;

    std::uint64_t currentPulse1TriggerId = 0;
    std::uint64_t currentPulse2TriggerId = 0;
    std::uint64_t currentNoiseTriggerId = 0;
    std::uint64_t currentTriangleTriggerId = 0;

    // 当前 Pulse / Triangle 音符的请求来源。
    // 来源变化时，即使 Trigger ID 相同，也必须重新触发音符。
    bool currentPulse1ManualPreview = false;
    bool currentPulse2ManualPreview = false;
    bool currentTriangleManualPreview = false;
    int currentNoiseDutyCycle = 0;
    int currentNoiseVolume = 0;
    bool currentNoiseVolumeEnabled = false;
    int currentNoisePitchEnvelopeOffset = 0;

    int currentPulse1Duty = 0;
    int currentPulse2Duty = 0;
    int currentPulse1Volume = 0;
    int currentPulse2Volume = 0;
    bool currentPulse1VolumeEnabled = false;
    bool currentPulse2VolumeEnabled = false;

    int currentPulse1TimerOffset = 0;
    int currentPulse2TimerOffset = 0;
    int currentTriangleTimerOffset = 0;

    float envelope = 0.0f;

    bool pulse1Enabled = false;
    bool pulse2Enabled = false;
    bool noiseEnabled = false;
    bool triangleEnabled = false;

    void resetPlaybackState();
};

#endif
