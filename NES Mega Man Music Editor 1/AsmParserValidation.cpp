#include "AsmParserInternal.h"
#include "SafeInteger.h"
#include "AsmLabelUtils.h"
#include <sstream>
#include <regex>
#include <limits>
#include <array>
#include <algorithm>
#include <cctype>

// Validate that every active audio channel contains a legal end marker.
//
// Supported markers:
//   - loop 0, @cheap_label
//   - loop 0, standard_label defined in the current channel scope
//   - music_end
// Pointer-table mode:
//   Only the first four .WORD entries determine active channel scopes.
//   Ordinary Standard Labels do not terminate a channel scope.
//
// Legacy mode:
//   Preserve the suffix-based channel detection used by validateLoops().
bool validateChannelEndMarkers(
    const std::string& content,
    std::vector<std::string>& errors)
{
    errors.clear();

    static const std::regex standardLabelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.*)$)");

    static const std::regex fallbackChannelLabelPattern(
        R"(^\s*(?:[A-Za-z_][A-Za-z0-9_]*_)?(pulse_[12]|triangle|noise)\s*:\s*(.*)$)",
        std::regex_constants::icase);

    static const std::regex musicEndPattern(
        R"(^\s*music_end\s*$)",
        std::regex_constants::icase);

    // Keep the Loop keyword boundary and Cheap Label syntax compatible
    // with the existing Loop parser. A complete instruction is required.
    static const std::regex loopZeroCheapLabelPattern(
        R"(^\s*loop\b\s+0+\s*,\s*@[A-Za-z_][A-Za-z0-9_]*\s*$)",
        std::regex_constants::icase);
    static const std::regex loopZeroStandardLabelPattern(
        R"(^\s*loop\b\s+0+\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*$)",
        std::regex_constants::icase);
    static const char* channelNames[] = {
        "Pulse 1",
        "Pulse 2",
        "Triangle",
        "Noise"
    };

    const MusicTestChannelInfo channelInfo =
        parseMusicHeaderChannelTable(content);

    std::array<bool, 4> hasEndMarker{};
    std::array<bool, 4> foundLegacyChannel{};
    std::vector<int> activeChannels;
    struct LabelScope
    {
        std::string label;
        std::vector<int> channels;
    };

    struct PendingStandardLoop
    {
        std::string target;
        std::vector<int> channels;
    };

    std::vector<LabelScope> labelScopes;
    std::vector<PendingStandardLoop> pendingStandardLoops;
    std::istringstream input(content);
    std::string line;

    while (std::getline(input, line))
    {
        // Remove comments before inspecting instructions or labels.
        const std::size_t commentPosition = line.find(';');
        if (commentPosition != std::string::npos)
            line.erase(commentPosition);

        std::string instruction = line;
        std::smatch labelMatch;

        if (std::regex_match(line, labelMatch, standardLabelPattern))
        {
            if (channelInfo.hasTable)
            {
                // Only labels referenced by the first four .WORD entries
                // start a new channel scope.
                const std::string labelKey =
                    asmLabelKey(labelMatch[1].str());

                const auto channelIt =
                    channelInfo.channelForLabel.find(labelKey);

                if (channelIt != channelInfo.channelForLabel.end())
                    activeChannels = channelIt->second;
            }
            else
            {
                // Preserve the existing suffix-based fallback when no
                // music_header/music_test pointer table is present.
                std::smatch channelMatch;

                if (std::regex_match(
                    line,
                    channelMatch,
                    fallbackChannelLabelPattern))
                {
                    std::string channelName =
                        channelMatch[1].str();

                    std::transform(
                        channelName.begin(),
                        channelName.end(),
                        channelName.begin(),
                        [](unsigned char ch)
                        {
                            return static_cast<char>(std::tolower(ch));
                        });

                    int channelIndex = -1;

                    if (channelName == "pulse_1")
                        channelIndex = 0;
                    else if (channelName == "pulse_2")
                        channelIndex = 1;
                    else if (channelName == "triangle")
                        channelIndex = 2;
                    else if (channelName == "noise")
                        channelIndex = 3;

                    activeChannels.clear();

                    if (channelIndex >= 0 && channelIndex < 4)
                    {
                        activeChannels.push_back(channelIndex);
                        foundLegacyChannel[channelIndex] = true;
                    }
                }
            }

            // Record the label's current channel scope.
            // Ordinary Standard Labels do not terminate channel scopes.
            if (!activeChannels.empty())
            {
                labelScopes.push_back({
                    asmLabelKey(labelMatch[1].str()),
                    activeChannels
                    });
            }

            // Also inspect an instruction placed on the same line as
            // its Standard Label.
            instruction = labelMatch[2].str();
        }

        if (std::regex_match(instruction, musicEndPattern))
        {
            for (const int channel : activeChannels)
            {
                if (channel >= 0 && channel < 4)
                    hasEndMarker[channel] = true;
            }

            // music_end terminates the current channel scope.
            activeChannels.clear();
            continue;
        }

        if (std::regex_match(
            instruction,
            loopZeroCheapLabelPattern))
        {
            for (const int channel : activeChannels)
            {
                if (channel >= 0 && channel < 4)
                    hasEndMarker[channel] = true;
            }
        }
        std::smatch standardLoopMatch;

        if (std::regex_match(
            instruction,
            standardLoopMatch,
            loopZeroStandardLabelPattern))
        {
            if (!activeChannels.empty())
            {
                pendingStandardLoops.push_back({
                    asmLabelKey(standardLoopMatch[1].str()),
                    activeChannels
                    });
            }
        }
    }
    // Resolve Standard Label loop targets after scanning all labels.
    // A target is valid only when it is defined within the same
    // channel scope as the loop instruction.
    for (const auto& pending : pendingStandardLoops)
    {
        for (const int channel : pending.channels)
        {
            if (channel < 0 || channel >= 4)
                continue;

            for (const auto& label : labelScopes)
            {
                if (label.label != pending.target)
                    continue;

                if (std::find(
                    label.channels.begin(),
                    label.channels.end(),
                    channel) != label.channels.end())
                {
                    hasEndMarker[channel] = true;
                    break;
                }
            }
        }
    }
    for (int channel = 0; channel < 4; ++channel)
    {
        bool shouldValidate = false;

        if (channelInfo.hasTable)
        {
            // channelEnabled uses indices 1-4 for the four audio channels.
            shouldValidate =
                channelInfo.channelEnabled[channel + 1];
        }
        else
        {
            // Do not invent channels in legacy mode. Only validate
            // channels actually identified by the existing suffix rules.
            shouldValidate = foundLegacyChannel[channel];
        }

        if (shouldValidate && !hasEndMarker[channel])
        {
            errors.push_back(
                "Channel " + std::to_string(channel + 1) +
                " (" + channelNames[channel] +
                ") is missing a valid end marker. "
                "Expected: loop 0, @label, loop 0, standard_label "
                "within the current channel, or music_end.");
        }
    }

    return errors.empty();
}

