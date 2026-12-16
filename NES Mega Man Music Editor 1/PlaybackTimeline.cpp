#include "Playback.h"
#include "PlaybackInternal.h"
#include "SafeInteger.h"
#include "StatusBar.h"
#include "MeasureRuler.h"

#include <FL/Fl.H>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <chrono>
#include <cmath>
#include <iterator>
#include <string>
using PlaybackInternal::PIXELS_PER_BEAT;
using PlaybackInternal::NES_FRAME_RATE;
using PlaybackInternal::TIMER_INTERVAL;
using PlaybackInternal::pixelsPerSecondForTempo;

namespace
{
    bool parseStrictInteger(
        const std::string& text,
        int& value,
        int base = 10)
    {
        std::size_t first = 0;

        // Preserve std::stoi() leading-whitespace behavior.
        while (first < text.size() &&
            std::isspace(
                static_cast<unsigned char>(text[first])))
        {
            ++first;
        }

        if (first == text.size())
            return false;

        const std::string number = text.substr(first);

        if (base == 10)
        {
            return parseSafeInteger(
                number,
                (std::numeric_limits<int>::min)(),
                (std::numeric_limits<int>::max)(),
                value
            );
        }

        if (base != 16)
            return false;

        // Preserve the existing hexadecimal std::stoi() behavior:
        // optional sign and optional 0x prefix.
        std::size_t index = 0;
        bool negative = false;

        if (number[index] == '+' || number[index] == '-')
        {
            negative = number[index] == '-';
            ++index;

            if (index == number.size())
                return false;
        }

        if (index + 2 < number.size() &&
            number[index] == '0' &&
            (number[index + 1] == 'x' ||
                number[index + 1] == 'X'))
        {
            index += 2;
        }

        if (index == number.size())
            return false;

        const unsigned long long limit = negative
            ? static_cast<unsigned long long>(
                -((std::numeric_limits<int>::min)() + 1)
                ) + 1ULL
            : static_cast<unsigned long long>(
                (std::numeric_limits<int>::max)()
                );

        unsigned long long magnitude = 0;

        for (; index < number.size(); ++index)
        {
            const unsigned char ch =
                static_cast<unsigned char>(number[index]);

            unsigned int digit = 0;

            if (ch >= '0' && ch <= '9')
                digit = ch - '0';
            else if (ch >= 'a' && ch <= 'f')
                digit = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F')
                digit = ch - 'A' + 10;
            else
                return false;

            if (digit >= 16 ||
                magnitude > (limit - digit) / 16ULL)
            {
                return false;
            }

            magnitude = magnitude * 16ULL + digit;
        }

        if (negative)
        {
            if (magnitude ==
                static_cast<unsigned long long>(
                    -((std::numeric_limits<int>::min)() + 1)
                    ) + 1ULL)
            {
                value = (std::numeric_limits<int>::min)();
            }
            else
            {
                value = -static_cast<int>(magnitude);
            }
        }
        else
        {
            value = static_cast<int>(magnitude);
        }

        return true;
    }

    // Preserve getCurrentVolume() compatibility:
    // leading and trailing whitespace are accepted,
    // but other trailing characters are rejected.
    bool parseIntegerAllowTrailingWhitespace(
        const std::string& text,
        int& value)
    {
        std::size_t first = 0;

        while (first < text.size() &&
            std::isspace(
                static_cast<unsigned char>(text[first])))
        {
            ++first;
        }

        if (first == text.size())
            return false;

        const std::size_t last =
            text.find_last_not_of(" \t\r\n");

        if (last == std::string::npos || last < first)
            return false;

        const std::string number =
            text.substr(first, last - first + 1);

        return parseSafeInteger(
            number,
            (std::numeric_limits<int>::min)(),
            (std::numeric_limits<int>::max)(),
            value
        );
    }
}
void PlaybackController::setAsmChannelEndMarkersValidated(bool validated)
{
    asmChannelEndMarkersValidated_ = validated;
}

