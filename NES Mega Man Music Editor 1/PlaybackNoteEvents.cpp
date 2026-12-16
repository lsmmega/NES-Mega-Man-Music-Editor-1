#include "Playback.h"
#include "PlaybackNoteState.h"
#include "PlaybackInternal.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using PlaybackInternal::NES_FRAME_RATE;
using PlaybackInternal::pixelsPerSecondForTempo;

void PlaybackController::refreshActiveNote()
{
    if (!keyboard_)
        return;

    const auto snapshot = playbackWorker_.getSnapshot();

    const auto& document = playbackDocumentSnapshot_;
    // 如果当前位置存在活动虚拟音符，
    // 则使用完整 Piano Roll 快照计算 GUI 键盘高亮。
    // 虚拟音符不属于 Worker 的播放快照，因此 Loop 回绕后
    // 仍需要从完整 Piano Roll 快照获取 GUI 高亮数据。
    if (document &&
        document->metadata &&
        pianoRollNotesSnapshot_)
    {
        const auto& metadata = *document->metadata;

        bool hasActiveVirtualNote = false;

        if (metadata.hasLoop)
        {
            for (const auto& note : *pianoRollNotesSnapshot_)
            {
                if (!note.isVirtual ||
                    note.isRest ||
                    note.isTempoMarker ||
                    note.isCommandMarker ||
                    note.isLoopPoint ||
                    note.key < 0 ||
                    note.key >= PianoRoll::NUM_KEYS ||
                    note.duration <= 0)
                {
                    continue;
                }

                if (position_ >= note.startBeat &&
                    position_ < note.startBeat + note.duration)
                {
                    hasActiveVirtualNote = true;
                    break;
                }
            }
        }

        if (hasActiveVirtualNote)
        {
            std::vector<std::pair<int, int>> activeNotes;

            for (int channel : {1, 2, 3, 4})
            {
                for (const auto& note : *pianoRollNotesSnapshot_)
                {
                    if (note.channel != channel ||
                        note.isRest ||
                        note.isTempoMarker ||
                        note.isCommandMarker ||
                        note.isLoopPoint ||
                        note.key < 0 ||
                        note.key >= PianoRoll::NUM_KEYS ||
                        note.duration <= 0)
                    {
                        continue;
                    }

                    if (position_ < note.startBeat ||
                        position_ >= note.startBeat + note.duration)
                    {
                        continue;
                    }

                    bool pitchAlreadyAdded = false;

                    for (const auto& active : activeNotes)
                    {
                        if (active.first == note.key)
                        {
                            pitchAlreadyAdded = true;
                            break;
                        }
                    }

                    if (!pitchAlreadyAdded)
                        activeNotes.emplace_back(note.key, channel);
                }
            }

            keyboard_->setPlaybackNotes(activeNotes);
            return;
        }
    }

    // 普通播放区间及首次预览完成后，沿用 Worker 的活动音符状态。
    keyboard_->setPlaybackNotes(snapshot.activeNotes);
}

