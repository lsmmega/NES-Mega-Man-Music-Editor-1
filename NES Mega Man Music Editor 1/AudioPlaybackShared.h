#pragma once
#ifndef AUDIO_PLAYBACK_SHARED_H
#define AUDIO_PLAYBACK_SHARED_H

#include <cstdint>

#include "Simple_Apu.h"

class ApuPlaybackCore;

struct AudioPlaybackRequest
{
    int pulse1Note = -1;
    int pulse2Note = -1;
    int noiseNote = -1;
    int triangleNote = -1;

    std::uint64_t pulse1TriggerId = 0;
    std::uint64_t pulse2TriggerId = 0;
    std::uint64_t noiseTriggerId = 0;
    std::uint64_t triangleTriggerId = 0;

    int pulse1Duty = 0;
    int pulse2Duty = 0;
    int pulse1Volume = 0;
    int pulse2Volume = 0;
    bool pulse1VolumeEnabled = false;
    bool pulse2VolumeEnabled = false;

    int noiseDutyCycle = 0;
    int noiseVolume = 0;
    bool noiseVolumeEnabled = false;
    int noisePitchEnvelopeOffset = 0;

    int triangleNoteLength = 0;

    int pulse1TimerOffset = 0;
    int pulse2TimerOffset = 0;
    int triangleTimerOffset = 0;

    unsigned int channelMask = 0x0F;

    // 区分有效时间轴 Noise 请求与手动试听 Noise 请求。
    bool timelineNoiseHasNote = false;
    bool pulse1Notecut = false;
    bool pulse2Notecut = false;
    bool triangleNotecut = false;
    bool noiseNotecut = false;

    // 当前 Pulse / Triangle 请求是否来自手动试听。
    // 用于区分时间轴与手动试听的 Trigger ID 来源。
    bool manualPreview = false;
};

class AudioPlaybackShared
{
public:
    using RegisterWriteCallback =
        void (*)(void*, cpu_addr_t, int);
    using TimerHighUpdateCallback =
        void (*)(void*, cpu_addr_t, int);
    static void applyRegisterState(
        ApuPlaybackCore& core,
        const AudioPlaybackRequest& request,
        RegisterWriteCallback writeCallback,
        TimerHighUpdateCallback timerHighUpdateCallback,
        void* context
    );
};

#endif