bool PlaybackController::rebuildPlaybackMetadata()
{
    tiePitchMismatchSourceLines_.clear();
    tiePitchMismatchGroupCount_ = 0;
    tiePitchMismatchNoteCount_ = 0;
    metadata_ = PlaybackMetadata{};
    virtualPreviewCompleted_ = false;

    if (!roll_)
    {
        playbackNotesSnapshot_.reset();
        pianoRollNotesSnapshot_.reset();
        playbackDocumentSnapshot_.reset();

        return playbackWorker_.setDocumentSnapshotAndWait(nullptr);
    }
    // GUI 高亮快照保留真实音符和 Parser 生成的虚拟音符。
    // 该快照只供 GUI 显示使用，不参与 Worker 或音频事件计算。
    pianoRollNotesSnapshot_ =
        std::make_shared<const std::vector<PianoRollNote>>(
            roll_->notes()
        );
    int virtualNoteCount = 0;
    int maxVirtualStart = 0;
    int maxVirtualEnd = 0;
    int virtualAtOrAfterLoopEnd = 0;

    for (const auto& note : *pianoRollNotesSnapshot_)
    {
        if (!note.isVirtual ||
            note.isRest ||
            note.isTempoMarker ||
            note.isCommandMarker ||
            note.isLoopPoint ||
            note.duration <= 0)
        {
            continue;
        }

        ++virtualNoteCount;

        maxVirtualStart = (std::max)(
            maxVirtualStart,
            note.startBeat
            );

        maxVirtualEnd = (std::max)(
            maxVirtualEnd,
            note.startBeat + note.duration
            );

        if (note.startBeat >= metadata_.loopEnd)
            ++virtualAtOrAfterLoopEnd;
    }

    // 在 GUI 线程建立完整播放数据快照。
    // Parser 生成的虚拟音符也是实际 ASM 时间轴播放事件。
    std::vector<PianoRollNote> playbackNotes;
    playbackNotes.reserve(roll_->notes().size());

    for (const auto& note : roll_->notes())
    {
        playbackNotes.push_back(note);
    }

    // 后续播放计算只读取不可变快照。
    playbackNotesSnapshot_ =
        std::make_shared<const std::vector<PianoRollNote>>(
            std::move(playbackNotes)
        );

    const auto& notes = *playbackNotesSnapshot_;
    constexpr int BEATS_PER_MEASURE = 4;
    constexpr int MEASURE_WIDTH =
        static_cast<int>(PIXELS_PER_BEAT) * BEATS_PER_MEASURE;

    std::int64_t end = 0;

    // Preserve source order for Tempo markers at the same timeline position:
    // the last marker in the original notes vector remains authoritative.
    for (const auto& note : notes)
    {
        if (note.isTempoMarker &&
            note.tempoValue > 0 &&
            note.startBeat >= 0)
        {
            metadata_.tempos.push_back({
                note.startBeat,
                note.tempoValue
                });
        }

        if (!note.isTempoMarker &&
            !note.isCommandMarker &&
            note.startBeat >= 0 &&
            note.duration > 0)
        {
            const std::int64_t noteEnd =
                static_cast<std::int64_t>(note.startBeat) +
                note.duration;

            end = (std::max)(end, noteEnd);
        }
    }

    std::stable_sort(
        metadata_.tempos.begin(),
        metadata_.tempos.end(),
        [](const TempoPoint& a, const TempoPoint& b)
        {
            return a.position < b.position;
        }
    );

    if (end > 0)
    {
        const std::int64_t roundedEnd =
            ((end + MEASURE_WIDTH - 1) / MEASURE_WIDTH) *
            MEASURE_WIDTH;

        metadata_.playbackEnd = static_cast<int>(
            (std::min)(
                roundedEnd,
                static_cast<std::int64_t>(
                    (std::numeric_limits<int>::max)()
                    )
                )
            );
    }
    else
    {
        metadata_.playbackEnd = 0;
    }

    // Keep the existing channel priority:
    // Pulse 1 > Pulse 2 > Triangle > Noise.
    // Loop start/end and the seek clamp anchor are derived from the same channel.
    for (int channel : {1, 2, 3, 4})
    {
        // GUI 高亮快照保留真实音符和 Parser 生成的虚拟音符。
        // 该快照只供 GUI 显示使用，不参与 Worker 或音频事件计算。
        pianoRollNotesSnapshot_ =
            std::make_shared<const std::vector<PianoRollNote>>(
                roll_->notes()
            );
        int virtualNoteCount = 0;
        int maxVirtualStart = 0;
        int maxVirtualEnd = 0;
        int virtualAtOrAfterLoopEnd = 0;

        for (const auto& note : *pianoRollNotesSnapshot_)
        {
            if (!note.isVirtual ||
                note.isRest ||
                note.isTempoMarker ||
                note.isCommandMarker ||
                note.isLoopPoint ||
                note.duration <= 0)
            {
                continue;
            }

            ++virtualNoteCount;

            maxVirtualStart = (std::max)(
                maxVirtualStart,
                note.startBeat
                );

            maxVirtualEnd = (std::max)(
                maxVirtualEnd,
                note.startBeat + note.duration
                );

            if (note.startBeat >= metadata_.loopEnd)
                ++virtualAtOrAfterLoopEnd;
        }
        int channelStart = 0;
        int channelEnd = 0;
        int channelMarkerCount = 0;
        bool channelHasMarkers = false;

        for (const auto& note : notes)
        {
            if (note.channel != channel ||
                !note.isLoopPoint ||
                note.startBeat < 0)
            {
                continue;
            }

            ++channelMarkerCount;

            if (!channelHasMarkers)
            {
                channelStart = channelEnd = note.startBeat;
                channelHasMarkers = true;
            }
            else
            {
                channelStart = (std::min)(
                    channelStart,
                    note.startBeat
                    );

                channelEnd = (std::max)(
                    channelEnd,
                    note.startBeat
                    );
            }
        }

        if (channelMarkerCount >= 2 &&
            channelEnd > channelStart)
        {
            metadata_.hasLoop = true;
            metadata_.loopStart = channelStart;
            metadata_.loopEnd = channelEnd;
            metadata_.loopEndAnchor = channelEnd;
            metadata_.loopChannel = channel;
            break;
        }
    }

    // A first-pass preview is needed only when parser-generated virtual
    // notes really extend beyond the selected loop end. Ordinary short
    // songs must wrap at loopEnd immediately, not at the rounded measure end.
    if (metadata_.hasLoop)
    {
        for (const auto& note : notes)
        {
            if (!note.isVirtual ||
                note.startBeat < 0 ||
                note.isRest ||
                note.isTempoMarker ||
                note.isCommandMarker ||
                note.isLoopPoint ||
                note.duration <= 0)
            {
                continue;
            }

            const std::int64_t virtualNoteEnd =
                static_cast<std::int64_t>(note.startBeat) +
                static_cast<std::int64_t>(note.duration);

            if (virtualNoteEnd > metadata_.loopEnd)
            {
                metadata_.hasVirtualNotesBeyondLoopEnd = true;
                break;
            }
        }
    }

    // 在 GUI 线程构建不可变音频事件索引。
    // 这里只记录事件位置和 Notes 索引，不改变现有播放计算。
    std::vector<PlaybackDetail::PlaybackAudioEvent> audioEvents;

    for (std::size_t i = 0; i < notes.size(); ++i)
    {
        const auto& note = notes[i];

        if (note.isTempoMarker)
        {
            if (note.tempoValue > 0 && note.startBeat >= 0)
            {
                audioEvents.push_back({
                    note.startBeat,
                    i,
                    PlaybackDetail::PlaybackAudioEventType::TempoChange
                });
            }

            continue;
        }

        if (note.isCommandMarker)
        {
            if (note.startBeat >= 0)
            {
                audioEvents.push_back({
                    note.startBeat,
                    i,
                    PlaybackDetail::PlaybackAudioEventType::CommandChange
                });
            }

            continue;
        }

        if (note.isLoopPoint)
        {
            if (note.startBeat >= 0)
            {
                audioEvents.push_back({
                    note.startBeat,
                    i,
                    PlaybackDetail::PlaybackAudioEventType::LoopPoint
                });
            }

            continue;
        }

        // 只为四个实际播放声道建立音符事件。
        if (note.channel < 1 || note.channel > 4 ||
            note.duration <= 0 ||
            note.key < 0 ||
            note.key >= PianoRoll::NUM_KEYS)
        {
            continue;
        }

        // Rest 也保留边界索引，但后续不能将它解释为
        // 强制关闭其他有效音符的命令。
        audioEvents.push_back({
            note.startBeat,
            i,
            PlaybackDetail::PlaybackAudioEventType::NoteStart
        });

        const std::int64_t noteEnd =
            static_cast<std::int64_t>(note.startBeat) +
            static_cast<std::int64_t>(note.duration);

        audioEvents.push_back({
            noteEnd,
            i,
            PlaybackDetail::PlaybackAudioEventType::NoteEnd
        });
    }

    // 稳定排序：相同时间位置的事件保留原始 Notes 顺序。
    // 这对于同位置的命令 marker 和重叠音符优先级很重要。
    std::stable_sort(
        audioEvents.begin(),
        audioEvents.end(),
        [](const PlaybackDetail::PlaybackAudioEvent& a,
            const PlaybackDetail::PlaybackAudioEvent& b)
        {
            return a.position < b.position;
        }
    );
    // 预解析所有有效音频命令。
    // 只在 GUI 线程处理字符串，音频线程不再解析 commandValue。
    std::vector<PlaybackDetail::PlaybackAudioCommand> audioCommands;
    audioCommands.reserve(notes.size());

    for (std::size_t i = 0; i < notes.size(); ++i)
    {
        const auto& note = notes[i];

        if (!note.isCommandMarker ||
            note.startBeat < 0 ||
            note.channel < 1 ||
            note.channel > 4)
        {
            continue;
        }

        using CommandType =
            PlaybackDetail::PlaybackAudioCommandType;
        using EnvelopeType =
            PlaybackDetail::PlaybackAudioEnvelopeType;

        PlaybackDetail::PlaybackAudioCommand command;
        command.position = note.startBeat;
        command.noteIndex = i;
        command.channel = note.channel;

        bool valid = false;

        if (note.commandName == "duty_cycle" &&
            (note.channel == 1 || note.channel == 2))
        {
            command.type = CommandType::DutyCycle;
            valid = parseStrictInteger(note.commandValue, command.value) &&
                command.value >= 0 && command.value <= 3;
        }
        else if (note.commandName == "noise_duty_cycle" &&
            note.channel == 4)
        {
            command.type = CommandType::NoiseDutyCycle;
            valid = parseStrictInteger(note.commandValue, command.value) &&
                command.value >= 0 && command.value <= 1;
        }
        else if (note.commandName == "triangle_note_length" &&
            note.channel == 3)
        {
            command.type = CommandType::TriangleNoteLength;

            const bool hexadecimal =
                !note.commandValue.empty() &&
                note.commandValue.front() == '$';

            const std::string valueText = hexadecimal
                ? note.commandValue.substr(1)
                : note.commandValue;

            valid = parseStrictInteger(
                valueText,
                command.value,
                hexadecimal ? 16 : 10
            ) &&
                command.value >= 0 &&
                command.value <= 255;
        }
        else if (note.commandName == "volume" &&
            (note.channel == 1 ||
                note.channel == 2 ||
                note.channel == 4))
        {
            command.type = CommandType::Volume;
            valid = parseIntegerAllowTrailingWhitespace(
                note.commandValue,
                command.value
            ) &&
                command.value >= 0 &&
                command.value <= 15;
        }
        else if (note.commandName == "volume_envelope" &&
            (note.channel == 1 ||
                note.channel == 2 ||
                note.channel == 4))
        {
            command.type = CommandType::VolumeEnvelope;

            const std::size_t comma1 =
                note.commandValue.find(',');

            const std::size_t comma2 =
                comma1 == std::string::npos
                ? std::string::npos
                : note.commandValue.find(',', comma1 + 1);

            if (comma1 != std::string::npos &&
                comma2 != std::string::npos &&
                note.commandValue.find(',', comma2 + 1) ==
                    std::string::npos)
            {
                const auto trim = [](const std::string& text)
                {
                    const std::size_t first =
                        text.find_first_not_of(" \t\r\n");

                    if (first == std::string::npos)
                        return std::string();

                    const std::size_t last =
                        text.find_last_not_of(" \t\r\n");

                    return text.substr(first, last - first + 1);
                };

                const std::string envelopeName =
                    trim(note.commandValue.substr(0, comma1));

                const std::string amountText =
                    trim(note.commandValue.substr(
                        comma1 + 1,
                        comma2 - comma1 - 1
                    ));

                const std::string intervalText =
                    trim(note.commandValue.substr(comma2 + 1));

                if (envelopeName == "volume_decay")
                    command.envelopeType = EnvelopeType::Decay;
                else if (envelopeName == "volume_attack")
                    command.envelopeType = EnvelopeType::Attack;

                valid =
                    command.envelopeType != EnvelopeType::None &&
                    parseStrictInteger(amountText, command.amount) &&
                    parseStrictInteger(intervalText, command.interval) &&
                    command.amount >= 0 &&
                    command.amount <= 15 &&
                    command.interval >= 0 &&
                    command.interval <= 127;
            }
        }
        else if (note.commandName == "pitch_envelope")
        {
            command.type = CommandType::PitchEnvelope;

            if (note.commandValue.size() == 3 &&
                note.commandValue.front() == '$')
            {
                int unsignedValue = 0;

                valid = parseStrictInteger(
                    note.commandValue.substr(1),
                    unsignedValue,
                    16
                ) &&
                    unsignedValue >= 0 &&
                    unsignedValue <= 0xFF;

                if (valid)
                {
                    command.value = unsignedValue >= 0x80
                        ? unsignedValue - 0x100
                        : unsignedValue;
                }
            }
        }
        else if (note.commandName == "modulator" &&
            note.hasResolvedModulatorSet)
        {
            command.type = CommandType::Modulator;
            command.modulatorSet = note.modulatorSet;
            valid = true;
        }
        else if (note.commandName == "number_of_note_tied")
        {
            command.type = CommandType::NumberOfNoteTied;
            valid = parseStrictInteger(
                note.commandValue,
                command.value
            ) && command.value >= 1 &&
                command.value <= 8;
        }

        if (valid)
            audioCommands.push_back(std::move(command));
    }
    // 音频命令按时间位置排序。
    // 相同位置保留原始 Notes 顺序。
    std::stable_sort(
        audioCommands.begin(),
        audioCommands.end(),
        [](const PlaybackDetail::PlaybackAudioCommand& a,
            const PlaybackDetail::PlaybackAudioCommand& b)
        {
            return a.position < b.position;
        }
    );

    // 建立与 Notes 索引对应的 Tie Group ID。
    // number_of_note_tied 是可消费的音符计数：
    // - 新命令到来时，若前一组仍有未消费音符，
    //   则将当前组剩余成员数重设为新命令的 value；
    // - 若前一组已经消费完毕，则由新命令建立新组。
    // 每个声道独立维护状态，并按照实际时间顺序处理事件。
    // 相同 startBeat 的事件保留 Notes 原始相对顺序。
    // Tie Group ID 仍然写入原始 Notes 对应的索引。
    // 每个声道独立维护状态，并严格按 Notes 原始顺序处理，
    // 使同一位置的 marker / note 顺序也保持确定。
    std::vector<std::uint64_t> tieGroupIds(notes.size(), 0);

    const auto isTieEligibleEvent = [](const PianoRollNote& note, int channel)
    {
        return note.channel == channel &&
            !note.isTempoMarker &&
            !note.isCommandMarker &&
            !note.isLoopPoint &&
            note.duration > 0 &&
            (note.isRest ||
                (note.key >= 0 &&
                    note.key < PianoRoll::NUM_KEYS));
    };

    struct TieGroupBuildState
    {
        std::size_t remainingNotes = 0;
        std::uint64_t groupId = 0;
    };

    // Channels are numbered 1 through 4.
    TieGroupBuildState tieBuildStates[5];

    std::vector<std::size_t> tieEventOrder;
    tieEventOrder.reserve(notes.size());

    for (std::size_t i = 0; i < notes.size(); ++i)
        tieEventOrder.push_back(i);

    std::stable_sort(
        tieEventOrder.begin(),
        tieEventOrder.end(),
        [&notes](std::size_t left, std::size_t right)
        {
            return notes[left].startBeat < notes[right].startBeat;
        }
    );

    for (const std::size_t i : tieEventOrder)
    {
        const auto& note = notes[i];
        const int channel = note.channel;

        if (channel < 1 || channel > 4)
            continue;

        auto& state = tieBuildStates[channel];

        if (note.isCommandMarker &&
            note.commandName == "number_of_note_tied")
        {
            int value = 0;
            if (parseStrictInteger(note.commandValue, value) &&
                value >= 1 && value <= 8)
            {
                if (state.remainingNotes > 0)
                {
                    // Keep the existing Tie Group ID, but reset
                    // its remaining member count.
                    state.remainingNotes =
                        static_cast<std::size_t>(value);
                }
                else
                {
                    state.remainingNotes =
                        static_cast<std::size_t>(value);
                    state.groupId =
                        static_cast<std::uint64_t>(i) + 1;
                }
            }

            continue;
        }

        if (state.remainingNotes > 0 &&
            isTieEligibleEvent(note, channel))
        {
            tieGroupIds[i] = state.groupId;
            --state.remainingNotes;

            if (state.remainingNotes == 0)
                state.groupId = 0;
        }
    }
    // 建立 Tie Group 的标准显示音高。
    // 每组第一个实际音符的原始音高作为整组显示音高。
    // Rest 不提供标准音高，但仍参与音高差异统计。
    // 不修改 notes 中的原始 key。
    std::vector<int> standardPitchByGroup(notes.size() + 1, -1);
    std::vector<int> tieDisplayKeys(notes.size(), -1);
    std::vector<bool> tiePitchMismatches(notes.size(), false);

    // Each mismatching Tie Group is counted only once.
    std::vector<bool> mismatchGroupCounted(notes.size() + 1, false);
    // 第一阶段：确定每个 Tie Group 的标准音高。
    for (std::size_t i = 0; i < notes.size(); ++i)
    {
        const std::uint64_t groupId = tieGroupIds[i];

        if (groupId == 0 ||
    groupId >= standardPitchByGroup.size() ||
    notes[i].isRest)
        {
            continue;
        }

        if (!notes[i].isRest &&
            notes[i].key >= 0 &&
            notes[i].key < PianoRoll::NUM_KEYS &&
            standardPitchByGroup[groupId] < 0)
        {
            standardPitchByGroup[groupId] = notes[i].key;
        }
    }

    // 第二阶段：所有 Tie Group 成员参与差异统计和显示音高映射。
    for (std::size_t i = 0; i < notes.size(); ++i)
    {
        const std::uint64_t groupId = tieGroupIds[i];

        if (groupId == 0 ||
            groupId >= standardPitchByGroup.size())
        {
            continue;
        }

        const int standardPitch = standardPitchByGroup[groupId];
        // 没有实际音符的组无法确定标准音高。
        if (standardPitch < 0 ||
            standardPitch >= PianoRoll::NUM_KEYS)
        {
            continue;
        }

        // Collect original ASM lines for actual pitch mismatches.
        // Do this before checking sourceNoteIndex because source-line
        // reporting does not depend on Piano Roll display indexing.
        if (notes[i].key != standardPitch)
        {
            // Count every mismatching note.
            ++tiePitchMismatchNoteCount_;

            // Count each mismatching Tie Group only once.
            if (!mismatchGroupCounted[groupId])
            {
                mismatchGroupCounted[groupId] = true;
                ++tiePitchMismatchGroupCount_;
            }

            // Collect original ASM source lines when available.
            if (notes[i].sourceLine > 0)
            {
                tiePitchMismatchSourceLines_.push_back(
                    notes[i].sourceLine
                );
            }
        }

        const std::size_t sourceIndex = notes[i].sourceNoteIndex;

        if (sourceIndex >= tieDisplayKeys.size())
            continue;

        tieDisplayKeys[sourceIndex] = standardPitch;

        tiePitchMismatches[sourceIndex] =
            notes[i].key != standardPitch;
    }

    // One original ASM line may produce multiple mismatching notes
    // or be copied into multiple normalized channels.
    std::sort(
        tiePitchMismatchSourceLines_.begin(),
        tiePitchMismatchSourceLines_.end()
    );

    tiePitchMismatchSourceLines_.erase(
        std::unique(
            tiePitchMismatchSourceLines_.begin(),
            tiePitchMismatchSourceLines_.end()
        ),
        tiePitchMismatchSourceLines_.end()
    );

    if (roll_)
    {
        roll_->setTiePitchDisplayInfo(
            tieDisplayKeys
        );
    }
    // 根据音符结束时间计算 Notecut 位置。
    // Tie Group 只在整个序列的最终结束位置生成一次 Notecut。
    std::vector<PlaybackDetail::PlaybackNotecutPoint> notecutPositions;
    std::vector<std::uint64_t> processedTieGroupIds;

    constexpr double NOTECUT_FRAME_RATE = 60.0988;
    constexpr double NOTECUT_FRAME_SECONDS =
        1.0 / NOTECUT_FRAME_RATE;

    // 按现有 Tempo Map 计算从位置 0 到指定位置的实际时间。
    const auto elapsedAtPosition =
        [&](double endPosition) -> double
        {
            if (!std::isfinite(endPosition) ||
                endPosition <= 0.0)
            {
                return 0.0;
            }

            double elapsed = 0.0;
            double cursor = 0.0;
            int activeTempo = 0;

            auto tempoIt = std::upper_bound(
                metadata_.tempos.begin(),
                metadata_.tempos.end(),
                0.0,
                [](double position, const TempoPoint& tempo)
                {
                    return position <
                        static_cast<double>(tempo.position);
                }
            );

            if (tempoIt != metadata_.tempos.begin())
                activeTempo = std::prev(tempoIt)->tempo;

            for (; tempoIt != metadata_.tempos.end() &&
                static_cast<double>(tempoIt->position) < endPosition;
                ++tempoIt)
            {
                const double tempoPosition =
                    static_cast<double>(tempoIt->position);

                if (tempoPosition > cursor)
                {
                    const double pixelsPerSecond =
                        PlaybackInternal::pixelsPerSecondForTempo(
                            activeTempo
                        );

                    if (pixelsPerSecond <= 0.0)
                        return std::numeric_limits<double>::quiet_NaN();

                    elapsed +=
                        (tempoPosition - cursor) / pixelsPerSecond;

                    cursor = tempoPosition;
                }

                activeTempo = tempoIt->tempo;
            }

            if (endPosition > cursor)
            {
                const double pixelsPerSecond =
                    PlaybackInternal::pixelsPerSecondForTempo(
                        activeTempo
                    );

                if (pixelsPerSecond <= 0.0)
                    return std::numeric_limits<double>::quiet_NaN();

                elapsed +=
                    (endPosition - cursor) / pixelsPerSecond;
            }

            return elapsed;
        };

    // 将实际时间反算为音乐位置。
    // 二分搜索可以正确处理跨越多个 Tempo Marker 的情况。
    const auto positionAtElapsed =
        [&](double targetSeconds,
            double endPosition) -> double
        {
            if (targetSeconds <= 0.0)
                return 0.0;

            double low = 0.0;
            double high = endPosition;

            for (int i = 0; i < 64; ++i)
            {
                const double middle =
                    low + (high - low) * 0.5;

                const double elapsed =
                    elapsedAtPosition(middle);

                if (!std::isfinite(elapsed))
                    return std::numeric_limits<double>::quiet_NaN();

                if (elapsed < targetSeconds)
                    low = middle;
                else
                    high = middle;
            }

            return low + (high - low) * 0.5;
        };

    for (std::size_t i = 0; i < notes.size(); ++i)
    {
        const auto& note = notes[i];

        if (note.channel < 1 ||
            note.channel > 4 ||
            note.isRest ||
            note.isTempoMarker ||
            note.isCommandMarker ||
            note.isLoopPoint ||
            note.startBeat < 0 ||
            note.duration <= 0 ||
            note.key < 0 ||
            note.key >= PianoRoll::NUM_KEYS)
        {
            continue;
        }

        std::int64_t endPosition =
            static_cast<std::int64_t>(note.startBeat) +
            static_cast<std::int64_t>(note.duration);

        const std::uint64_t tieGroupId =
            i < tieGroupIds.size() ? tieGroupIds[i] : 0;
        // 只有属于 Tie Group 的虚拟末尾音符，
        // 才可能在 Loop 回绕后继续由起点音符承接。
        // 没有 Tie Group 的虚拟音符仍然执行原有 Notecut。
        if (tieGroupId != 0 &&
            note.isVirtual &&
            metadata_.hasLoop &&
            metadata_.hasVirtualNotesBeyondLoopEnd &&
            metadata_.playbackEnd > 0 &&
            endPosition >= metadata_.playbackEnd &&
            note.sourceNoteIndex < notes.size())
        {
            const auto& sourceNote =
                notes[note.sourceNoteIndex];

            const bool continuesFromLoopStart =
                !sourceNote.isVirtual &&
                sourceNote.channel == note.channel &&
                sourceNote.startBeat == metadata_.loopStart &&
                sourceNote.sourceNoteIndex ==
                    note.sourceNoteIndex;

            if (continuesFromLoopStart)
                continue;
        }

        if (tieGroupId != 0)
        {
            // 同一 Tie Group 只生成一个 Notecut。
            if (std::find(
                processedTieGroupIds.begin(),
                processedTieGroupIds.end(),
                tieGroupId
            ) != processedTieGroupIds.end())
            {
                continue;
            }

            processedTieGroupIds.push_back(tieGroupId);

            // 整个 Tie 序列的结束位置取同组音符的最晚结束位置。
            for (std::size_t j = 0; j < notes.size(); ++j)
            {
                if (j >= tieGroupIds.size() ||
                    tieGroupIds[j] != tieGroupId)
                {
                    continue;
                }

                const auto& tiedNote = notes[j];

                const std::int64_t tiedEnd =
                    static_cast<std::int64_t>(tiedNote.startBeat) +
                    static_cast<std::int64_t>(tiedNote.duration);

                endPosition = (std::max)(
                    endPosition,
                    tiedEnd
                    );
            }
        }

        const double endSeconds =
            elapsedAtPosition(static_cast<double>(endPosition));

        if (!std::isfinite(endSeconds))
            continue;

        // 最后一个 NES 帧开始时触发 Notecut。
        const double cutSeconds =
            endSeconds - NOTECUT_FRAME_SECONDS;

        const double cutPosition =
            positionAtElapsed(
                cutSeconds,
                static_cast<double>(endPosition)
            );

        if (!std::isfinite(cutPosition))
            continue;

        // 短于一个 NES 帧的音符从起点开始静音。
        const double clampedCutPosition =
            (std::max)(
                static_cast<double>(note.startBeat),
                cutPosition
                );

        notecutPositions.push_back({
            clampedCutPosition,
            i,
            tieGroupId
            });
    }

    std::sort(
        notecutPositions.begin(),
        notecutPositions.end(),
        [](const PlaybackDetail::PlaybackNotecutPoint& a,
            const PlaybackDetail::PlaybackNotecutPoint& b)
        {
            if (a.position != b.position)
                return a.position < b.position;

            if (a.noteIndex != b.noteIndex)
                return a.noteIndex < b.noteIndex;

            return a.tieGroupId < b.tieGroupId;
        }
    );

    notecutPositions.erase(
        std::unique(
            notecutPositions.begin(),
            notecutPositions.end(),
            [](const PlaybackDetail::PlaybackNotecutPoint& a,
                const PlaybackDetail::PlaybackNotecutPoint& b)
            {
                return a.position == b.position &&
                    a.noteIndex == b.noteIndex &&
                    a.tieGroupId == b.tieGroupId;
            }
        ),
        notecutPositions.end()
    );
    // Tie Group 中的 Rest 也必须成为音频时间轴事件。
    // 普通 Rest 不生成音频事件，避免改变原有休止符行为。
    for (std::size_t i = 0; i < notes.size(); ++i)
    {
        const auto& note = notes[i];

        if (!note.isRest ||
            i >= tieGroupIds.size() ||
            tieGroupIds[i] == 0 ||
            note.channel < 1 ||
            note.channel > 4 ||
            note.startBeat < 0 ||
            note.duration <= 0)
        {
            continue;
        }

        audioEvents.push_back({
            note.startBeat,
            i,
            PlaybackDetail::PlaybackAudioEventType::NoteStart
        });

        const std::int64_t restEnd =
            static_cast<std::int64_t>(note.startBeat) +
            static_cast<std::int64_t>(note.duration);

        audioEvents.push_back({
            restEnd,
            i,
            PlaybackDetail::PlaybackAudioEventType::NoteEnd
        });
    }

    // 新加入的 Rest 事件也必须参与统一时间排序。
    std::stable_sort(
        audioEvents.begin(),
        audioEvents.end(),
        [](const PlaybackDetail::PlaybackAudioEvent& a,
            const PlaybackDetail::PlaybackAudioEvent& b)
        {
            return a.position < b.position;
        }
    );
    auto audioEventsSnapshot =
        std::make_shared<
        const PlaybackDetail::PlaybackAudioEventSnapshot>(
            PlaybackDetail::PlaybackAudioEventSnapshot{
                std::move(audioEvents),
                std::move(tieGroupIds),
                std::move(audioCommands),
                std::move(notecutPositions)
            }
        );

    // Metadata 和 Notes 使用同一份文档快照发布。
    // Worker 不再分别接收两份可能属于不同版本的数据。
    auto metadataSnapshot =
        std::make_shared<const PlaybackDetail::PlaybackMetadata>(
            metadata_
        );

    playbackDocumentSnapshot_ =
        std::make_shared<const PlaybackDetail::PlaybackDocumentSnapshot>(
            PlaybackDetail::PlaybackDocumentSnapshot{
                metadataSnapshot,
                playbackNotesSnapshot_,
                audioEventsSnapshot,
                asmChannelEndMarkersValidated_
            }
        );

    return playbackWorker_.setDocumentSnapshotAndWait(
        playbackDocumentSnapshot_
    );
}