// Validate that duration 2 is only used with an even Tempo.
// Each channel maintains its own Tempo value.
bool validateTempoDurationCompatibility(
    const std::string& content,
    std::vector<std::string>& errors,
    std::vector<std::string>& warnings)
{
    errors.clear();
    warnings.clear();

    static const std::regex tempoPattern(
        R"(^\s*tempo\s+(\d+)\b)",
        std::regex_constants::icase);

    static const std::regex notePattern(
        R"(\bnote\s+[A-G](?:#|b|_)?[0-7]\s*,\s*(\d+))",
        std::regex_constants::icase);

    static const std::regex restPattern(
        R"(\brest\s+(\d+))",
        std::regex_constants::icase);

    static const std::regex noiseNotePattern(
        R"(\bnoise_note\s+(\d+)\s*,\s*(\d+))",
        std::regex_constants::icase);

    static const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase);
    static const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*$)"
    );
    static const char* channelNames[] = {
        "Pulse 1",
        "Pulse 2",
        "Triangle",
        "Noise"
    };

    // --------------------------------------------------
    // 1. Read channel information from the shared channel table parser.
    // --------------------------------------------------

    const MusicTestChannelInfo channelInfo =
        parseMusicHeaderChannelTable(content);

    if (!channelInfo.hasTable)

    {
        errors.push_back(
            "Tempo/Duration validation failed: "
            "Unable to find four channel entries after music_header.");

        return false;
    }

    // --------------------------------------------------
    // 2. Track Tempo independently for each channel.
    // --------------------------------------------------

    std::array<long long, 5> channelTempo{};
    std::array<bool, 5> hasTempo{};

    std::vector<int> activeChannels;
    int lineNumber = 0;

    std::istringstream input(content);
    std::string line;

    while (std::getline(input, line))
    {
        ++lineNumber;

        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        if (std::regex_search(line, musicEndPattern))
        {
            activeChannels.clear();
            continue;
        }

        // Identify channel sections only through labels referenced
        // by the first four .WORD entries.
        std::smatch labelMatch;

        if (std::regex_match(line, labelMatch, labelPattern))
        {
            const std::string label = labelMatch[1].str();
            const auto channelIt =
                channelInfo.channelForLabel.find(label);

            // Only mapped channel labels switch the current scope.
            // Ordinary Standard Labels do not terminate the scope.
            // Exact matching preserves ASM label case sensitivity.
            if (channelIt != channelInfo.channelForLabel.end())
                activeChannels = channelIt->second;

            continue;
        }

        // Ignore code outside the four music channels.
        if (activeChannels.empty())
            continue;

        std::smatch match;

        // Read Tempo.
        if (std::regex_search(line, match, tempoPattern))
        {
            long long tempoValue = 0;
            if (!parseSafeInteger(
                match[1].str(),
                0LL,
                (std::numeric_limits<long long>::max)(),
                tempoValue))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid Tempo value; expected a non-negative integer.");
                return false;
            }

            for (const int channel : activeChannels)
            {
                if (channel < 0 || channel >= 4)
                    continue;

                channelTempo[channel] = tempoValue;
                hasTempo[channel] = true;
            }

            continue;
        }

        int duration = -1;
        bool isDurationEvent = false;

        // Normal note.
        if (std::regex_search(line, match, notePattern))
        {
            if (!parseSafeInteger(
                match[1].str(),
                0,
                (std::numeric_limits<int>::max)(),
                duration))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid note duration.");
                return false;
            }
            isDurationEvent = true;
        }
        // Rest.
        else if (std::regex_search(line, match, restPattern))
        {
            if (!parseSafeInteger(
                match[1].str(),
                0,
                (std::numeric_limits<int>::max)(),
                duration))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid rest duration.");
                return false;
            }
            isDurationEvent = true;
        }
        // Noise note.
        else if (std::regex_search(line, match, noiseNotePattern))
        {
            if (!parseSafeInteger(
                match[2].str(),
                0,
                (std::numeric_limits<int>::max)(),
                duration))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid noise duration.");
                return false;
            }
            isDurationEvent = true;
        }

        if (!isDurationEvent)
            continue;

        // Rule 1: Every duration event requires Tempo.
        // Rule 2: Duration 2 requires an even Tempo.
        // Validate every channel referencing the current label.
        for (const int channel : activeChannels)
        {
            if (channel < 0 || channel >= 4)
                continue;

            if (!hasTempo[channel])
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": " + channelNames[channel] +
                    ": Note/Rest requires a defined Tempo.");

                return false;
            }

            if (duration == 2 &&
                channelTempo[channel] % 2 != 0)
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": " + channelNames[channel] +
                    ": Duration 2 requires an even Tempo. Current Tempo is " +
                    std::to_string(channelTempo[channel]) + ".");

                return false;
            }
        }
    }

    if (!errors.empty())
        return false;

    return true;
}