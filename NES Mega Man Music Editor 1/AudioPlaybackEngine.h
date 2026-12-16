#pragma once
#ifndef AUDIO_PLAYBACK_ENGINE_H
#define AUDIO_PLAYBACK_ENGINE_H
#include <cstdint>
class ApuPlaybackCore;
class TimelineRequestState;
class AudioOutput;
class RegisterMonitor;

class AudioPlaybackEngine
{
public:
    // 仅由 KeyboardAudio 的 Audio Worker 调用。
    // 调用方必须持有 apuAccessMutex。
    // true：本批次正常完成；false：本批次生成失败。
    bool generateAudio(
        int sampleCount,
        std::uint64_t timelineEpoch,
        std::uint64_t firstMusicSamplePosition,
        bool isMusicPcm,
        bool manualPreviewEnabled,
        ApuPlaybackCore& playbackCore,
        TimelineRequestState& timelineRequestState,
        AudioOutput& audioOutput,
        RegisterMonitor& registerMonitor
    );
};

#endif