namespace PlaybackDetail
{
    namespace
    {
        // 按 Tempo map 计算两个时间轴位置之间的实际经过时间。
        // 无效 Tempo 对应的区间不参与累计，避免除零。
        double calculateElapsedSeconds(
            const PlaybackMetadata& metadata,
            double startPosition,
            double endPosition)
        {
            if (!std::isfinite(startPosition) ||
                !std::isfinite(endPosition) ||
                endPosition <= startPosition)
            {
                return 0.0;
            }

            double elapsedSeconds = 0.0;
            double cursor = startPosition;
            int activeTempo = 0;

            auto tempoIt = std::upper_bound(
                metadata.tempos.begin(),
                metadata.tempos.end(),
                startPosition,
                [](double position, const TempoPoint& tempo)
                {
                    return position <
                        static_cast<double>(tempo.position);
                }
            );

            if (tempoIt != metadata.tempos.begin())
                activeTempo = std::prev(tempoIt)->tempo;

            for (; tempoIt != metadata.tempos.end() &&
                tempoIt->position < endPosition;
                ++tempoIt)
            {
                const double tempoPosition =
                    static_cast<double>(tempoIt->position);

                if (tempoPosition > cursor)
                {
                    const double pixelsPerSecond =
                        pixelsPerSecondForTempo(activeTempo);

                    if (std::isfinite(pixelsPerSecond) &&
                        pixelsPerSecond > 0.0)
                    {
                        elapsedSeconds +=
                            (tempoPosition - cursor) /
                            pixelsPerSecond;
                    }

                    cursor = tempoPosition;
                }

                activeTempo = tempoIt->tempo;
            }

            if (endPosition > cursor)
            {
                const double pixelsPerSecond =
                    pixelsPerSecondForTempo(activeTempo);

                if (std::isfinite(pixelsPerSecond) &&
                    pixelsPerSecond > 0.0)
                {
                    elapsedSeconds +=
                        (endPosition - cursor) /
                        pixelsPerSecond;
                }
            }

            return elapsedSeconds;
        }
    }

PlaybackNoteState calculateActiveNoteState(
        const std::vector<PianoRollNote>& notes,
        double playbackPosition,
        const PlaybackMetadata& metadata,
        const std::vector<std::uint64_t>& tieGroupIds,
        const std::vector<PlaybackNotecutPoint>& notecutPoints,
        bool isPlaying,
        PlaybackNoteEventState& eventState,
        std::uint64_t loopWrapCount
    )
    {
    // 本函数只读取传入的不可变音符快照。

    std::vector<std::pair<int, int>> activeNotes;
    int pulse1Note = -1;
    int pulse2Note = -1;
    int triangleNote = -1;
    int noiseNote = -1;
    int pulse1StartBeat = -1;
    int pulse2StartBeat = -1;
    int triangleStartBeat = -1;
    int noiseStartBeat = -1;
    // 保存当前实际 Note 的地址，而不只是音高。
    // 相邻同音 Note 的地址不同，因此可以识别为两个独立事件。
    const PianoRollNote* pulse1ActiveNote = nullptr;
    const PianoRollNote* pulse2ActiveNote = nullptr;
    const PianoRollNote* triangleActiveNote = nullptr;
    const PianoRollNote* noiseActiveNote = nullptr;
    // 通过不可变 Notes 快照中的索引，读取现有 Tie Group ID。
    // 不重新扫描 number_of_note_tied marker，确保播放、Trigger ID
    // 和 Note Cut 使用同一份 Tie Group 身份数据。
    const auto getTieGroupId =
        [&notes, &tieGroupIds](const PianoRollNote* target)
        -> std::uint64_t
        {
            if (!target || notes.empty())
                return 0;

            const std::size_t noteIndex =
                static_cast<std::size_t>(target - notes.data());

            return noteIndex < tieGroupIds.size()
                ? tieGroupIds[noteIndex]
                : 0;
        };

    // 获取当前音符实际用于播放的音高。
    // 普通音符保持原始音高；Tie Group 使用组内第一个有效音符的音高。
    // 只修改计算结果，不修改原始 Notes 快照。
    const auto getPlaybackPitch =
        [&notes, &tieGroupIds, &getTieGroupId](const PianoRollNote* target)
        {
            if (!target)
                return -1;

            const std::uint64_t groupId =
                getTieGroupId(target);

            if (groupId == 0)
                return target->key;

            for (std::size_t i = 0; i < notes.size(); ++i)
            {
                if (i >= tieGroupIds.size() ||
                    tieGroupIds[i] != groupId)
                {
                    continue;
                }

                const auto& note = notes[i];

                if (note.channel != target->channel ||
                    note.isRest ||
                    note.isTempoMarker ||
                    note.isCommandMarker ||
                    note.isLoopPoint ||
                    note.key < 0 ||
                    note.key >= PianoRoll::NUM_KEYS ||
                    note.duration <= 0)
                {
                    continue;
                }

                return note.key;
            }

            return target->key;
        };
    // 获取当前音符对应的 Volume Envelope 起始位置。
    // 普通音符使用自身起点；Tie Group 使用组内最早的有效音符起点。
    const auto getPlaybackStartBeat =
        [&notes, &tieGroupIds, &getTieGroupId](const PianoRollNote* target)
        {
            if (!target)
                return -1;

            const std::uint64_t groupId =
                getTieGroupId(target);

            if (groupId == 0)
                return target->startBeat;

            int groupStartBeat = target->startBeat;

            for (std::size_t i = 0; i < notes.size(); ++i)
            {
                if (i >= tieGroupIds.size() ||
                    tieGroupIds[i] != groupId)
                {
                    continue;
                }

                const auto& note = notes[i];

                if (note.channel != target->channel ||
                    note.isRest ||
                    note.isTempoMarker ||
                    note.isCommandMarker ||
                    note.isLoopPoint ||
                    note.key < 0 ||
                    note.key >= PianoRoll::NUM_KEYS ||
                    note.duration <= 0)
                {
                    continue;
                }

                groupStartBeat =
                    std::min(groupStartBeat, note.startBeat);
            }

            return groupStartBeat;
        };
    // Collect every currently active channel note. Channel ordering is also
    // the duplicate-pitch color priority: Pulse 1 > Pulse 2 > Triangle > Noise.
    for (int channel : {1, 2, 3, 4}) {
        for (const auto& note : notes) {
            if (note.channel != channel ||
                note.isTempoMarker ||
                note.isCommandMarker ||
                note.isLoopPoint ||
                note.duration <= 0)
            {
                continue;
            }

            const std::uint64_t noteTieGroupId =
                getTieGroupId(&note);

            // 普通 Rest 仍然保持静音。
            // 只有 Tie Group 中的 Rest 才能作为活动音符。
            if (note.isRest && noteTieGroupId == 0)
                continue;

            // 非 Rest 音符仍必须具有有效音高。
            if (!note.isRest &&
                (note.key < 0 ||
                    note.key >= PianoRoll::NUM_KEYS))
            {
                continue;
            }
            if (playbackPosition >= note.startBeat &&
                playbackPosition < note.startBeat + note.duration) {
                const int playbackPitch = getPlaybackPitch(&note);
                // Pulse 1 和 Pulse 2 分别选择当前有效音符。
                if (channel == 1 && pulse1Note < 0)
                {
                    pulse1Note = playbackPitch;
                    pulse1StartBeat = note.startBeat;
                    pulse1ActiveNote = &note;
                }
                else if (channel == 2 && pulse2Note < 0)
                {
                    pulse2Note = playbackPitch;
                    pulse2StartBeat = note.startBeat;
                    pulse2ActiveNote = &note;
                }
                else if (channel == 3 && triangleNote < 0)
                {
                    triangleNote = playbackPitch;
                    triangleActiveNote = &note;
                    triangleStartBeat = note.startBeat;
                }
                else if (channel == 4 && noiseNote < 0)
                {
                    noiseNote = playbackPitch;
                    noiseActiveNote = &note;
                    noiseStartBeat = note.startBeat;
                }
                bool pitchAlreadyAdded = false;
                for (const auto& active : activeNotes)
                    if (active.first == playbackPitch)
                    {
                        pitchAlreadyAdded = true;
                        break;
                    }

                if (!pitchAlreadyAdded)
                    activeNotes.emplace_back(playbackPitch, channel);
            }
        }
    }
    // 判断当前音符是否已经到达对应的 Notecut 位置。
    //
    // 普通音符：通过 noteIndex 精确匹配。
    // Tie Group：通过现有 tieGroupId 匹配整个连音组。
    //
    // 不修改音符身份和 Trigger ID。
    const auto isNotecutActive =
        [&](const PianoRollNote* activeNote) -> bool
        {
            if (!isPlaying || !activeNote || notes.empty())
                return false;

            const std::size_t noteIndex =
                static_cast<std::size_t>(
                    activeNote - notes.data()
                    );

            const std::uint64_t activeTieGroupId =
                noteIndex < tieGroupIds.size()
                ? tieGroupIds[noteIndex]
                : 0;

            for (const auto& notecut : notecutPoints)
            {
                if (!std::isfinite(notecut.position) ||
                    playbackPosition < notecut.position)
                {
                    continue;
                }

                if (notecut.tieGroupId != 0)
                {
                    // Tie Group 只在整组最后一个 Notecut 位置静音。
                    if (activeTieGroupId == notecut.tieGroupId)
                        return true;
                }
                else if (activeTieGroupId == 0 &&
                    noteIndex == notecut.noteIndex)
                {
                    return true;
                }
            }

            return false;
        };

    const bool pulse1Notecut =
        isNotecutActive(pulse1ActiveNote);

    const bool pulse2Notecut =
        isNotecutActive(pulse2ActiveNote);

    const bool triangleNotecut =
        isNotecutActive(triangleActiveNote);

    const bool noiseNotecut =
        isNotecutActive(noiseActiveNote);

    // 必须在计算各命令状态之前检测 Loop 回绕。
    const bool loopWrapped =
        isPlaying &&
        eventState.hasLastLoopWrapCount_ &&
        loopWrapCount > eventState.lastLoopWrapCount_;

    // 回绕时收集上一轮最终生效的 Command Marker。
    // 第一次回绕允许读取 Loop 起点之前的初始命令；
    // 后续回绕只允许读取 Loop Body 内的命令。
    if (loopWrapped)
    {
        const bool firstWrapIncludesVirtualPreview =
            loopWrapCount == 1 &&
            metadata.hasVirtualNotesBeyondLoopEnd &&
            metadata.playbackEnd > metadata.loopEnd;

        const bool scanOnlyLoopBody = loopWrapCount > 1;

        const int carryEndPosition =
            firstWrapIncludesVirtualPreview
            ? metadata.playbackEnd
            : metadata.loopEnd;

        const auto findLastCommandMarker =
            [&notes, &metadata, scanOnlyLoopBody, carryEndPosition](
                int channel,
                const std::string& commandName)
            -> const PianoRollNote*
            {
                const PianoRollNote* result = nullptr;

                for (const auto& note : notes)
                {
                    if (!note.isCommandMarker ||
                        note.channel != channel ||
                        note.commandName != commandName ||
                        note.startBeat > carryEndPosition)
                    {
                        continue;
                    }

                    if (scanOnlyLoopBody &&
                        (note.startBeat < metadata.loopStart ||
                         note.startBeat > metadata.loopEnd))
                    {
                        continue;
                    }

                    // 同一位置最后出现的 Marker 优先。
                    if (!result ||
                        note.startBeat >= result->startBeat)
                    {
                        result = &note;
                    }
                }

                return result;
            };

        // duty_cycle：Pulse 1、Pulse 2 独立保存。
        for (int channel : { 1, 2 })
        {
            const auto* marker =
                findLastCommandMarker(channel, "duty_cycle");

            if (!marker)
                continue;

            try
            {
                size_t parsedLength = 0;
                const int value = std::stoi(
                    marker->commandValue,
                    &parsedLength);

                if (parsedLength != marker->commandValue.size() ||
                    value < 0 || value > 3)
                {
                    continue;
                }

                eventState.dutyCycleValue_[channel] =
                    marker->commandValue;
                eventState.hasDutyCycle_[channel] = true;
            }
            catch (...)
            {
            }
        }

        // noise_duty_cycle：仅 Noise 声道。
        if (const auto* marker =
            findLastCommandMarker(4, "noise_duty_cycle"))
        {
            try
            {
                size_t parsedLength = 0;
                const int value = std::stoi(
                    marker->commandValue,
                    &parsedLength);

                if (parsedLength == marker->commandValue.size() &&
                    value >= 0 && value <= 1)
                {
                    eventState.noiseDutyCycleValue_ =
                        marker->commandValue;
                    eventState.hasNoiseDutyCycle_ = true;
                }
            }
            catch (...)
            {
            }
        }

        // triangle_note_length：支持十进制和 $ 十六进制。
        if (const auto* marker =
            findLastCommandMarker(3, "triangle_note_length"))
        {
            try
            {
                const bool hexadecimal =
                    !marker->commandValue.empty() &&
                    marker->commandValue.front() == '$';

                const std::string valueText = hexadecimal
                    ? marker->commandValue.substr(1)
                    : marker->commandValue;

                size_t parsedLength = 0;
                const int value = std::stoi(
                    valueText,
                    &parsedLength,
                    hexadecimal ? 16 : 10);

                if (parsedLength == valueText.size() &&
                    value >= 0 && value <= 255)
                {
                    eventState.triangleNoteLengthValue_ =
                        marker->commandValue;
                    eventState.hasTriangleNoteLength_ = true;
                }
            }
            catch (...)
            {
            }
        }

        // volume 和 volume_envelope 分别保存。
        for (int channel : { 1, 2, 4 })
        {
            if (const auto* marker =
                findLastCommandMarker(channel, "volume"))
            {
                eventState.volumeValue_[channel] =
                    marker->commandValue;
                eventState.hasVolume_[channel] = true;
            }

            if (const auto* marker =
                findLastCommandMarker(channel, "volume_envelope"))
            {
                eventState.volumeEnvelopeValue_[channel] =
                    marker->commandValue;
                eventState.hasVolumeEnvelope_[channel] = true;
                eventState.volumeEnvelopeMarkerPosition_[channel] =
                    marker->startBeat;
                eventState.volumeEnvelopeMarkerLoopCount_[channel] =
                    loopWrapCount - 1;
            }
        }

        // Modulator 保存完整解析结果，而不是最终 Timer Offset。
        for (int channel : { 1, 2, 3, 4 })
        {
            const PianoRollNote* marker = nullptr;

    for (const auto& note : notes)
    {
        if (!note.isCommandMarker ||
            note.channel != channel ||
            note.commandName != "modulator" ||
            !note.hasResolvedModulatorSet ||
            note.startBeat > carryEndPosition)
        {
            continue;
        }

        if (scanOnlyLoopBody &&
            (note.startBeat < metadata.loopStart ||
             note.startBeat > metadata.loopEnd))
        {
            continue;
        }

        // 同一位置最后一个有效 Marker 优先。
        if (!marker ||
            note.startBeat >= marker->startBeat)
        {
            marker = &note;
        }
    }

    if (!marker)
                continue;

            eventState.modulatorSet_[channel] =
                marker->modulatorSet;
            eventState.hasModulatorSet_[channel] = true;
        }
    }
    // 根据当前播放位置获取每个 Pulse 声道最近生效的 duty_cycle。

    const auto getCurrentDuty =
        [&notes, playbackPosition, &eventState, &metadata, loopWrapCount](int channel)
        {
            int duty = 0;
            int latestPosition = -1;

            const bool useInherited =
                loopWrapCount > 0 &&
                eventState.hasDutyCycle_[channel] &&
                playbackPosition >= metadata.loopStart;

            if (useInherited)
            {
                try
                {
                    size_t parsedLength = 0;
                    const int value = std::stoi(
                        eventState.dutyCycleValue_[channel],
                        &parsedLength);

                    if (parsedLength ==
                        eventState.dutyCycleValue_[channel].size() &&
                        value >= 0 && value <= 3)
                    {
                        duty = value;
                        latestPosition = metadata.loopStart - 1;
                    }
                }
                catch (...)
                {
                }
            }

            for (const auto& note : notes)
            {
                if (!note.isCommandMarker ||
                    note.channel != channel ||
                    note.commandName != "duty_cycle" ||
                    note.startBeat > playbackPosition ||
                    (useInherited &&
                        note.startBeat < metadata.loopStart))
                {
                    continue;
                }

                int value = 2;

                try
                {
                    size_t parsedLength = 0;
                    value = std::stoi(note.commandValue, &parsedLength);

                    if (parsedLength != note.commandValue.size() ||
                        value < 0 || value > 3)
                    {
                        continue;
                    }
                }
                catch (...)
                {
                    continue;
                }

                if (note.startBeat >= latestPosition)
                {
                    latestPosition = note.startBeat;
                    duty = value;
                }
            }

            return duty;
        };

    const int pulse1Duty = getCurrentDuty(1);
    const int pulse2Duty = getCurrentDuty(2);
    // 根据当前播放位置获取 Noise 声道最近生效的 noise_duty_cycle。
    // 默认值 0 对应 NES Noise 的正常 LFSR 模式。

    const auto getCurrentNoiseDutyCycle =
        [&notes, playbackPosition, &eventState, &metadata, loopWrapCount]()
        {
            int dutyCycle = 0;
            int latestPosition = -1;

            const bool useInherited =
                loopWrapCount > 0 &&
                eventState.hasNoiseDutyCycle_ &&
                playbackPosition >= metadata.loopStart;

            if (useInherited)
            {
                try
                {
                    size_t parsedLength = 0;
                    const int value = std::stoi(
                        eventState.noiseDutyCycleValue_,
                        &parsedLength);

                    if (parsedLength ==
                        eventState.noiseDutyCycleValue_.size() &&
                        value >= 0 && value <= 1)
                    {
                        dutyCycle = value;
                        latestPosition = metadata.loopStart - 1;
                    }
                }
                catch (...)
                {
                }
            }

            for (const auto& note : notes)
            {
                if (!note.isCommandMarker ||
                    note.channel != 4 ||
                    note.commandName != "noise_duty_cycle" ||
                    note.startBeat > playbackPosition ||
                    (useInherited &&
                        note.startBeat < metadata.loopStart))
                {
                    continue;
                }

                int value = 0;

                try
                {
                    size_t parsedLength = 0;
                    value = std::stoi(note.commandValue, &parsedLength);

                    if (parsedLength != note.commandValue.size() ||
                        value < 0 || value > 1)
                    {
                        continue;
                    }
                }
                catch (...)
                {
                    continue;
                }

                if (note.startBeat >= latestPosition)
                {
                    latestPosition = note.startBeat;
                    dutyCycle = value;
                }
            }

            return dutyCycle;
        };


    const int noiseDutyCycle = getCurrentNoiseDutyCycle();

    // 根据当前播放位置获取 Triangle 最近生效的
    // triangle_note_length。默认值保持原来的 $4008 = 0。

    const auto getCurrentTriangleNoteLength =
        [&notes, playbackPosition, &eventState, &metadata, loopWrapCount]()
        {
            int noteLength = 0;
            int latestPosition = -1;

            const bool useInherited =
                loopWrapCount > 0 &&
                eventState.hasTriangleNoteLength_ &&
                playbackPosition >= metadata.loopStart;

            const auto parseValue =
                [](const std::string& text, int& value)
                {
                    try
                    {
                        const bool hexadecimal =
                            !text.empty() && text.front() == '$';

                        const std::string valueText = hexadecimal
                            ? text.substr(1)
                            : text;

                        size_t parsedLength = 0;
                        value = std::stoi(
                            valueText,
                            &parsedLength,
                            hexadecimal ? 16 : 10);

                        return parsedLength == valueText.size() &&
                            value >= 0 && value <= 255;
                    }
                    catch (...)
                    {
                        return false;
                    }
                };

            if (useInherited)
            {
                int value = 0;

                if (parseValue(
                    eventState.triangleNoteLengthValue_,
                    value))
                {
                    noteLength = value;
                    latestPosition = metadata.loopStart - 1;
                }
            }

            for (const auto& note : notes)
            {
                if (!note.isCommandMarker ||
                    note.channel != 3 ||
                    note.commandName != "triangle_note_length" ||
                    note.startBeat > playbackPosition ||
                    (useInherited &&
                        note.startBeat < metadata.loopStart))
                {
                    continue;
                }

                int value = 0;

                if (!parseValue(note.commandValue, value))
                    continue;

                if (note.startBeat >= latestPosition)
                {
                    latestPosition = note.startBeat;
                    noteLength = value;
                }
            }

            return noteLength;
        };


    const int triangleNoteLength =
        getCurrentTriangleNoteLength();

    // 计算指定声道从当前 Note 开始到播放位置为止的累计 Timer 偏移。
    //
    // pitch_envelope:
    // $00-$7F = 0~127
    // $80-$FF = -128~-1
    //
    // 每个 NES 播放帧累计一次当前速度。
    // 新 Note 开始时累计值归零，但继续沿用当前有效速度。
    // 命令改变速度时，不重置此前累计的偏移。
    struct PitchEnvelopePoint
    {
        int position = 0;
        int rate = 0;
    };

    const auto parsePitchEnvelopeRate =
        [](const std::string& valueText, int& rate)
        {
            if (valueText.size() != 3 ||
                valueText.front() != '$')
            {
                return false;
            }

            try
            {
                size_t parsedLength = 0;
                const int value = std::stoi(
                    valueText.substr(1),
                    &parsedLength,
                    16
                );

                if (parsedLength != 2 ||
                    value < 0 ||
                    value > 0xFF)
                {
                    return false;
                }

                rate = value >= 0x80
                    ? value - 0x100
                    : value;

                return true;
            }
            catch (...)
            {
                return false;
            }
        };

    // 回绕时，将上一轮最后有效的 Pitch Envelope Rate
    // 保存为下一轮 Loop 起点的继承状态。
    if (loopWrapped)
    {
        const bool firstWrapIncludesVirtualPreview =
            loopWrapCount == 1 &&
            metadata.hasVirtualNotesBeyondLoopEnd &&
            metadata.playbackEnd > metadata.loopEnd;

        const bool scanOnlyLoopBody =
            loopWrapCount > 1;

        const int carryEndPosition =
            firstWrapIncludesVirtualPreview
            ? metadata.playbackEnd
            : metadata.loopEnd;

        for (int channel : { 1, 2, 3, 4 })
        {
            std::vector<PitchEnvelopePoint> markers;

            for (const auto& note : notes)
            {
                if (!note.isCommandMarker ||
                    note.channel != channel ||
                    note.commandName != "pitch_envelope" ||
                    note.startBeat > carryEndPosition)
                {
                    continue;
                }

                if (scanOnlyLoopBody &&
                    (note.startBeat < metadata.loopStart ||
                     note.startBeat > metadata.loopEnd))
                {
                    continue;
                }

                int rate = 0;

                if (!parsePitchEnvelopeRate(
                    note.commandValue,
                    rate))
                {
                    continue;
                }

                markers.push_back({
                    note.startBeat,
                    rate
                    });
            }

            // 同一位置保留原始 Notes 顺序；
            // 最后一个有效命令决定继承值。
            std::stable_sort(
                markers.begin(),
                markers.end(),
                [](const PitchEnvelopePoint& a,
                    const PitchEnvelopePoint& b)
                {
                    return a.position < b.position;
                }
            );

            // 当前轮次没有新命令时，继续保留上一轮的状态。
            if (!markers.empty())
            {
                eventState.pitchEnvelopeRate_[channel] =
                    markers.back().rate;
                eventState.hasPitchEnvelopeRate_[channel] = true;
            }
        }
    }

    const auto getCurrentPitchEnvelopeOffset =
        [&notes,
         playbackPosition,
         &metadata,
         &eventState,
         loopWrapCount,
         &parsePitchEnvelopeRate](
            int channel,
            int noteStartBeat)
        {
            constexpr double NES_FRAME_RATE = 60.0988;

            if (noteStartBeat < 0 ||
                playbackPosition < static_cast<double>(noteStartBeat))
            {
                return 0;
            }

            std::vector<PitchEnvelopePoint> markers;

            for (const auto& note : notes)
            {
                if (!note.isCommandMarker ||
                    note.channel != channel ||
                    note.commandName != "pitch_envelope" ||
                    note.startBeat > playbackPosition ||
                    (loopWrapCount > 0 &&
                     eventState.hasPitchEnvelopeRate_[channel] &&
                     noteStartBeat >= metadata.loopStart &&
                     note.startBeat < metadata.loopStart))
                {
                    continue;
                }
                int signedValue = 0;

                if (!parsePitchEnvelopeRate(
                    note.commandValue,
                    signedValue))
                {
                    continue;
                }

                markers.push_back({
                    note.startBeat,
                    signedValue
                    });
            }

            // 保持同一位置 marker 在原始 notes 中的顺序。
            // 同一位置最后一个有效命令优先。
            std::stable_sort(
                markers.begin(),
                markers.end(),
                [](const PitchEnvelopePoint& a,
                    const PitchEnvelopePoint& b)
                {
                    return a.position < b.position;
                }
            );

            // 从 Note 起点到指定位置，计算已经进入的播放帧数。
            //
            // 新 Note 起点后的第一个部分帧也属于起音帧，
            // 必须应用 Note 起点时已经生效的 Pitch Envelope Rate。
            // 后续帧仍按实际经过时间和 NES 帧率计算。
            const auto getElapsedFrames =
                [&](double endPosition)
                {
                    const double elapsedSeconds =
                        PlaybackDetail::calculateElapsedSeconds(
                            metadata,
                            static_cast<double>(noteStartBeat),
                            endPosition
                        );

                    if (elapsedSeconds <= 0.0)
                        return 1LL;

                    const double elapsedFrames =
                        elapsedSeconds * NES_FRAME_RATE;

                    return std::max(
                        1LL,
                        static_cast<long long>(
                            std::ceil(elapsedFrames - 1e-9)
                            )
                    );
                };
            int currentRate =
                loopWrapCount > 0 &&
                eventState.hasPitchEnvelopeRate_[channel] &&
                noteStartBeat >= metadata.loopStart
                ? eventState.pitchEnvelopeRate_[channel]
                : 0;

            std::size_t markerIndex = 0;

            // 先取得 Note 开始时已经生效的速度。
            // 这部分 marker 不产生累计偏移。
            while (markerIndex < markers.size() &&
                markers[markerIndex].position <= noteStartBeat)
            {
                currentRate = markers[markerIndex].rate;
                ++markerIndex;
            }

            long long accumulatedOffset = 0;
            long long previousFrameCount = 0;

            // 逐个处理 Note 开始之后的 pitch_envelope marker。
            while (markerIndex < markers.size())
            {
                const int markerPosition =
                    markers[markerIndex].position;

                const long long frameCount =
                    getElapsedFrames(
                        static_cast<double>(markerPosition)
                    );

                // marker 之前经过的帧仍使用旧速度。
                accumulatedOffset +=
                    (frameCount - previousFrameCount) *
                    static_cast<long long>(currentRate);

                previousFrameCount = frameCount;

                // 同一位置的多个 marker 不产生额外经过帧数。
                // 最后一个有效 marker 决定后续帧的速度。
                while (markerIndex < markers.size() &&
                    markers[markerIndex].position == markerPosition)
                {
                    currentRate = markers[markerIndex].rate;
                    ++markerIndex;
                }
            }

            const long long currentFrameCount =
                getElapsedFrames(playbackPosition);

            accumulatedOffset +=
                (currentFrameCount - previousFrameCount) *
                static_cast<long long>(currentRate);

            // Timer 最终会限制在 0~2047。
            // 将偏移限制在 ±2047 不会改变最终可观察结果。
            return static_cast<int>(
                std::clamp(
                    accumulatedOffset,
                    -2047LL,
                    2047LL
                )
                );
        };

        // 根据当前 Note 起点和最近生效的 modulator 命令，
        // 计算当前播放位置对应的 Timer 调制偏移。
        //
        // 调制序列：
        // 0 -> +rate -> +2*rate -> +rate -> 0
        //   -> -rate -> -2*rate -> -rate -> 0 -> ...
        //
        // 第 0 帧保持基础 Timer。
        // 从第 1 帧开始，根据 frameRate 推进调制。
        // 每个新 Note 都重新开始调制相位。
        //
        // 所有四个声道（包括 Noise）均使用 Modulator。

        const auto getCurrentModulatorOffset =
            [&notes, playbackPosition, &metadata, &eventState, loopWrapCount](
                int channel,
                int noteStartBeat,
                int phaseStartBeat)
            {
                constexpr double NES_FRAME_RATE = 60.0988;

                if (noteStartBeat < 0 ||
                    phaseStartBeat < 0 ||
                    playbackPosition <= static_cast<double>(phaseStartBeat))
                {
                    return 0;
                }

                // 查找当前 Note 起点之前或同一位置最近生效的
                // Modulator marker。

                const bool useInherited =
                    loopWrapCount > 0 &&
                    eventState.hasModulatorSet_[channel] &&
                    noteStartBeat >= metadata.loopStart;

                const ModulatorSet* modulatorSet = nullptr;

                if (useInherited)
                {
                    modulatorSet =
                        &eventState.modulatorSet_[channel];
                }

                int latestPosition =
                    useInherited ? metadata.loopStart - 1 : -1;

                for (const auto& note : notes)
                {
                    if (!note.isCommandMarker ||
                        note.channel != channel ||
                        note.commandName != "modulator" ||
                        !note.hasResolvedModulatorSet ||
                        note.startBeat > noteStartBeat ||
                        (useInherited &&
                            note.startBeat < metadata.loopStart))
                    {
                        continue;
                    }

                    if (note.startBeat >= latestPosition)
                    {
                        latestPosition = note.startBeat;
                        modulatorSet = &note.modulatorSet;
                    }
                }

                if (!modulatorSet)
                    return 0;


                const int timerChangeRate =
                    modulatorSet->timerChangeRate;

                const int directionChangeCount =
                    modulatorSet->directionChangeCount;

                const int frameRate =
                    modulatorSet->frameRate;

                // 任一参数为 0 时，不产生 Timer 调制。
                if (timerChangeRate <= 0 ||
                    directionChangeCount <= 0 ||
                    frameRate <= 0)
                {
                    return 0;
                }

                // 将经过时间转换为完整 NES 播放帧数。
                const double elapsedSeconds =
                    PlaybackDetail::calculateElapsedSeconds(
                        metadata,
                        static_cast<double>(phaseStartBeat),
                        playbackPosition);

                const long long elapsedFrames =
                    static_cast<long long>(
                        std::floor(
                            elapsedSeconds * NES_FRAME_RATE + 1e-9
                        )
                        );

                // 第 0 帧不调制。
                if (elapsedFrames <= 0)
                    return 0;

                // frameRate = 1：
                // 第 1 帧变化一次，第 2 帧变化两次。
                //
                // frameRate = 2：
                // 第 1、2 帧保持第一档，
                // 第 3、4 帧保持第二档。
                const long long stepIndex =
                    (elapsedFrames - 1) / frameRate;

                // 一个完整周期包含四个方向阶段。
                const long long period =
                    4LL * directionChangeCount;

                const long long phase =
                    stepIndex % period;

                long long offset = 0;

                // 第一阶段：从基础 Timer 向上增加。
                if (phase < directionChangeCount)
                {
                    offset =
                        (phase + 1) *
                        static_cast<long long>(timerChangeRate);
                }
                // 第二阶段：向下回到基础 Timer。
                else if (phase < 2LL * directionChangeCount)
                {
                    offset =
                        (2LL * directionChangeCount - phase - 1) *
                        static_cast<long long>(timerChangeRate);
                }
                // 第三阶段：从基础 Timer 向下减少。
                else if (phase < 3LL * directionChangeCount)
                {
                    offset =
                        -(phase - 2LL * directionChangeCount + 1) *
                        static_cast<long long>(timerChangeRate);
                }
                // 第四阶段：向上回到基础 Timer。
                else
                {
                    offset =
                        -(4LL * directionChangeCount - phase - 1) *
                        static_cast<long long>(timerChangeRate);
                }

                return static_cast<int>(offset);
            };

        // Pitch Envelope 与 Modulator 的 Timer 偏移相加。
        // 最终 Timer 的 0~2047 限幅仍由 KeyboardAudio 负责。
        const int pulse1TimerOffset =
    getCurrentPitchEnvelopeOffset(
        1, getPlaybackStartBeat(pulse1ActiveNote)) +
    getCurrentModulatorOffset(
        1,
        pulse1StartBeat,
        getPlaybackStartBeat(pulse1ActiveNote));

        const int pulse2TimerOffset =
    getCurrentPitchEnvelopeOffset(
        2, getPlaybackStartBeat(pulse2ActiveNote)) +
    getCurrentModulatorOffset(
        2,
        pulse2StartBeat,
        getPlaybackStartBeat(pulse2ActiveNote));

        const int triangleTimerOffset =
    getCurrentPitchEnvelopeOffset(
        3, getPlaybackStartBeat(triangleActiveNote)) +
    getCurrentModulatorOffset(
        3,
        triangleStartBeat,
        getPlaybackStartBeat(triangleActiveNote));

        // Noise 的 Pitch Envelope 与 Modulator 偏移相加。
        // 最终 Noise Period Index 仍由 KeyboardAudio 限制在 0～15。
        const int noisePitchEnvelopeOffset =
    getCurrentPitchEnvelopeOffset(
        4, getPlaybackStartBeat(noiseActiveNote)) +
    getCurrentModulatorOffset(
        4,
        noiseStartBeat,
        getPlaybackStartBeat(noiseActiveNote));

        // 根据当前播放位置计算 Pulse 声道的有效音量。
        // volume_envelope 的格式：
        // volume_decay, amount, interval
        // volume_attack, amount, interval
        const auto getCurrentVolume =
            [&notes, &tieGroupIds, playbackPosition, &metadata,
            &eventState, loopWrapCount, loopWrapped](
                int channel,
                int noteStartBeat,
                int envelopeStartBeat,
                const PianoRollNote* activeNote,
                std::uint64_t tieGroupId,
                bool& volumeEnabled)
            {
                constexpr double NES_FRAME_RATE = 60.0988;
                volumeEnabled = false;

                if (noteStartBeat < 0)
                    return 0;


                // Loop 回绕后，先使用上一轮继承的命令状态。
                // 当前 Loop Body 内的新 Marker 可以覆盖继承值。
                const bool useInherited =
                    loopWrapCount > 0 &&
                    noteStartBeat >= metadata.loopStart;

                std::string volumeCommandValue;
                std::string envelopeCommandValue;

                bool hasVolumeCommand = false;
                bool hasEnvelopeCommand = false;

                int volumeMarkerPosition = -1;
                int envelopeMarkerPosition = -1;
                int envelopeMarkerIdentityPosition = -1;
                std::uint64_t envelopeMarkerIdentityLoopCount = 0;
                if (useInherited)
                {
                    if (eventState.hasVolume_[channel])
                    {
                        volumeCommandValue =
                            eventState.volumeValue_[channel];

                        hasVolumeCommand = true;
                        volumeMarkerPosition =
                            metadata.loopStart - 1;
                    }

                    if (eventState.hasVolumeEnvelope_[channel])
                    {
                        envelopeCommandValue =
                            eventState.volumeEnvelopeValue_[channel];

                        hasEnvelopeCommand = true;
                        envelopeMarkerPosition =
                            metadata.loopStart - 1;

                    envelopeMarkerIdentityPosition =
                        eventState.volumeEnvelopeMarkerPosition_[channel];

                    envelopeMarkerIdentityLoopCount =
                        eventState.volumeEnvelopeMarkerLoopCount_[channel];
                    }
                }

                // 查找当前 Note 起点之前最近生效的命令。
                // 已继承状态存在时，不再读取 Loop 起点之前的旧 Marker。
                for (const auto& note : notes)
                {
                    if (!note.isCommandMarker ||
                        note.channel != channel ||
                        note.startBeat > noteStartBeat ||
                        (useInherited &&
                            note.startBeat < metadata.loopStart))
                    {
                        continue;
                    }

                    if (note.commandName == "volume")
                    {
                        if (note.startBeat >= volumeMarkerPosition)
                        {
                            volumeCommandValue = note.commandValue;
                            volumeMarkerPosition = note.startBeat;
                            hasVolumeCommand = true;
                        }
                    }
                    else if (note.commandName == "volume_envelope")
                    {
                        if (note.startBeat >= envelopeMarkerPosition)
                        {
                            envelopeCommandValue = note.commandValue;
                            envelopeMarkerPosition = note.startBeat;
                            hasEnvelopeCommand = true;

                            envelopeMarkerIdentityPosition =
                                note.startBeat;
                            envelopeMarkerIdentityLoopCount =
                                loopWrapCount;
                        }
                    }
                }

                // 只有显式 volume marker 才授权启用 APU Constant Volume。
                // volume_envelope 不能单独启用音量。
                if (!hasVolumeCommand)
                    return 0;

                volumeEnabled = true;
                int baseVolume = 0;

                const auto parseInteger = [](const std::string& text, int& result)
                    {
                        try
                        {
                            size_t parsedLength = 0;
                            result = std::stoi(text, &parsedLength);

                            return text.find_first_not_of(
                                " \t\r\n",
                                parsedLength
                            ) == std::string::npos;
                        }
                        catch (...)
                        {
                            return false;
                        }
                    };

                const auto trim = [](const std::string& text)
                    {
                        const size_t first =
                            text.find_first_not_of(" \t\r\n");

                        if (first == std::string::npos)
                            return std::string();

                        const size_t last =
                            text.find_last_not_of(" \t\r\n");

                        return text.substr(first, last - first + 1);
                    };

                if (hasVolumeCommand)
                {
                    int value = 15;

                    if (parseInteger(volumeCommandValue, value) &&
                        value >= 0 && value <= 15)
                    {
                        baseVolume = value;
                    }
                }

                if (!hasEnvelopeCommand)
                    return baseVolume;

                // 解析完整的 volume_envelope 参数。
                const std::string & commandValue =
                    envelopeCommandValue;

                const size_t comma1 = commandValue.find(',');
                if (comma1 == std::string::npos)
                    return baseVolume;

                const size_t comma2 =
                    commandValue.find(',', comma1 + 1);

                if (comma2 == std::string::npos ||
                    commandValue.find(',', comma2 + 1) != std::string::npos)
                {
                    return baseVolume;
                }

                const std::string envelopeType =
                    trim(commandValue.substr(0, comma1));

                const std::string amountText =
                    trim(commandValue.substr(
                        comma1 + 1,
                        comma2 - comma1 - 1));

                const std::string intervalText =
                    trim(commandValue.substr(comma2 + 1));

                int amount = 0;
                int interval = 0;

                if (!parseInteger(amountText, amount) ||
                    !parseInteger(intervalText, interval) ||
                    amount < 0 || amount > 15 ||
                    interval < 0 || interval > 127)
                {
                    return baseVolume;
                }

                // 0 间隔或 0 变化量不产生音量变化。
                if (interval == 0 || amount == 0)
                    return baseVolume;

                // 连音组内沿用组内第一个有效音符的 Envelope 计时起点。
                // 如果之后出现新的 volume_envelope 命令，则从新命令位置重新计时。
                const int effectiveEnvelopeStartBeat =
                    std::max(
                        envelopeStartBeat,
                        envelopeMarkerPosition
                    );

                double elapsedFrames = 0.0;

                if (tieGroupId != 0 && activeNote)
                {
                    // Tie Group 的包络只累计组内有效音符实际播放的帧数；
                    // 音符之间的空隙不计入累计值。
                    std::vector<const PianoRollNote*> groupNotes;
                    groupNotes.reserve(notes.size());

                    for (std::size_t i = 0; i < notes.size(); ++i)
                    {
                        const auto& note = notes[i];

                        if (i >= tieGroupIds.size() ||
                            tieGroupIds[i] != tieGroupId ||
                            note.channel != channel ||
                            note.isRest ||
                            note.isTempoMarker ||
                            note.isCommandMarker ||
                            note.isLoopPoint ||
                            note.key < 0 ||
                            note.key >= PianoRoll::NUM_KEYS ||
                            note.duration <= 0)
                        {
                            continue;
                        }

                        groupNotes.push_back(&note);
                    }

                    std::stable_sort(
                        groupNotes.begin(),
                        groupNotes.end(),
                        [](const PianoRollNote* left,
                            const PianoRollNote* right)
                        {
                            return left->startBeat < right->startBeat;
                        }
                    );

                    // 判断当前 Tie Group 或 Envelope Marker 是否发生变化。
                    const bool newTieGroup =
                        !eventState.hasVolumeEnvelopeElapsedFrames_[channel] ||
                        eventState.volumeEnvelopeTieGroupId_[channel] != tieGroupId;

                    const bool newEnvelopeMarker =
                        envelopeMarkerIdentityPosition >= 0 &&
                        (
                            eventState.volumeEnvelopeMarkerPosition_[channel] !=
                            envelopeMarkerIdentityPosition ||
                            (
                                envelopeMarkerIdentityPosition >= metadata.loopStart &&
                                eventState.volumeEnvelopeMarkerLoopCount_[channel] !=
                                envelopeMarkerIdentityLoopCount
                                )
                            );
                    // 新 Tie Group 或新执行的 Envelope Marker：
                    // 从新的有效起点重新累计。
                    if (newTieGroup || newEnvelopeMarker)
                    {
                        eventState.volumeEnvelopeElapsedFrames_[channel] = 0.0;
                        eventState.volumeEnvelopeStopped_[channel] = false;

                        eventState.volumeEnvelopeTieGroupId_[channel] =
                            tieGroupId;

                        eventState.volumeEnvelopeMarkerPosition_[channel] =
                            envelopeMarkerIdentityPosition;

                        eventState.volumeEnvelopeMarkerLoopCount_[channel] =
                            envelopeMarkerIdentityLoopCount;

                        eventState.volumeEnvelopeLastPosition_[channel] =
                            static_cast<double>(effectiveEnvelopeStartBeat);

                        eventState.hasVolumeEnvelopeLastPosition_[channel] =
                            true;

                        eventState.hasVolumeEnvelopeElapsedFrames_[channel] =
                            true;
                    }

                    double& cumulativeFrames =
                        eventState.volumeEnvelopeElapsedFrames_[channel];

                    bool& envelopeStopped =
                        eventState.volumeEnvelopeStopped_[channel];

                    double& lastPosition =
                        eventState.volumeEnvelopeLastPosition_[channel];

                    // 处理一个时间轴区间。
                    // 只累计 Tie Group 音符实际覆盖的部分。
                    const auto accumulateRange =
                        [&](double rangeStart, double rangeEnd)
                        {
                            if (envelopeStopped ||
                                !std::isfinite(rangeStart) ||
                                !std::isfinite(rangeEnd) ||
                                rangeEnd <= rangeStart)
                            {
                                return;
                            }

                            for (const PianoRollNote* note : groupNotes)
                            {
                                const double segmentStart = std::max(
                                    static_cast<double>(note->startBeat),
                                    static_cast<double>(effectiveEnvelopeStartBeat));

                                const double segmentEnd =
                                    static_cast<double>(
                                        note->startBeat + note->duration);

                                const double playedStart =
                                    std::max(rangeStart, segmentStart);

                                const double playedEnd =
                                    std::min(rangeEnd, segmentEnd);

                                if (playedEnd <= playedStart)
                                    continue;

            const double beforeFrames = cumulativeFrames;

            const double addedFrames =
                PlaybackDetail::calculateElapsedSeconds(
                                        metadata,
                                        playedStart,
                                        playedEnd
                ) * NES_FRAME_RATE;

            cumulativeFrames += addedFrames;

                                // 只有完整跨过音符结束边界时，
                                // 才检查原有 Envelope 停止条件。
                                if (rangeEnd >= segmentEnd &&
                                    rangeStart < segmentEnd)
                                {
                                    const double boundaryFrames =
                                        std::floor(cumulativeFrames + 1e-9);

                                    const double nearestMultiple =
                                        std::round(
                                            boundaryFrames / interval
                                        ) * interval;

                                    if (boundaryFrames > 0 &&
                                        std::abs(
                                            boundaryFrames - nearestMultiple
                                        ) < 1e-7)
                                    {
                                        cumulativeFrames = std::max(
                                            0.0,
                                            nearestMultiple - 1.0
                                        );

                                        envelopeStopped = true;
                                        break;
                                    }
                                }
                            }
                        };

                    if (!eventState.hasVolumeEnvelopeLastPosition_[channel])
                    {
                        lastPosition =
                            static_cast<double>(effectiveEnvelopeStartBeat);

                        eventState.hasVolumeEnvelopeLastPosition_[channel] =
                            true;
                    }

                    if (!envelopeStopped)
                    {
                        if (loopWrapped)
                        {
                            // 首次回绕可能发生在虚拟预览结束位置；
                            // 后续回绕则使用普通 Loop End。
                            const bool firstWrapIncludesVirtualPreview =
                                loopWrapCount == 1 &&
                                metadata.hasVirtualNotesBeyondLoopEnd &&
                                metadata.playbackEnd > metadata.loopEnd;

                            const double carryEndPosition =
                                firstWrapIncludesVirtualPreview
                                ? static_cast<double>(metadata.playbackEnd)
                                : static_cast<double>(metadata.loopEnd);

        // 新 Tie Group 或新 Envelope Marker 已经重置计时，
        // 不应再把回绕前的预览时间补进新状态。
        if (!newTieGroup && !newEnvelopeMarker)
        {
            // 补齐回绕前最后一段实际播放时间。
            accumulateRange(
                lastPosition,
                carryEndPosition
            );
        }

                            // 如果 Envelope 尚未停止，
                            // 从 Loop 起点累计本轮已经播放的部分。
                            if (!envelopeStopped)
                            {
                                accumulateRange(
                                    static_cast<double>(metadata.loopStart),
                                    playbackPosition
                                );
                            }
                        }
                        else
                        {
                            // 同一轮内只累计上一次计算位置之后的新区间。
                            accumulateRange(
                                lastPosition,
                                playbackPosition
                            );
                        }
                    }

                    // 保存本次位置，供下一次 PCM 批次继续累计。
                    lastPosition = playbackPosition;

                    elapsedFrames = envelopeStopped
                        ? cumulativeFrames
                        : std::floor(cumulativeFrames + 1e-9);
                }
                else
                {
                    // 普通音符维持原有的连续时间计算行为。
                    const double elapsedSeconds =
                        PlaybackDetail::calculateElapsedSeconds(
                            metadata,
                            static_cast<double>(
                                effectiveEnvelopeStartBeat
                                ),
                            playbackPosition
                        );

                    elapsedFrames = std::floor(
                        elapsedSeconds * NES_FRAME_RATE + 1e-9);
                }

                const double steps =
                    std::floor(elapsedFrames / interval);

                const double volumeChange =
                    steps * static_cast<double>(amount);

                if (envelopeType == "volume_decay")
                {
                    return volumeChange >= baseVolume
                        ? 0
                        : baseVolume - static_cast<int>(volumeChange);
                }

                if (envelopeType == "volume_attack")
                {
                    return volumeChange >= baseVolume
                        ? baseVolume
                        : static_cast<int>(volumeChange);
                }

                return baseVolume;
            };
        bool pulse1VolumeEnabled = false;
        bool pulse2VolumeEnabled = false;
        bool noiseVolumeEnabled = false;

        const int pulse1Volume =
            getCurrentVolume(
                1,
                pulse1StartBeat,
                getPlaybackStartBeat(pulse1ActiveNote),
                pulse1ActiveNote,
                getTieGroupId(pulse1ActiveNote),
                pulse1VolumeEnabled
            );
        const int pulse2Volume =
            getCurrentVolume(
                2,
                pulse2StartBeat,
                getPlaybackStartBeat(pulse2ActiveNote),
                pulse2ActiveNote,
                getTieGroupId(pulse2ActiveNote),
                pulse2VolumeEnabled
            );
        const int noiseVolume =
            getCurrentVolume(
                4,
                noiseStartBeat,
                getPlaybackStartBeat(noiseActiveNote),
                noiseActiveNote,
                getTieGroupId(noiseActiveNote),
                noiseVolumeEnabled
            );

        // 更新单个声道的音符触发序号。
        // 同一 Tie Group 内切换 Note 时，不增加 Trigger ID。
        const auto updateTimelineTrigger =
            [&getTieGroupId, loopWrapped](
                const PianoRollNote* currentNote,
                const PianoRollNote*& previousNote,
                std::uint64_t& triggerId)
            {
                if (!currentNote)
                {
                    previousNote = nullptr;
                    return;
                }

                if (currentNote == previousNote && !loopWrapped)
                    return;

                const std::uint64_t currentTieGroupId =
                    getTieGroupId(currentNote);

                const std::uint64_t previousTieGroupId =
                    getTieGroupId(previousNote);

                const bool continuesTieGroup =
                    currentTieGroupId != 0 &&
                    currentTieGroupId == previousTieGroupId;

                const bool continuesSourceNoteAcrossLoop =
                    loopWrapped &&
                    previousNote &&
                    currentNote->sourceNoteIndex !=
                        (std::numeric_limits<std::size_t>::max)() &&
                    currentNote->sourceNoteIndex ==
                        previousNote->sourceNoteIndex;

                if (!continuesTieGroup &&
                    !continuesSourceNoteAcrossLoop)
                {
                    ++triggerId;
                }
                previousNote = currentNote;
            };

        // 只有时间轴处于播放状态时才更新音频事件状态。
        if (isPlaying)
        {
            updateTimelineTrigger(
                pulse1ActiveNote,
                eventState.lastPulse1TimelineNote_,
                eventState.pulse1TriggerId_
            );

            updateTimelineTrigger(
                pulse2ActiveNote,
                eventState.lastPulse2TimelineNote_,
                eventState.pulse2TriggerId_
            );

            updateTimelineTrigger(
                triangleActiveNote,
                eventState.lastTriangleTimelineNote_,
                eventState.triangleTriggerId_
            );

            updateTimelineTrigger(
                noiseActiveNote,
                eventState.lastNoiseTimelineNote_,
                eventState.noiseTriggerId_
            );
            // 四个声道都处理完毕后，统一更新一次 Loop 计数。
            eventState.lastLoopWrapCount_ = loopWrapCount;
            eventState.hasLastLoopWrapCount_ = true;
        }

        PlaybackNoteState state;

        state.activeNotes = std::move(activeNotes);
        state.updateTimelineAudio = isPlaying;
        state.pulse1Notecut = pulse1Notecut;
        state.pulse2Notecut = pulse2Notecut;
        state.triangleNotecut = triangleNotecut;
        state.noiseNotecut = noiseNotecut;
        state.pulse1Note = pulse1Note;
        state.pulse2Note = pulse2Note;
        state.pulse1Duty = pulse1Duty;
        state.pulse2Duty = pulse2Duty;
        state.pulse1Volume = pulse1Volume;
        state.pulse2Volume = pulse2Volume;
        state.pulse1VolumeEnabled = pulse1VolumeEnabled;
        state.pulse2VolumeEnabled = pulse2VolumeEnabled;
        state.pulse1TriggerId = eventState.pulse1TriggerId_;
        state.pulse2TriggerId = eventState.pulse2TriggerId_;

        state.noiseNote = noiseNote;
        state.noiseTriggerId = eventState.noiseTriggerId_;
        state.noiseDutyCycle = noiseDutyCycle;
        state.noiseVolume = noiseVolume;
        state.noiseVolumeEnabled = noiseVolumeEnabled;
        state.noisePitchEnvelopeOffset =
            noisePitchEnvelopeOffset;

        state.triangleNote = triangleNote;
        state.triangleTriggerId = eventState.triangleTriggerId_;
        state.triangleNoteLength = triangleNoteLength;

        state.pulse1TimerOffset = pulse1TimerOffset;
        state.pulse2TimerOffset = pulse2TimerOffset;
        state.triangleTimerOffset = triangleTimerOffset;

        return state;
}
} // namespace PlaybackDetail