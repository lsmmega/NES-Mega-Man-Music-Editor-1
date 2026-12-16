
#pragma once

#ifndef PLAYBACK_DOCUMENT_SNAPSHOT_H
#define PLAYBACK_DOCUMENT_SNAPSHOT_H

#include <memory>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "PlaybackMetadata.h"
#include "PianoRoll.h"

namespace PlaybackDetail
{
    enum class PlaybackAudioEventType
    {
        NoteStart,
        NoteEnd,
        TempoChange,
        CommandChange,
        LoopPoint
    };
    enum class PlaybackAudioCommandType
    {
        DutyCycle,
        NoiseDutyCycle,
        TriangleNoteLength,
        Volume,
        VolumeEnvelope,
        PitchEnvelope,
        Modulator,
        NumberOfNoteTied
    };

    enum class PlaybackAudioEnvelopeType
    {
        None,
        Decay,
        Attack
    };

    // 已经完成字符串解析的音频命令。
    // 音频线程只读取数值，不再执行 stoi 或字符串解析。
    struct PlaybackAudioCommand
    {
        std::int64_t position = 0;
        std::size_t noteIndex = 0;
        int channel = 0;

        PlaybackAudioCommandType type =
            PlaybackAudioCommandType::DutyCycle;

        int value = 0;
        int amount = 0;
        int interval = 0;

        PlaybackAudioEnvelopeType envelopeType =
            PlaybackAudioEnvelopeType::None;

        ModulatorSet modulatorSet;
    };

    // 音频事件只保存不可变 Notes 快照中的索引，
    // 不保存 PianoRollNote 裸指针。
    struct PlaybackAudioEvent
    {
        std::int64_t position = 0;
        std::size_t noteIndex = 0;
        PlaybackAudioEventType type =
            PlaybackAudioEventType::NoteStart;
    };
    struct PlaybackNotecutPoint
    {
        double position = 0.0;

        // 普通音符对应的 noteIndex。
        std::size_t noteIndex = 0;

        // 非零表示属于 Tie Group。
        // Tie Group 通过 ID 匹配，不重新计算 Tie 关系。
        std::uint64_t tieGroupId = 0;
    };
    // 与 Metadata、Notes 属于同一文档版本的事件索引。
    struct PlaybackAudioEventSnapshot
    {
        std::vector<PlaybackAudioEvent> events;

        // 下标对应不可变 Notes 快照中的 noteIndex。
        // 0 表示不属于有效 Tie Group。
        std::vector<std::uint64_t> tieGroupIds;

        // 只保存通过现有命令语义验证的命令。
        std::vector<PlaybackAudioCommand> commands;

        // 精确的 Notecut 音乐位置。
        // 使用 double，不能复用 int64_t 的普通事件位置。
        std::vector<PlaybackNotecutPoint> notecutPositions;
    };

    // Metadata 和 Notes 属于同一个不可变文档版本。
    struct PlaybackDocumentSnapshot
    {
        std::shared_ptr<const PlaybackMetadata> metadata;

        std::shared_ptr<const std::vector<PianoRollNote>> notes;
        std::shared_ptr<const PlaybackAudioEventSnapshot> audioEvents;

        // True only when the source ASM passed channel end-marker validation.
        bool channelEndMarkersValidated = false;
    };
}

#endif