void PlaybackController::seekTo(int timelinePosition)
{
    // Seeking via right-click is disabled during playback.
    if (playing_ || !roll_)
        return;

    // Ask the Worker to calculate the new position and elapsed time.
    // Wait until its Snapshot has been updated.
    if (!playbackWorker_.requestSeekAndWait(timelinePosition))
        return;

    const auto snapshot = playbackWorker_.getSnapshot();

    // Synchronize the Controller's GUI-facing state.
    position_ = snapshot.position;
    elapsedPlaybackSeconds_ = snapshot.elapsedPlaybackSeconds;
    documentLoaded_ = snapshot.documentLoaded;
    paused_ = (snapshot.state ==
        PlaybackDetail::PlaybackWorkerState::Paused);

    const int activeTempo = snapshot.activeTempo;

    const double bpm = activeTempo > 0
        ? 60.0 * NES_FRAME_RATE /
        (4.0 * static_cast<double>(activeTempo))
        : 0.0;

    if (statusBar_)
    {
        statusBar_->setTimestamp(elapsedPlaybackSeconds_);
        statusBar_->setTempo(activeTempo);
        statusBar_->updateBpmFromTempo(activeTempo);
    }

    roll_->setPlayheadPinnedToViewport(false);

    if (playheadOverlay_)
    {
        playheadOverlay_->hide();
        playheadOverlay_->redraw();
    }

    roll_->setPlaybackPosition(static_cast<int>(position_));

    // Keep the scrollbar at its current viewport position.
    // Only refresh the ruler so it remains aligned with the visible Piano Roll.
    if (horizontalBar_ && scroll_)
        horizontalBar_->value(scroll_->xposition());

    if (ruler_)
        ruler_->redraw();

    // Seeking only positions the red playhead.
    // Do not highlight a piano key.
    if (keyboard_)
        keyboard_->setPlaybackNote(-1, 0);
}

