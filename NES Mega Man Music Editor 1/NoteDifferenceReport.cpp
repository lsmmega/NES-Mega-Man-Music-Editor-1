#include "SafeInteger.h"
#include "NoteDifferenceReport.h"
#include "AsmEditor.h"
#include "AsmParserInternal.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <iomanip>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

static bool consoleNoteToKey(
    const std::string& noteName,
    int& key)
{
    static const std::regex pattern(
        R"(^(?:([A-G])_([0-7])|([DEGAB])b([0-7]))$)",
        std::regex_constants::icase
    );

    std::smatch match;

    if (!std::regex_match(noteName, match, pattern))
        return false;

    int pitch = 0;
    int octave = 0;

    const char letter = static_cast<char>(
        std::toupper(
            static_cast<unsigned char>(
                match[1].matched
                ? match[1].str()[0]
                : match[3].str()[0]
                )
        )
        );

    if (!parseSafeInteger(
            match[1].matched ? match[2].str() : match[4].str(),
            0, 7, octave))
        return false;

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
        return false;
    }

    if (match[3].matched)
        --pitch;

    key = octave * 12 + pitch;
    return true;
}

// Validate Base/Note Difference independently for each channel.
// Allowed difference: 1-31, inclusive.
bool validateBaseNoteDifferences(
    const std::string& content,
    std::string& error)
{
    error.clear();

    const std::array<std::string, 4> channelNames = {
        "Pulse 1",
        "Pulse 2",
        "Triangle",
        "Noise"
    };
    // Read the first four channel pointers from the music pointer table.
    // Both music_header and music_test: table forms are supported.
    std::array<std::string, 4> channelLabels;

    const std::regex musicHeaderPattern(
        R"(^\s*music_header\b)",
        std::regex_constants::icase
    );

    const std::regex musicTestLabelPattern(
        R"(^\s*music_test\s*:\s*$)",
        std::regex_constants::icase
    );

    const std::regex wordPattern(
        R"(^\s*\.WORD\s+([^\s,;]+)\s*$)",
        std::regex_constants::icase
    );

    std::istringstream tableStream(content);
    std::string tableLine;
    bool readingMusicTable = false;
    int tableIndex = 0;

    while (std::getline(tableStream, tableLine))
    {
        const size_t commentPos = tableLine.find(';');

        if (commentPos != std::string::npos)
            tableLine.erase(commentPos);

        if (!readingMusicTable)
        {
            if (std::regex_search(tableLine, musicHeaderPattern) ||
                std::regex_match(tableLine, musicTestLabelPattern))
            {
                readingMusicTable = true;
            }

            continue;
        }

        std::smatch wordMatch;

        if (!std::regex_match(tableLine, wordMatch, wordPattern))
        {
            // Stop if the pointer table is interrupted.
            if (tableIndex > 0)
                break;

            continue;
        }

        if (tableIndex < 4)
        {
            const std::string label = wordMatch[1].str();

            if (label != "0")
                channelLabels[tableIndex] = label;
        }

        ++tableIndex;

        // The fifth .WORD is the Modulator pointer.
        if (tableIndex >= 5)
            break;
    }

    // --------------------------------------------------
    // 1. Prepare patterns.
    // --------------------------------------------------

    const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*$)"
    );
    const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase
    );

    const std::regex baseNotePattern(
        R"(\bbase_note\s+([A-G](?:_|b)[0-7])\b)",
        std::regex_constants::icase
    );

    const std::regex notePattern(
        R"(\bnote\s+([A-G](?:_|b)[0-7])\s*,\s*(\d+))",
        std::regex_constants::icase
    );

    // --------------------------------------------------
    // 2. Keep an independent base_note for each channel.
    // --------------------------------------------------

    std::array<int, 4> baseNoteKeys = { 0, 0, 0, 0 };

    std::array<bool, 4> hasBaseNotes = {
        false, false, false, false
    };

    std::array<std::string, 4> baseNoteNames;

    // One Standard Label may be referenced by multiple channel pointers.
    std::vector<int> activeChannels;

    // --------------------------------------------------
    // 3. Scan the ASM source in source order.
    // --------------------------------------------------

    std::istringstream sourceStream(content);
    std::string line;
    int lineNumber = 0;

    while (std::getline(sourceStream, line))
    {
        ++lineNumber;

        // Remove comments.
        const size_t commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);
        // music_end terminates the current channel scope.
        if (std::regex_search(line, musicEndPattern))
        {
            activeChannels.clear();
            continue;
        }

        // Detect channel labels.
        std::smatch labelMatch;

        if (std::regex_match(line, labelMatch, labelPattern))
        {
            const std::string currentLabel = labelMatch[1].str();
            activeChannels.clear();

            for (int channel = 0; channel < 4; ++channel)
            {
                if (!channelLabels[channel].empty() &&
                    currentLabel == channelLabels[channel])
                {
                    activeChannels.push_back(channel);
                }
            }

            continue;
        }

        // Ignore instructions outside the four channels.
        if (activeChannels.empty())
            continue;

        // --------------------------------------------------
        // 4. Update only the current channel's base_note.
        // --------------------------------------------------

        std::smatch baseMatch;

        if (std::regex_search(line, baseMatch, baseNotePattern))
        {
            const std::string baseName = baseMatch[1].str();
            int baseKey = 0;

            if (consoleNoteToKey(baseName, baseKey))
            {
                for (const int channel : activeChannels)
                {
                    if (channel < 0 || channel >= 4)
                        continue;

                    baseNoteNames[channel] = baseName;
                    baseNoteKeys[channel] = baseKey;
                    hasBaseNotes[channel] = true;
                }
            }

            continue;
        }

        // --------------------------------------------------
        // 5. Validate ordinary notes.
        // noise_note is intentionally excluded.
        // --------------------------------------------------

        std::sregex_iterator begin(
            line.begin(),
            line.end(),
            notePattern
        );

        const std::sregex_iterator end;

        for (std::sregex_iterator it = begin;
            it != end;
            ++it)
        {
            const std::string noteName = (*it)[1].str();
            int noteKey = 0;

            if (!consoleNoteToKey(noteName, noteKey))
                continue;

            // Validate the note independently for every channel
            // referencing the current Standard Label.
            for (const int channel : activeChannels)
            {
                if (channel < 0 || channel >= 4)
                    continue;

                // Every ordinary note must have a base_note
                // defined in its own channel.
                if (!hasBaseNotes[channel])
                {
                    error =
                        "Line " + std::to_string(lineNumber) +
                        ": " + channelNames[channel] +
                        " (" + channelLabels[channel] + ")" +
                        "\nNote: " + noteName +
                        "\nBase: (not set)" +
                        "\nA base_note must be defined before this note.";

                    return false;
                }

                const int difference =
                    noteKey - baseNoteKeys[channel];

                if (difference < 1 || difference > 31)
                {
                    error =
                        "Line " + std::to_string(lineNumber) +
                        ": " + channelNames[channel] +
                        " (" + channelLabels[channel] + ")" +
                        "\nNote: " + noteName +
                        "\nBase: " + baseNoteNames[channel] +
                        "\nDifference: " + std::to_string(difference) +
                        "\nAllowed range: 1-31.";

                    return false;
                }
            }
        }
    }

    return true;
}
// Pulse 1 and Pulse 2 may only use the explicitly allowed macros.
bool validatePulseChannelMacros(
    const std::string& content,
    std::string& error)
{
    error.clear();

    static const std::array<std::string, 14> pulseAllowedMacros = {
        "tempo",
        "pitch_envelope",
        "duty_cycle",
        "volume",
        "loop",
        "base_note",
        "dotted_note_set",
        "volume_envelope",
        "modulator",
        "music_end",
        "number_of_note_tied",
        "triplet_note_set",
        "note",
        "rest"
    };

    static const std::array<std::string, 12> triangleAllowedMacros = {
        "tempo",
        "pitch_envelope",
        "triangle_note_length",
        "loop",
        "base_note",
        "dotted_note_set",
        "modulator",
        "music_end",
        "number_of_note_tied",
        "triplet_note_set",
        "note",
        "rest"
    };

    static const std::array<std::string, 13> noiseAllowedMacros = {
        "tempo",
        "pitch_envelope",
        "noise_duty_cycle",
        "volume",
        "loop",
        "dotted_note_set",
        "volume_envelope",
        "modulator",
        "music_end",
        "number_of_note_tied",
        "triplet_note_set",
        "noise_note",
        "rest"
    };

    const std::array<std::string, 4> channelNames = {
        "Pulse 1",
        "Pulse 2",
		"Triangle",
        "Noise"
    };

    std::array<std::string, 4> channelLabels;

    // --------------------------------------------------
    // 1. Read channel labels from the shared channel table parser.
    // --------------------------------------------------

    const MusicTestChannelInfo channelInfo =
        parseMusicHeaderChannelTable(content);

    // Read the fifth .WORD entry, which points to the Modulator section.
    // The shared channel table parser intentionally stores only four channels.
    std::string modulatorLabel;

    const std::regex musicHeaderPattern(
        R"(^\s*music_header\b)",
        std::regex_constants::icase
    );

    const std::regex musicTestPattern(
        R"(^\s*music_test\s*:\s*$)",
        std::regex_constants::icase
    );

    const std::regex wordPattern(
        R"(^\s*\.WORD\s+(0|[A-Za-z_][A-Za-z0-9_]*)\s*$)",
        std::regex_constants::icase
    );

    std::istringstream tableStream(content);
    std::string tableLine;
    bool readingMusicTable = false;
    int tableIndex = 0;

    while (std::getline(tableStream, tableLine))
    {
        const size_t commentPos = tableLine.find(';');

        if (commentPos != std::string::npos)
            tableLine.erase(commentPos);

        if (!readingMusicTable)
        {
            if (std::regex_search(tableLine, musicHeaderPattern) ||
                std::regex_match(tableLine, musicTestPattern))
            {
                readingMusicTable = true;
            }

            continue;
        }

        std::smatch wordMatch;

        if (std::regex_match(tableLine, wordMatch, wordPattern))
        {
            if (tableIndex == 4)
            {
                modulatorLabel = wordMatch[1].str();
                break;
            }

            ++tableIndex;
            continue;
        }

        const size_t first =
            tableLine.find_first_not_of(" \t\r");

        if (first == std::string::npos)
            continue;

        // The pointer table is a consecutive block of .WORD entries.
        break;
    }

    // Build the channel-index-to-label lookup used by error messages.
    // A shared label may correspond to multiple channel indices.
    for (const auto& entry : channelInfo.channelForLabel)
    {
        for (const int channel : entry.second)
        {
            if (channel >= 0 && channel < 4)
                channelLabels[channel] = entry.first;
        }
    }

    // --------------------------------------------------
    // 2. Prepare patterns.
    // --------------------------------------------------

    const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*$)"
    );

    const std::regex macroPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\b)"
    );

    // --------------------------------------------------
    // 3. Scan only Pulse 1 and Pulse 2 sections.
    // --------------------------------------------------

    std::vector<int> activeChannels;
    std::istringstream sourceStream(content);
    std::string line;
    int lineNumber = 0;

    while (std::getline(sourceStream, line))
    {
        ++lineNumber;

        // Remove comments.
        const size_t commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        // Detect labels and switch channel sections.
        std::smatch labelMatch;

        if (std::regex_match(line, labelMatch, labelPattern))
        {
            const std::string currentLabel = labelMatch[1].str();
            // The Modulator section is outside all four channel scopes.
            if (!modulatorLabel.empty() &&
                currentLabel == modulatorLabel)
            {
                activeChannels.clear();
                continue;
            }

            const auto channelIt =
                channelInfo.channelForLabel.find(currentLabel);

            // Only a label referenced by the channel pointer table
            // starts a new channel scope.
            // Ordinary Standard Labels preserve the current scope.
            if (channelIt != channelInfo.channelForLabel.end())
                activeChannels = channelIt->second;

            continue;
        }

        // Ignore all sections except Pulse 1 and Pulse 2.
        if (activeChannels.empty())
            continue;

        // Ignore empty lines and non-macro directives.
        std::smatch macroMatch;

        if (!std::regex_search(line, macroMatch, macroPattern))
        {
            // Ignore assembler directives beginning with '.'.
            const size_t firstChar = line.find_first_not_of(" \t\r\n");

            if (firstChar == std::string::npos)
                continue;
            // Ignore Cheap Local Label definitions such as @loop:.
            static const std::regex cheapLabelPattern(
                R"(^\s*@[A-Za-z_][A-Za-z0-9_]*\s*:\s*$)"
            );

            if (std::regex_match(line, cheapLabelPattern))
                continue;
            if (line[firstChar] == '.')
                continue;

            // Any other unrecognized input is an illegal macro.
            const size_t tokenEnd = line.find_first_of(" \t", firstChar);

            const std::string macroName =
                line.substr(
                    firstChar,
                    tokenEnd == std::string::npos
                    ? std::string::npos
                    : tokenEnd - firstChar
                );

            error =
                "Line " + std::to_string(lineNumber) +
                ": " + channelNames[activeChannels.front()] +
                " (" + channelLabels[activeChannels.front()] + ")" +
                "\nIllegal macro: " + macroName +
                "\nThis macro is not allowed in this channel.";

            return false;
        }

        const std::string macroName = macroMatch[1].str();

        for (const int channel : activeChannels)
        {
            if (channel < 0 || channel >= 4)
                continue;

            bool allowed = false;

            if (channel == 2)
            {
                for (const auto& allowedMacro : triangleAllowedMacros)
                {
                    if (macroName == allowedMacro)
                    {
                        allowed = true;
                        break;
                    }
                }
            }
            else if (channel == 3)
            {
                for (const auto& allowedMacro : noiseAllowedMacros)
                {
                    if (macroName == allowedMacro)
                    {
                        allowed = true;
                        break;
                    }
                }
            }
            else
            {
                for (const auto& allowedMacro : pulseAllowedMacros)
                {
                    if (macroName == allowedMacro)
                    {
                        allowed = true;
                        break;
                    }
                }
            }

            if (!allowed)
            {
                error =
                    "Line " + std::to_string(lineNumber) +
                    ": " + channelNames[channel] +
                    " (" + channelLabels[channel] + ")" +
                    "\nIllegal macro: " + macroName +
                    "\nThis macro is not allowed in this channel.";

                return false;
            }
        }

        // music_end itself is validated above.
        // It terminates the current Channel Scope.
        if (macroName == "music_end")
            activeChannels.clear();
    }
    return true;
}
