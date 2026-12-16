
#pragma once

#ifndef PLAYBACK_NOTE_STATE_H
#define PLAYBACK_NOTE_STATE_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "PlaybackDocumentSnapshot.h"
#include "PianoRoll.h"
#include "PlaybackMetadata.h"

namespace PlaybackDetail
{
    // 保存四声道普通音符的事件身份及触发状态。
    // 裸指针只允许指向 Worker 持有的不可变 Notes 快照。
    struct PlaybackNoteEventState
    {
        const PianoRollNote* lastPulse1TimelineNote_ = nullptr;
        const PianoRollNote* lastPulse2TimelineNote_ = nullptr;
        const PianoRollNote* lastTriangleTimelineNote_ = nullptr;
        const PianoRollNote* lastNoiseTimelineNote_ = nullptr;

        std::uint64_t pulse1TriggerId_ = 0;
        std::uint64_t pulse2TriggerId_ = 0;
        std::uint64_t triangleTriggerId_ = 0;
        std::uint64_t noiseTriggerId_ = 0;

    // 用于区分 Loop 回绕与普通音符位置变化。
    std::uint64_t lastLoopWrapCount_ = 0;
    bool hasLastLoopWrapCount_ = false;

    // 保存每个声道跨 Loop 回绕继承的 Pitch Envelope Rate。
    // 下标 1～4 分别对应四个声道。
    int pitchEnvelopeRate_[5] = {};
    bool hasPitchEnvelopeRate_[5] = {};

    // 保存其他 Command Marker 跨 Loop 回绕继承的状态。
    // 每种命令独立保存，避免不同命令相互覆盖。

    // duty_cycle：仅 Pulse 1、Pulse 2 使用。
    std::string dutyCycleValue_[5];
    bool hasDutyCycle_[5] = {};

    // noise_duty_cycle：仅 Noise 使用。
    std::string noiseDutyCycleValue_;
    bool hasNoiseDutyCycle_ = false;

    // triangle_note_length：仅 Triangle 使用。
    std::string triangleNoteLengthValue_;
    bool hasTriangleNoteLength_ = false;

    // volume 和 volume_envelope 分别保存。
    std::string volumeValue_[5];
    bool hasVolume_[5] = {};

    std::string volumeEnvelopeValue_[5];
    bool hasVolumeEnvelope_[5] = {};

    // 保存 Tie Group 的 Volume Envelope 累计播放帧数。
    // 使用 double 保留跨批次、跨 Loop 的小数帧精度。
    double volumeEnvelopeElapsedFrames_[5] = {};
    bool hasVolumeEnvelopeElapsedFrames_[5] = {};

    // 累计状态所属的 Tie Group。
    std::uint64_t volumeEnvelopeTieGroupId_[5] = {};

    // 当前累计状态对应的 volume_envelope Marker 位置。
    int volumeEnvelopeMarkerPosition_[5] = {};

    // 当前 Marker 最近一次执行时的 Loop 回绕次数。
    std::uint64_t volumeEnvelopeMarkerLoopCount_[5] = {};

    // 上一次计算时的播放位置，用于补齐两次计算之间的播放区间。
    double volumeEnvelopeLastPosition_[5] = {};
    bool hasVolumeEnvelopeLastPosition_[5] = {};

    // Envelope 达到原有停止条件后保持停止，不因 Loop 回绕恢复。
    bool volumeEnvelopeStopped_[5] = {};
    // Modulator 保存完整的解析结果，而不是最终 Timer Offset。
    ModulatorSet modulatorSet_[5] = {};
    bool hasModulatorSet_[5] = {};
    };

    // 音符语义计算结果。
    // 不依赖 FLTK 控件或 PianoKeyboard。
    struct PlaybackNoteState
    {
        bool pulse1Notecut = false;
        bool pulse2Notecut = false;
        bool triangleNotecut = false;
        bool noiseNotecut = false;
        std::vector<std::pair<int, int>> activeNotes;

        bool updateTimelineAudio = false;

        int pulse1Note = -1;
        int pulse2Note = -1;
        int pulse1Duty = 0;
        int pulse2Duty = 0;
        int pulse1Volume = 0;
        int pulse2Volume = 0;
        bool pulse1VolumeEnabled = false;
        bool pulse2VolumeEnabled = false;

        std::uint64_t pulse1TriggerId = 0;
        std::uint64_t pulse2TriggerId = 0;

        int noiseNote = -1;
        std::uint64_t noiseTriggerId = 0;
        int noiseDutyCycle = 0;
        int noiseVolume = 0;
        bool noiseVolumeEnabled = false;
        int noisePitchEnvelopeOffset = 0;

        int triangleNote = -1;
        std::uint64_t triangleTriggerId = 0;
        int triangleNoteLength = 0;

        int pulse1TimerOffset = 0;
        int pulse2TimerOffset = 0;
        int triangleTimerOffset = 0;
    };

    // 根据当前播放位置计算四声道音符状态。
    PlaybackNoteState calculateActiveNoteState(
        const std::vector<PianoRollNote>& notes,
        double playbackPosition,
        const PlaybackMetadata& metadata,
        const std::vector<std::uint64_t>& tieGroupIds,
        const std::vector<PlaybackNotecutPoint>& notecutPoints,
        bool isPlaying,
        PlaybackNoteEventState& eventState,
        std::uint64_t loopWrapCount = 0
    );
}

#endif
