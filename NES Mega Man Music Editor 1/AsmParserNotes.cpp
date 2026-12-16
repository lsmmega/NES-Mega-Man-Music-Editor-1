#include "AsmParserInternal.h"
#include "SafeInteger.h"
#include "AsmLabelUtils.h"
#include <sstream>
#include <regex>
#include <limits>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <unordered_map>
// Parse pulse_1, pulse_2, triangle, and noise as independent timelines. music_end
// terminates the current channel until another channel label is encountered.
bool parseAsmNotes(const std::string& content,
    std::vector<PianoRollNote>& notes)
{
    notes.clear();
    g_parseAsmErrorMessage.clear();
    const std::regex notePattern(
        R"(\bnote\s+([A-G])(_|b)([0-7])\s*,\s*(\d+))");
    const std::regex restPattern(
        R"(\brest\s+(\d+))", std::regex_constants::icase);
    const std::regex tempoPattern(
        R"(^\s*tempo\s+(\d+)\b)", std::regex_constants::icase);
    const std::regex commandMarkerPattern(
        R"(^\s*(pitch_envelope|duty_cycle|noise_duty_cycle|volume|triangle_note_length|base_note|volume_envelope|modulator|number_of_note_tied)\s+([^\s,;]+))",
        std::regex_constants::icase);
    const std::regex dottedNoteSetPattern(
        R"(^\s*dotted_note_set\b)", std::regex_constants::icase);
    const std::regex tripletNoteSetPattern(
        R"(^\s*triplet_note_set\b)", std::regex_constants::icase);
    const std::regex channelLabelPattern(
        R"(^\s*(?:[A-Za-z_][A-Za-z0-9_]*_)?(pulse_[12]|triangle|noise)\s*:)", std::regex_constants::icase);
    // After pointer-table normalization, only canonical channel labels
    // identify channel sections. Keep the legacy fallback for ASM files
    // without a pointer table.
    const std::regex normalizedChannelLabelPattern(
        R"(^\s*(pulse_[12]|triangle|noise)\s*:)",
        std::regex_constants::icase);
    const std::regex musicEndPattern(
        R"(^\s*music_end\b)", std::regex_constants::icase);
    const std::regex loopPointPattern(
        R"(^\s*;\s*__EDITOR_LOOP_POINT__\s+([@]?[A-Za-z_][A-Za-z0-9_@.]*)\b)",
        std::regex_constants::icase);

    std::string expandedSource;
    std::vector<std::size_t> expandedSourceLines;

    if (!expandCheapLocalLoops(
        content,
        expandedSource,
        g_parseAsmErrorMessage,
        &expandedSourceLines))
    {
        return false;
    }
    // Resolve the Modulator table once, outside the note-event parsing loop.
    std::vector<std::string> modulatorSets;
    const bool hasModulatorTable =
        parseModulatorSetTable(content, modulatorSets);

    // Parse the pointer table once and use the same channel state
    // when normalizing labels and generating Piano Roll notes.
    const MusicTestChannelInfo channelInfo =
        parseMusicHeaderChannelTable(expandedSource);
    // Preserve the original ASM line mapping produced by loop expansion.
    // normalizeChannelLabels() transforms this mapping alongside its text.
    std::vector<std::size_t> normalizedSourceLines =
        expandedSourceLines;

    const std::string normalizedContent =
        normalizeChannelLabels(
            expandedSource,
            &normalizedSourceLines
        );
    const std::regex& activeChannelLabelPattern =
        channelInfo.hasTable
        ? normalizedChannelLabelPattern
        : channelLabelPattern;
    const bool hasPulseLabels = std::regex_search(normalizedContent, activeChannelLabelPattern);
    int activeChannel = (channelInfo.hasTable || hasPulseLabels) ? 0 : 1;
    int timelinePixels[5] = { 0, 0, 0, 0, 0 };

    // Prevent cumulative channel timelines from overflowing int.
    const auto advanceTimeline =
        [&timelinePixels](int channel, int duration) -> bool
        {
            if (channel < 1 || channel > 4 || duration < 0 ||
                timelinePixels[channel] >
                    (std::numeric_limits<int>::max)() - duration)
            {
                return false;
            }

            timelinePixels[channel] += duration;
            return true;
        };

    // Timeline and event durations are stored in pixels so triplets can be exact.
    // Duration modifiers apply to exactly the next rest/note/noise_note event.
    bool dottedNextEvent = false;
    bool tripletNextEvent = false;
    bool pendingTempoMarker = false;
    int pendingTempoValue = 0;
    struct PendingCommandMarker
    {
        std::string name;
        std::string value;
        std::string resolvedModulatorSet;
        ModulatorSet modulatorSet;
        bool hasResolvedModulatorSet = false;
    };
    std::vector<PendingCommandMarker> pendingCommandMarkers;
    // Relative pitch state is independent for each channel.
    int currentBaseNoteKey = 0;
    bool hasCurrentBaseNote = false;

    // A note's relative offset is calculated only on its first execution.
    // Expanded loop copies share the same original source line.
    std::unordered_map<std::size_t, int> relativeNoteOffsets;

    // Pending and active music commands belong to the current channel.
    // They must not leak into another channel.
    const auto resetChannelState =
        [&dottedNextEvent,
         &tripletNextEvent,
         &pendingTempoMarker,
         &pendingTempoValue,
         &pendingCommandMarkers,
         &currentBaseNoteKey,
         &hasCurrentBaseNote,
         &relativeNoteOffsets]()
        {
            dottedNextEvent = false;
            tripletNextEvent = false;
            pendingTempoMarker = false;
            pendingTempoValue = 0;
            pendingCommandMarkers.clear();
            currentBaseNoteKey = 0;
            hasCurrentBaseNote = false;
            relativeNoteOffsets.clear();
        };
    const auto emitCommandMarkers =
        [&pendingCommandMarkers, &notes](int key, int startBeat, int channel)
        {
            const std::size_t anchorSourceNoteIndex =
                notes.size() + pendingCommandMarkers.size();
            for (const auto& command : pendingCommandMarkers)
            {
                PianoRollNote marker{};
                marker.key = key;
                marker.startBeat = startBeat;
                marker.duration = 0;
                marker.isRest = false;
                marker.channel = channel;
                marker.isCommandMarker = true;
                marker.sourceNoteIndex = anchorSourceNoteIndex;
                marker.commandName = command.name;
                marker.commandValue = command.value;
                marker.resolvedModulatorSet = command.resolvedModulatorSet;
                marker.modulatorSet = command.modulatorSet;
                marker.hasResolvedModulatorSet =
                    command.hasResolvedModulatorSet;
                notes.push_back(marker);
            }

            // Command markers belong only to the next actual note event.
            // Do not repeat them on subsequent notes.
            pendingCommandMarkers.clear();
        };
    // Loop Point 处如果仍有尚未绑定到下一颗音符的
    // pitch_envelope 命令，将其保留为独立时间轴事件。
    const auto emitPendingPitchEnvelopeMarker =
        [&pendingCommandMarkers, &notes](
            int startBeat,
            int channel)
        {
            const auto commandIt =
                std::find_if(
                    pendingCommandMarkers.begin(),
                    pendingCommandMarkers.end(),
                    [](const PendingCommandMarker& command)
                    {
                        return command.name == "pitch_envelope";
                    });

            if (commandIt == pendingCommandMarkers.end())
                return;

            // 沿用最近一颗有效音符作为 Marker 的显示锚点。
            std::size_t anchorSourceNoteIndex = notes.size();
            int anchorKey = -1;
            bool hasAnchor = false;

            for (std::size_t i = notes.size(); i > 0; --i)
            {
                const auto& anchor = notes[i - 1];

                if (anchor.channel != channel ||
                    anchor.isRest ||
                    anchor.isTempoMarker ||
                    anchor.isCommandMarker ||
                    anchor.isLoopPoint ||
                    anchor.duration <= 0 ||
                    anchor.key < 0)
                {
                    continue;
                }

                anchorSourceNoteIndex = i - 1;
                anchorKey = anchor.key;
                hasAnchor = true;
                break;
            }

            // 没有可用音符时保留 Pending 命令，
            // 让后续实际音符仍有机会接收它。
            if (!hasAnchor)
                return;

            PianoRollNote marker{};
            marker.key = anchorKey;
            marker.startBeat = startBeat;
            marker.duration = 0;
            marker.isRest = false;
            marker.channel = channel;
            marker.isCommandMarker = true;
            marker.sourceNoteIndex = anchorSourceNoteIndex;
            marker.commandName = commandIt->name;
            marker.commandValue = commandIt->value;
            marker.resolvedModulatorSet =
                commandIt->resolvedModulatorSet;
            marker.modulatorSet = commandIt->modulatorSet;
            marker.hasResolvedModulatorSet =
                commandIt->hasResolvedModulatorSet;

            notes.push_back(marker);
            pendingCommandMarkers.erase(commandIt);
        };

    const auto applyDurationModifiers = [&dottedNextEvent, &tripletNextEvent](int duration) {
        if (dottedNextEvent) {
            dottedNextEvent = false;
            // A dotted event lasts its base duration plus half of that duration.
            duration += duration / 2;
        }
        if (tripletNextEvent) {
            tripletNextEvent = false;
            // Triplet duration is two-thirds of the pixel duration.
            duration = (duration / 3) * 2 +
                ((duration % 3) * 2) / 3;
        }
        return duration;
        };

    std::istringstream input(normalizedContent);
    std::string line;
    std::size_t normalizedLineIndex = 0;

    while (std::getline(input, line))
    {
        const std::size_t sourceLine =
            normalizedLineIndex < normalizedSourceLines.size()
            ? normalizedSourceLines[normalizedLineIndex]
            : 0;

        ++normalizedLineIndex;

        std::smatch match;

        // A loop 0 directive is shown at the current timeline position without expanding the song.
        if (activeChannel > 0 && std::regex_search(line, match, loopPointPattern))
        {
            emitPendingPitchEnvelopeMarker(
                timelinePixels[activeChannel],
                activeChannel);

            PianoRollNote marker;
            marker.key = -1;
            marker.startBeat = timelinePixels[activeChannel];
            marker.duration = 0;
            marker.isRest = false;
            marker.channel = activeChannel;
            marker.isLoopPoint = true;
            notes.push_back(marker);

            continue;
        }

        // Channel labels start a new, independent timeline.
        if (std::regex_search(line, match, activeChannelLabelPattern))
        {
            // 当前声道结束前，保留尚未绑定下一颗音符的
            // pitch_envelope Marker。
            if (activeChannel > 0)
            {
                emitPendingPitchEnvelopeMarker(
                    timelinePixels[activeChannel],
                    activeChannel);
            }

            std::string label = match[1].str();
            std::transform(label.begin(), label.end(), label.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            int detectedChannel = 0;

            if (label == "pulse_1")
                detectedChannel = 1;
            else if (label == "pulse_2")
                detectedChannel = 2;
            else if (label == "triangle")
                detectedChannel = 3;
            else
                detectedChannel = 4; // noise
            resetChannelState();
            // Never parse events from an unused pointer-table channel.
            if (channelInfo.hasTable &&
                !channelInfo.channelEnabled[detectedChannel])
            {
                activeChannel = 0;
                continue;
            }

            activeChannel = detectedChannel;
            timelinePixels[activeChannel] = 0;
            continue;
        }

        if (std::regex_search(line, musicEndPattern))
        {
            // End only the current channel; do not consume later lines as its data.
            emitPendingPitchEnvelopeMarker(
                timelinePixels[activeChannel],
                activeChannel);

            activeChannel = 0;
            resetChannelState();
            continue;
        }

        // Ignore the music_test pointer table and all code outside channel labels.
        if (activeChannel == 0)
            continue;

        // Store the numeric tempo value and attach it to the next event marker.
        std::smatch tempoMatch;
        if (std::regex_search(line, tempoMatch, tempoPattern)) {
            if (!parseSafeInteger(
                tempoMatch[1].str(),
                0,
                (std::numeric_limits<int>::max)(),
                pendingTempoValue))
            {
                g_parseAsmErrorMessage =
                    "Invalid Tempo value; expected a non-negative 32-bit integer.";
                notes.clear();
                return false;
            }
            pendingTempoMarker = true;
            continue;
        }

        // Read display-only command markers and attach them to the next note.
        std::smatch commandMatch;
        if (std::regex_search(line, commandMatch, commandMarkerPattern))
        {
            std::string commandName = commandMatch[1].str();
            std::transform(commandName.begin(), commandName.end(), commandName.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

            std::string commandValue = commandMatch[2].str();
            // base_note changes the reference pitch immediately.
            // Keep its command marker for Piano Roll display as before.
            if (commandName == "base_note")
            {
                static const std::regex baseNoteValuePattern(
                    R"(^([A-G])(_|b)([0-7])$)");

                std::smatch baseMatch;

                if (!std::regex_match(
                    commandValue, baseMatch, baseNoteValuePattern))
                {
                    g_parseAsmErrorMessage =
                        "Invalid base_note value '" + commandValue + "'.";
                    notes.clear();
                    return false;
                }

                const char letter = static_cast<char>(
                    std::toupper(
                        static_cast<unsigned char>(baseMatch[1].str()[0])));

                int pitch = 0;
                switch (letter)
                {
                case 'C': pitch = 0; break;
                case 'D': pitch = 2; break;
                case 'E': pitch = 4; break;
                case 'F': pitch = 5; break;
                case 'G': pitch = 7; break;
                case 'A': pitch = 9; break;
                case 'B': pitch = 11; break;
                default:
                    g_parseAsmErrorMessage = "Invalid base_note pitch.";
                    notes.clear();
                    return false;
                }

                if (baseMatch[2].str() == "b")
                    --pitch;

                const int octave = std::stoi(baseMatch[3].str());
                currentBaseNoteKey = octave * 12 + pitch;

                if (pitch < 0)
                    currentBaseNoteKey = octave * 12 - 1;
                else if (pitch > 11)
                    currentBaseNoteKey = octave * 12 + 12;

                hasCurrentBaseNote = true;
            }

            // volume_envelope 需要保留完整参数：
            // volume_decay, 2, 32
            if (commandName == "volume_envelope")
            {
                const size_t valueStart =
                    static_cast<size_t>(commandMatch.position(2));

                commandValue = line.substr(valueStart);

                // 移除 ASM 行内注释。
                const size_t commentPosition = commandValue.find(';');
                if (commentPosition != std::string::npos)
                    commandValue.erase(commentPosition);

                // 去除首尾空白。
                const size_t first = commandValue.find_first_not_of(" \t\r\n");
                if (first == std::string::npos)
                    commandValue.clear();
                else
                {
                    const size_t last = commandValue.find_last_not_of(" \t\r\n");
                    commandValue = commandValue.substr(first, last - first + 1);
                }
            }

            std::string resolvedModulatorSet;

            ModulatorSet resolvedModulatorSetData;
            bool hasResolvedModulatorSet = false;

            // Modulator indices are zero-based.
            // All four channels, including Noise, resolve the same Modulator table.
            if (commandName == "modulator")
            {
                int modulatorIndex = -1;

                if (!parseSafeInteger(
                    commandValue,
                    0,
                    (std::numeric_limits<int>::max)(),
                    modulatorIndex))
                {
                    g_parseAsmErrorMessage =
                        "Invalid modulator index; expected a non-negative integer.";
                    notes.clear();
                    return false;
                }

                if (!hasModulatorTable)
                {
                    g_parseAsmErrorMessage =
                        "Unable to resolve modulator index: "
                        "music_header has no valid fifth .WORD Modulator label.";
                    notes.clear();
                    return false;
                }

                if (static_cast<std::size_t>(modulatorIndex) >= modulatorSets.size())
                {
                    g_parseAsmErrorMessage =
                        "Modulator index " + std::to_string(modulatorIndex) +
                        " is out of range. Available modulator_set entries: " +
                        std::to_string(modulatorSets.size()) + ".";
                    notes.clear();
                    return false;
                }

                resolvedModulatorSet =
                    modulatorSets[static_cast<std::size_t>(modulatorIndex)];

                std::string modulatorSetError;

                if (!parseModulatorSetInstruction(
                    resolvedModulatorSet,
                    resolvedModulatorSetData,
                    modulatorSetError))
                {
                    g_parseAsmErrorMessage =
                        "Invalid modulator_set for index " +
                        std::to_string(modulatorIndex) +
                        ": " + modulatorSetError;

                    notes.clear();
                    return false;
                }

                hasResolvedModulatorSet = true;
            }

            PendingCommandMarker newCommand{
                commandName,
                commandValue,
                resolvedModulatorSet,
                resolvedModulatorSetData,
                hasResolvedModulatorSet
            };

            const auto existingCommand =
                std::find_if(
                    pendingCommandMarkers.begin(),
                    pendingCommandMarkers.end(),
                    [&commandName](const PendingCommandMarker& command)
                    {
                        return command.name == commandName;
                    });

            if (existingCommand != pendingCommandMarkers.end())
            {
                *existingCommand = std::move(newCommand);
            }
            else
            {
                pendingCommandMarkers.push_back(std::move(newCommand));
            }
            continue;
        }
        // Arm one-shot duration modifiers. They remain pending across labels/comments
        // and apply only when the next rest, note, or noise_note is encountered.
        if (std::regex_search(line, dottedNoteSetPattern)) {
            if (tripletNextEvent)
            {
                g_parseAsmErrorMessage =
                    "Invalid note duration: dotted_note_set and triplet_note_set cannot coexist.";
                notes.clear();
                return false;
            }


            dottedNextEvent = true;
            continue;
        }
        if (std::regex_search(line, tripletNoteSetPattern)) {
            if (dottedNextEvent)
            {
                g_parseAsmErrorMessage =
                    "Invalid note duration: dotted_note_set and triplet_note_set cannot coexist.";
                notes.clear();
                return false;
            }


            tripletNextEvent = true;
            continue;
        }

        // NES noise channel: noise_note <index 0..15>, <duration>.
        // Index 0 maps to Ab6 and index 15 maps to B7, chromatically.
        static const std::regex noiseNotePattern(
            R"(\bnoise_note\s+(\d+)\s*,\s*(\d+))",
            std::regex_constants::icase);
        std::smatch noiseMatch;
        if (activeChannel == 4 && std::regex_search(line, noiseMatch, noiseNotePattern))
        {
            // A noise event interrupts a pitched-note tie sequence.
            int noiseIndex = 0;
            int baseDuration = 0;

            if (!parseSafeInteger(
                noiseMatch[1].str(), 0, 15, noiseIndex) ||
                !parseSafeInteger(
                    noiseMatch[2].str(),
                    0,
                    (std::numeric_limits<int>::max)() / 9,
                    baseDuration))
            {
                g_parseAsmErrorMessage =
                    "Invalid noise_note parameters; expected index 0-15 and a safe positive duration.";
                notes.clear();
                return false;
            }

            const int duration = applyDurationModifiers(baseDuration * 6);
            if (noiseIndex >= 0 && noiseIndex <= 15 && baseDuration > 0)
            {
                PianoRollNote noiseNote{};
                noiseNote.key = (6 * 12) + 8 + noiseIndex; // Ab6 .. B7
                noiseNote.startBeat = timelinePixels[activeChannel];
                noiseNote.duration = duration;
                noiseNote.isRest = false;
                noiseNote.channel = activeChannel;
                noiseNote.sourceNoteIndex = notes.size();
                noiseNote.sourceLine = sourceLine;
                if (pendingTempoMarker)
                {
                    PianoRollNote tempoMarker{};
                    tempoMarker.key = noiseNote.key;
                    tempoMarker.startBeat = noiseNote.startBeat;
                    tempoMarker.duration = 0;
                    tempoMarker.isRest = false;
                    tempoMarker.channel = activeChannel;
                    tempoMarker.isTempoMarker = true;
                    tempoMarker.tempoValue = pendingTempoValue;
                    notes.push_back(tempoMarker);
                    pendingTempoMarker = false;
                    pendingTempoValue = 0;
                }
                emitCommandMarkers(noiseNote.key, noiseNote.startBeat, activeChannel);
                notes.push_back(noiseNote);

                if (!advanceTimeline(activeChannel, duration))
                {
                    g_parseAsmErrorMessage =
                        "Channel timeline exceeds the supported integer range.";
                    notes.clear();
                    return false;
                }
            }
            continue;
        }

        std::smatch restMatch;
        if (std::regex_search(line, restMatch, restPattern))
        {
            // Rests can participate in number_of_note_tied groups.
            int baseDuration = 0;

            if (!parseSafeInteger(
                restMatch[1].str(),
                0,
                (std::numeric_limits<int>::max)() / 9,
                baseDuration))
            {
                g_parseAsmErrorMessage =
                    "Invalid rest duration; value is outside the supported integer range.";
                notes.clear();
                return false;
            }

            const int duration = applyDurationModifiers(baseDuration * 6);
            if (baseDuration > 0)
            {
                PianoRollNote restEvent{};
                restEvent.key = -1;
                restEvent.startBeat = timelinePixels[activeChannel];
                restEvent.duration = duration;
                restEvent.isRest = true;
                restEvent.channel = activeChannel;
                restEvent.sourceNoteIndex = notes.size();
                restEvent.sourceLine = sourceLine;
                notes.push_back(restEvent);

                if (!advanceTimeline(activeChannel, duration))
                {
                    g_parseAsmErrorMessage =
                        "Channel timeline exceeds the supported integer range.";
                    notes.clear();
                    return false;
                }
            }
            continue;
        }

        if (!std::regex_search(line, match, notePattern))
            continue;

        char letter = static_cast<char>(
            std::toupper(static_cast<unsigned char>(match[1].str()[0])));
        int pitch = 0;
        switch (letter)
        {
        case 'C': pitch = 0; break;
        case 'D': pitch = 2; break;
        case 'E': pitch = 4; break;
        case 'F': pitch = 5; break;
        case 'G': pitch = 7; break;
        case 'A': pitch = 9; break;
        case 'B': pitch = 11; break;
        default: continue;
        }

        std::string accidental = match[2].str();
        std::transform(accidental.begin(), accidental.end(), accidental.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (accidental == "#") ++pitch;
        else if (accidental == "b") --pitch;

        int octave = 0;
        int baseDuration = 0;

        if (!parseSafeInteger(match[3].str(), 0, 7, octave) ||
            !parseSafeInteger(
                match[4].str(),
                0,
                (std::numeric_limits<int>::max)() / 9,
                baseDuration))
        {
            g_parseAsmErrorMessage =
                "Invalid note octave or duration; value is outside the supported range.";
            notes.clear();
            return false;
        }

        const int duration = applyDurationModifiers(baseDuration * 6);
        int key = octave * 12 + pitch;
        if (pitch < 0) key = octave * 12 - 1;
        if (pitch > 11) key = octave * 12 + 12;
        // Resolve relative pitch.
        //
        // The first execution calculates and caches the offset using
        // the current base_note.
        //
        // Subsequent executions of the same source line reuse that
        // offset, but apply it to the latest base_note.
        if (hasCurrentBaseNote && sourceLine != 0)
        {
            auto offsetIt = relativeNoteOffsets.find(sourceLine);

            if (offsetIt == relativeNoteOffsets.end())
            {
                const int offset = key - currentBaseNoteKey;

                offsetIt = relativeNoteOffsets.emplace(
                    sourceLine, offset).first;
            }

            key = currentBaseNoteKey + offsetIt->second;
        }

        if (key >= 0 && key < PianoRoll::NUM_KEYS && baseDuration > 0)
        {
            const int noteStart = timelinePixels[activeChannel];
            if (pendingTempoMarker)
            {
                PianoRollNote tempoMarker{};
                tempoMarker.key = key;
                tempoMarker.startBeat = noteStart;
                tempoMarker.duration = 0;
                tempoMarker.isRest = false;
                tempoMarker.channel = activeChannel;
                tempoMarker.isTempoMarker = true;
                tempoMarker.tempoValue = pendingTempoValue;
                notes.push_back(tempoMarker);
                pendingTempoMarker = false;
                pendingTempoValue = 0;
            }

            emitCommandMarkers(key, noteStart, activeChannel);

            PianoRollNote parsedNote{};
            parsedNote.key = key;
            parsedNote.startBeat = noteStart;
            parsedNote.duration = duration;
            parsedNote.isRest = false;
            parsedNote.channel = activeChannel;
            parsedNote.sourceNoteIndex = notes.size();
            parsedNote.sourceLine = sourceLine;

            notes.push_back(parsedNote);

            if (!advanceTimeline(activeChannel, duration))
            {
                g_parseAsmErrorMessage =
                    "Channel timeline exceeds the supported integer range.";
                notes.clear();
                return false;
            }
        }
    }
    // 文件结束时，保留最后一个声道尚未绑定下一颗音符的
    // pitch_envelope Marker。
    if (activeChannel > 0)
    {
        emitPendingPitchEnvelopeMarker(
            timelinePixels[activeChannel],
            activeChannel);
    }

    // Virtual loop preview: repeat each channel's loop-0 body for display only,
    // until the longest channel's actual timeline ends. The ASM/playback source
    // is never modified; generated notes are tagged isVirtual.
    int songEnd = 0;
    for (const auto& note : notes)
    {
        if (!note.isLoopPoint && note.duration > 0 && note.startBeat >= 0)
        {
            const std::int64_t noteEnd =
                static_cast<std::int64_t>(note.startBeat) +
                static_cast<std::int64_t>(note.duration);

            if (noteEnd > (std::numeric_limits<int>::max)())
            {
                g_parseAsmErrorMessage =
                    "Song timeline exceeds the supported integer range.";
                notes.clear();
                return false;
            }

            songEnd = (std::max)(songEnd, static_cast<int>(noteEnd));
        }
    }
    // Virtual loop notes are display-only and have their own resource limit.
    // This is independent of the ASM text expansion limit.
    static const std::size_t kMaxVirtualLoopNotes = 250000;
    std::size_t virtualNoteCount = 0;

    for (int channel = 1; channel <= 4; ++channel)
    {
        std::vector<int> loopMarkers;
        for (const auto& note : notes)
        {
            if (note.channel == channel && note.isLoopPoint)
                loopMarkers.push_back(note.startBeat);
        }
        if (loopMarkers.size() < 2)
            continue;

        const int loopStart = loopMarkers.front();
        const int loopEnd = loopMarkers.back();
        const std::int64_t loopStart64 = loopStart;
        const std::int64_t loopLength64 =
            static_cast<std::int64_t>(loopEnd) - loopStart64;

        if (loopLength64 <= 0 || loopEnd >= songEnd)
            continue;

        std::vector<PianoRollNote> loopBody;
        for (const auto& note : notes)
        {
            const bool isLoopBodyNote =
                note.duration > 0 &&
                note.startBeat >= loopStart &&
                note.startBeat < loopEnd;

            // Loop End 位置的命令也属于本轮循环的末尾状态。
            const bool isLoopBoundaryCommand =
                note.isCommandMarker &&
                note.startBeat >= loopStart &&
                note.startBeat <= loopEnd;

            if (note.channel == channel &&
                !note.isLoopPoint &&
                (isLoopBodyNote || isLoopBoundaryCommand))
            {
                loopBody.push_back(note);
            }
        }
        if (loopBody.empty())
            continue;

        // Count the exact number of virtual notes before allocating them.
        // For each original event, count the repeat offsets that keep its
        // start position strictly before songEnd.
        for (const auto& original : loopBody)
        {
            const std::int64_t remainingTimeline =
                static_cast<std::int64_t>(songEnd) - 1 -
                static_cast<std::int64_t>(original.startBeat);

            if (remainingTimeline < loopLength64)
                continue;

            const std::int64_t repeatCount =
                remainingTimeline / loopLength64;

            const std::size_t remainingBudget =
                kMaxVirtualLoopNotes - virtualNoteCount;

            if (repeatCount >
                static_cast<std::int64_t>(remainingBudget))
            {
                g_parseAsmErrorMessage =
                    "Virtual loop preview exceeds the editor safety limit "
                    "(250000 notes).";
                notes.clear();
                return false;
            }

            virtualNoteCount += static_cast<std::size_t>(repeatCount);
        }

        for (std::int64_t offset = loopLength64;
             loopStart64 + offset < songEnd;
             offset += loopLength64)
        {

            for (const auto& original : loopBody)
            {

                const std::int64_t virtualStart =
                    static_cast<std::int64_t>(original.startBeat) + offset;

                if (virtualStart > songEnd ||
                    (virtualStart == songEnd &&
                     !original.isCommandMarker))
                    continue;

                PianoRollNote virtualNote = original;
                virtualNote.startBeat = static_cast<int>(virtualStart);

                const std::int64_t remainingDuration =
                    static_cast<std::int64_t>(songEnd) - virtualStart;

                virtualNote.duration = static_cast<int>(
                    (std::min)(
                        static_cast<std::int64_t>(virtualNote.duration),
                        remainingDuration));

                virtualNote.isVirtual = true;
                notes.push_back(virtualNote);
            }
        }
    }

    // An empty note list is valid.
    // Newly created ASM files may contain channel labels
    // without any note events.
    return true;
}