void PlaybackController::timerCallback(void* data)
{
    auto* self = static_cast<PlaybackController*>(data);
    if (!self || !self->playing_) return;
    self->tick();
    if (self->playing_) Fl::repeat_timeout(TIMER_INTERVAL, timerCallback, data);
}

void PlaybackController::tick()
{
    if (!roll_)
        return;

    // Read the latest playback state from the Worker.
    // The Controller no longer advances the playback clock.
    const auto snapshot = playbackWorker_.getSnapshot();

    // Synchronize the GUI-facing state before updating any GUI elements.
    position_ = snapshot.position;
    elapsedPlaybackSeconds_ = snapshot.elapsedPlaybackSeconds;
    documentLoaded_ = snapshot.documentLoaded;
    playing_ = (
        snapshot.state == PlaybackDetail::PlaybackWorkerState::Playing ||
        snapshot.state == PlaybackDetail::PlaybackWorkerState::Draining);
    paused_ = (snapshot.state ==
        PlaybackDetail::PlaybackWorkerState::Paused);

    // Detect document replacement or reset.
    // A new generation starts a new loop-count observation baseline.
    bool loopWrappedThisTick = false;
    if (snapshot.generation != lastObservedGeneration_)
    {
        lastObservedGeneration_ = snapshot.generation;
        lastObservedLoopWrapCount_ = snapshot.loopWrapCount;
    }
    else if (snapshot.loopWrapCount != lastObservedLoopWrapCount_)
    {
        // Event identities are reset by the Worker at each loop boundary.
        lastObservedLoopWrapCount_ = snapshot.loopWrapCount;
        loopWrappedThisTick = true;
    }

    // Preserve the original natural-finish behavior.
    // Worker keeps the final position/time until Controller performs Stop.
    if (snapshot.playbackFinished)
    {
        stop();
        return;
    }

    // This timer is intended to refresh the GUI during active playback only.
    // If the Worker is no longer playing for another reason, stop scheduling
    // GUI refreshes rather than advancing any local playback state.
    if (!playing_)
    {
        Fl::remove_timeout(timerCallback, this);
        updatePlayMenuState();
        return;
    }

    // Use the Tempo calculated by the Worker for the final playhead position.
    const int activeTempo = snapshot.activeTempo;

    const double bpm = activeTempo > 0
        ? 60.0 * NES_FRAME_RATE /
        (4.0 * static_cast<double>(activeTempo))
        : 0.0;

    if (statusBar_)
    {
        statusBar_->setTimestamp(elapsedPlaybackSeconds_);
        statusBar_->setTempo(activeTempo);
        statusBar_->updateBpmFromTempo(activeTempo);
    }

    // Keep the original automatic horizontal scrolling behavior.
    if (scroll_)
    {
        const int currentScroll = scroll_->xposition();
        const int viewportWidth = (std::max)(1, scroll_->w());
        const int playheadX = static_cast<int>(position_);
        const int maxScroll =
            (std::max)(0, roll_->w() - viewportWidth);

        const int target =
            (std::max)(0, (std::min)(playheadX, maxScroll));

        if (target != currentScroll)
        {
            scroll_->scroll_to(target, scroll_->yposition());

            if (horizontalBar_)
                horizontalBar_->value(target);

            if (ruler_)
                ruler_->redraw();

        }
    }

    // Fl_Scroll can copy the fixed PlayheadOverlay pixels into its viewport
    // when the playback position jumps back to the loop start. Clean those
    // stale pixels only at an actual loop boundary, not on every scroll tick.
    // This preserves the v8 ghost cleanup while avoiding continuous full-view
    // redraws during ordinary playback. Loop markers remain normal roll content.
    if (loopWrappedThisTick)
    {
        roll_->damage(FL_DAMAGE_ALL);
        roll_->redraw();
        if (scroll_)
        {
            scroll_->damage(FL_DAMAGE_ALL);
            scroll_->redraw();
        }
    }

    roll_->setPlayheadPinnedToViewport(true);

    if (playheadOverlay_)
    {
        playheadOverlay_->show();
        playheadOverlay_->redraw();
    }

    // The viewport-level PlayheadOverlay exclusively owns the red playhead
    // during playback. Keep PianoRoll's timeline position untouched here;
    // pause() will synchronize it when returning to the normal rendering mode.
    // Refresh keyboard highlights from virtual preview notes during
    // the first pass, then use the normal Worker snapshot.
    refreshActiveNote();
}