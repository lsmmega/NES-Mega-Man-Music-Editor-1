#include "SafeInteger.h"
#include "AsmLabelUtils.h"
#include "AsmParser.h"
#include "AsmParserInternal.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

bool validateChannelLabelDefinitions(
    const std::string& content,
    std::vector<std::string>& errors)
{
    errors.clear();

    static const char* channelNames[] = {
        "Channel 1 (pulse_1)",
        "Channel 2 (pulse_2)",
        "Channel 3 (triangle)",
        "Channel 4 (noise)"
    };

    static const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:)");

    // Match the supported pointer table headers.
    static const std::regex musicHeaderPattern(
        R"(^\s*music_header\s*$)",
        std::regex_constants::icase);

    static const std::regex musicTestPattern(
        R"(^\s*music_test\s*:\s*$)",
        std::regex_constants::icase);

    const std::regex wordPattern(
        R"(^\s*\.WORD\s+(0|[A-Za-z_][A-Za-z0-9_]*)\s*$)",
        std::regex_constants::icase);
    // Identify .WORD directives, including those with invalid values.
    static const std::regex wordDirectivePattern(
        R"(^\s*\.WORD\b)",
        std::regex_constants::icase);
    std::unordered_set<std::string> definedLabels;


    // First pass: collect all label definitions.
    // Forward references are therefore supported.
    // Duplicate Standard Labels are rejected.
    {
        std::istringstream input(content);
        std::string line;
        int definitionLineNumber = 0;

        while (std::getline(input, line))
        {
            ++definitionLineNumber;

            const auto commentPos = line.find(';');
            if (commentPos != std::string::npos)
                line.erase(commentPos);

            std::smatch match;

            if (std::regex_search(line, match, labelPattern))
            {
                const std::string label =
                    asmLabelKey(match[1].str());

                if (!definedLabels.insert(label).second)
                {
                    errors.push_back(
                        "Line " + std::to_string(definitionLineNumber) +
                        ": duplicate Standard Label definition '" +
                        label + "'.");

                    return false;
                }
            }
        }
    }


    // Second pass: find the pointer table and validate all five .WORD entries.
    std::istringstream input(content);
    std::string line;

    bool foundMusicHeader = false;
    bool waitingForChannelWords = false;
    int channelIndex = 0;
    int lineNumber = 0;
    int headerLine = 0;

    while (std::getline(input, line))
    {
        ++lineNumber;

        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        // Ignore blank lines and comments.
        if (line.find_first_not_of(" \t\r") == std::string::npos)
            continue;

        std::smatch match;

        // A music_header or music_test marker starts the pointer table.
        if (std::regex_match(line, musicHeaderPattern) ||
            std::regex_match(line, musicTestPattern))
        {
            // Only one pointer table is allowed in an ASM file.
            if (foundMusicHeader)
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": duplicate music_header/music_test pointer table. "
                    "Only one pointer table is allowed.");
                return false;
            }

            // Report an incomplete previous pointer table, if any.
            if (waitingForChannelWords && channelIndex < 5)
            {
                errors.push_back(
                    "Line " + std::to_string(headerLine) +
                    ": pointer table has only " +
                    std::to_string(channelIndex) +
                    " .WORD entries; expected 5.");
            }

            foundMusicHeader = true;
            waitingForChannelWords = true;
            channelIndex = 0;
            headerLine = lineNumber;
            continue;
        }

        if (!waitingForChannelWords)
            continue;

        // A new label means the current pointer table ended.
        if (std::regex_search(line, labelPattern))
        {
            errors.push_back(
                "Line " + std::to_string(headerLine) +
                ": pointer table has only " +
                std::to_string(channelIndex) +
                " .WORD entries; expected 5.");

            waitingForChannelWords = false;
            continue;
        }

        // Check whether this line is a .WORD directive.
        if (std::regex_search(line, wordDirectivePattern))
        {
            // Reject invalid .WORD values.
            if (!std::regex_match(line, match, wordPattern))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": invalid .WORD value. "
                    "Expected 0 or a valid label name; "
                    "'$', '@', and numeric values from 1 to 65535 "
                    "are not allowed.");

                waitingForChannelWords = false;
                continue;
            }

            const std::string label = match[1].str();

            if (channelIndex < 4)
            {
                // .WORD 0 means this channel is unused.
                if (label != "0" &&
                    definedLabels.find(asmLabelKey(label)) == definedLabels.end())
                {
                    errors.push_back(
                        "Line " + std::to_string(lineNumber) + ": " +
                        std::string(channelNames[channelIndex]) +
                        ": referenced label '" + label +
                        "' does not exist.");
                }
            }
            else
            {
                // The fifth .WORD entry must reference a valid modulator label.
                if (label == "0")
                {
                    errors.push_back(
                        "Line " + std::to_string(lineNumber) +
                        ": the fifth .WORD entry must reference a modulator "
                        "label; .WORD 0 is not allowed.");
                }
                else if (definedLabels.find(
                    asmLabelKey(label)) == definedLabels.end())
                {
                    errors.push_back(
                        "Line " + std::to_string(lineNumber) +
                        ": referenced modulator label '" + label +
                        "' does not exist.");
                }
            }
            ++channelIndex;

            // The first four entries are channels.
            // The fifth entry is the required modulator pointer.
            if (channelIndex >= 5)
                waitingForChannelWords = false;

            continue;
        }

        // An unexpected non-empty line means the channel table is incomplete.
        errors.push_back(
            "Line " + std::to_string(headerLine) +
            ": unexpected content before the five pointer table .WORD entries.");

        waitingForChannelWords = false;
    }

    // Check an incomplete header at end of file.
    if (waitingForChannelWords && channelIndex < 5)
    {
        errors.push_back(
            "Line " + std::to_string(headerLine) +
            ": pointer table has only " +
            std::to_string(channelIndex) +
            " .WORD entries; expected 5.");
    }

    if (!foundMusicHeader)
    {
        errors.push_back(
            "Channel label validation failed: music_header/music_test "
            "pointer table not found.");
    }

    return errors.empty();
}
// Validate macros used in the music_header modulator section.
// Only modulator_set is allowed. Its parameters are ignored.
bool validateModulatorMacros(
    const std::string& content,
    std::vector<std::string>& errors)
{
    errors.clear();

    static const std::array<std::string, 1> allowedMacros = {
        "modulator_set"
    };

    static const std::regex musicHeaderPattern(
        R"(^\s*music_header\s*$)",
        std::regex_constants::icase);
    static const std::regex musicTestPattern(
        R"(^\s*music_test\s*:\s*$)",
        std::regex_constants::icase);

    static const std::regex wordPattern(
        R"(^\s*\.WORD\s+(0|[A-Za-z_][A-Za-z0-9_]*)\s*$)",
        std::regex_constants::icase);

    static const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:)"); 

    static const std::regex macroPattern(
        R"(^\s*(\S+))");

    std::string modulatorLabel;
    std::string line;
    int lineNumber = 0;
    bool readingHeader = false;
    int wordIndex = 0;

    // 1. Read the fifth .WORD entry from music_header.
    {
        std::istringstream input(content);

        while (std::getline(input, line))
        {
            ++lineNumber;

            const size_t commentPos = line.find(';');
            if (commentPos != std::string::npos)
                line.erase(commentPos);

            if (std::regex_match(line, musicHeaderPattern) ||
                std::regex_match(line, musicTestPattern))
            {
                readingHeader = true;
                wordIndex = 0;
                continue;
            }

            if (!readingHeader)
                continue;

            if (line.find_first_not_of(" \t\r") == std::string::npos)
                continue;

            std::smatch match;

            if (std::regex_search(line, match, labelPattern))
            {
                readingHeader = false;
                continue;
            }

            if (std::regex_match(line, match, wordPattern))
            {
                if (wordIndex == 4)
                {
                    modulatorLabel = match[1].str();
                    break;
                }

                ++wordIndex;
                continue;
            }

            // Any unexpected non-empty content ends the header table.
            readingHeader = false;
            continue;
        }
    }

    if (modulatorLabel.empty())
    {
        errors.push_back(
            "music_header/music_test must contain a fifth .WORD entry "
            "referencing a modulator label.");
        return false;
    }

    if (modulatorLabel == "0")
    {
        errors.push_back(
            "The fifth .WORD entry in music_header must reference "
            "a modulator label; .WORD 0 is not allowed.");
        return false;
    }

    // The modulator pointer must reference an existing Standard Label.
    bool modulatorLabelDefined = false;

    {
        std::istringstream labelInput(content);
        std::string labelLine;

        while (std::getline(labelInput, labelLine))
        {
            const size_t commentPos = labelLine.find(';');
            if (commentPos != std::string::npos)
                labelLine.erase(commentPos);

            std::smatch labelMatch;

            if (std::regex_search(
                labelLine, labelMatch, labelPattern) &&
                asmLabelKey(labelMatch[1].str()) ==
                asmLabelKey(modulatorLabel))
            {
                modulatorLabelDefined = true;
                break;
            }
        }
    }

    if (!modulatorLabelDefined)
    {
        errors.push_back(
            "Modulator label '" + modulatorLabel +
            "' referenced by the fifth .WORD entry does not exist.");
        return false;
    }

    // 2. Scan the Modulator section.
    bool insideModulator = false;
    lineNumber = 0;

    std::istringstream input(content);

    while (std::getline(input, line))
    {
        ++lineNumber;

        const size_t commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        std::smatch labelMatch;


        if (std::regex_search(line, labelMatch, labelPattern))
        {
            if (insideModulator)
                break;

            insideModulator =
                asmLabelKey(labelMatch[1].str()) ==
                asmLabelKey(modulatorLabel);

            if (!insideModulator)
                continue;

            // Validate an instruction placed on the same line
            // as the Modulator Standard Label.
            line = labelMatch.suffix().str();
        }


        if (!insideModulator)
            continue;

        const size_t firstChar =
            line.find_first_not_of(" \t\r\n");

        if (firstChar == std::string::npos)
            continue;

        if (line[firstChar] == '.')
            continue;

        std::smatch macroMatch;

        if (!std::regex_search(line, macroMatch, macroPattern))
            continue;

        const std::string macroName = macroMatch[1].str();
        bool allowed = false;

        for (const auto& allowedMacro : allowedMacros)
        {
            if (macroName.size() == allowedMacro.size() &&
                std::equal(
                    macroName.begin(),
                    macroName.end(),
                    allowedMacro.begin(),
                    [](unsigned char a, unsigned char b)
                    {
                        return std::tolower(a) ==
                            std::tolower(b);
                    }))
            {
                allowed = true;
                break;
            }
        }

        if (!allowed)
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Modulator (" + modulatorLabel + ")" +
                "\nIllegal macro: " + macroName +
                "\nOnly modulator_set is allowed in this section.");

            return false;
        }

        // 3. Validate modulator_set parameters.
        std::string arguments =
            line.substr(
                macroMatch.position(0) + macroMatch.length(0));

        auto trim = [](const std::string& value)
        {
            const size_t first =
                value.find_first_not_of(" \t\r\n");

            if (first == std::string::npos)
                return std::string();

            const size_t last =
                value.find_last_not_of(" \t\r\n");

            return value.substr(first, last - first + 1);
        };

        // Split parameters while preserving empty arguments.
        std::vector<std::string> params;
        size_t start = 0;

        while (true)
        {
            const size_t comma = arguments.find(',', start);

            if (comma == std::string::npos)
            {
                params.push_back(
                    trim(arguments.substr(start)));
                break;
            }

            params.push_back(
                trim(arguments.substr(start, comma - start)));

            start = comma + 1;
        }

        if (params.size() != 6)
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid modulator_set parameter count." +
                "\nExpected exactly 6 parameters.");

            return false;
        }

        // Validate numeric parameters: a, b, c, e, f.
        const int maxValues[] = { 7, 31, 255, 0, 15, 127 };
        const int numericIndices[] = { 0, 1, 2, 4, 5 };

        for (const int index : numericIndices)
        {
            const std::string& value = params[index];

            const bool isNumber =
                !value.empty() &&
                std::all_of(
                    value.begin(),
                    value.end(),
                    [](unsigned char ch)
                    {
                        return std::isdigit(ch);
                    });

            if (!isNumber)
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid parameter " +
                    std::to_string(index + 1) +
                    " in modulator_set.");

                return false;
            }

            // Avoid integer overflow for very long numeric strings.
            const std::string normalized =
                value.find_first_not_of('0') == std::string::npos
                    ? "0"
                    : value.substr(value.find_first_not_of('0'));

            const std::string maxValue =
                std::to_string(maxValues[index]);

            if (normalized.size() > maxValue.size() ||
                (normalized.size() == maxValue.size() &&
                 normalized > maxValue))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Parameter " +
                    std::to_string(index + 1) +
                    " is out of range (0-" +
                    maxValue + ").");

                return false;
            }
        }

        // Validate parameter d.
        std::string d = params[3];

        std::transform(
            d.begin(),
            d.end(),
            d.begin(),
            [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });

        if (d != "volume_decay" &&
            d != "volume_attack")
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid parameter 4 in modulator_set." +
                "\nOnly volume_decay or volume_attack is allowed.");

            return false;
        }
    }

    return errors.empty();
}
// Validate Loop directives and their target labels.
//
// Per-channel rules:
//   - At most one Loop 0.
//   - Finite Loops are allowed with or without Loop 0.
//   - If Loop 0 exists, finite Loops may be entirely before it
//     or completely inside it.
//   - Finite Loops must not overlap, nest, or cross.
//   - Finite Loops must not cross Loop 0 boundaries.
//   - Loop 0 cannot be nested.
bool validateLoops(
    const std::string& content,
    std::vector<std::string>& errors)
{
    errors.clear();

    static const std::regex channelLabelPattern(
        R"(^\s*(?:[A-Za-z_][A-Za-z0-9_]*_)?(pulse_[12]|triangle|noise)\s*:)",
        std::regex_constants::icase);
    static const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase);

    static const std::regex standardLabelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:)");

    static const std::regex cheapLabelPattern(
        R"(^\s*@([A-Za-z_][A-Za-z0-9_]*)\s*:)");

    static const std::regex loopArgumentsPattern(
        R"(^\s*([0-9]+)\s*,\s*(@?[A-Za-z_][A-Za-z0-9_]*)\s*$)");

    struct LabelPosition
    {
        std::size_t bodyStart = 0;
    };

    struct LoopInfo
    {
        unsigned int count = 0;
        int channel = -1;
        int lineNumber = 0;
        std::size_t bodyStart = 0;
        std::size_t bodyEnd = 0;
    };

    std::unordered_map<std::string, LabelPosition> standardLabels;
    std::unordered_map<std::string, LabelPosition> cheapLabels;

    std::string currentStandardLabel;

    const MusicTestChannelInfo channelInfo =
        parseMusicHeaderChannelTable(content);

    // A channel label may be referenced by multiple channel slots.
    // Keep all channel indices associated with the current source section.
    std::vector<int> currentChannels;

    // Used only when no pointer table exists, preserving legacy detection.
    int nextFallbackChannel = 0;

    bool insideChannel = false;
    int lineNumber = 0;

    std::vector<LoopInfo> loops;

    std::istringstream input(content);
    std::string line;

    // Phase 1:
    // Collect label positions and Loop directives in source order.
    // Forward references remain invalid.
    while (std::getline(input, line))
    {
        ++lineNumber;

        const std::size_t commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        const std::size_t sourcePosition =
            static_cast<std::size_t>(lineNumber - 1);

        std::smatch match;

        // Entering a new channel starts a new label scope.
        //
        // When a pointer table exists, only labels referenced by its
        // first four .WORD entries are treated as channel entry points.
        // Without a pointer table, retain the legacy suffix-based detection.
        bool isChannelStart = false;

        if (channelInfo.hasTable)
        {
            if (std::regex_search(
                line, match, standardLabelPattern))
            {
                const std::string label =
                    asmLabelKey(match[1].str());

                const auto channelIt =
                    channelInfo.channelForLabel.find(label);

                if (channelIt != channelInfo.channelForLabel.end())
                {
                    currentChannels = channelIt->second;
                    isChannelStart = true;
                }
            }
        }
        else if (std::regex_search(line, match, channelLabelPattern))
        {
            currentChannels.assign(1, nextFallbackChannel++);
            isChannelStart = true;
        }

        if (isChannelStart)
        {
            insideChannel = true;
            standardLabels.clear();
            cheapLabels.clear();
            currentStandardLabel.clear();
        }
        // music_end terminates the current channel's executable music scope.
        // Following ASM source is preserved, but cannot participate in this
        // channel's Standard Label or Cheap Label loop resolution.
        if (std::regex_search(line, musicEndPattern))
        {
            insideChannel = false;

            currentChannels.clear();
            standardLabels.clear();
            cheapLabels.clear();
            currentStandardLabel.clear();

            continue;
        }

        // Labels and Loop directives outside an active channel are not
        // part of the channel's executable music data.
        if (!insideChannel)
            continue;

        // Cheap Label definitions.
        if (std::regex_search(line, match, cheapLabelPattern))
        {
            const std::string label = match[1].str();

            if (currentStandardLabel.empty())
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Cheap Label '@" + label +
                    "' must be preceded by a Standard Label.");

                continue;
            }

            const std::string key =
                asmLabelKey(currentStandardLabel) +
                '\x1F' + asmLabelKey(label);

            LabelPosition position;
            // Cheap Label targets include the label line,
            // matching expandCheapLocalLoops().
            position.bodyStart = sourcePosition;

            if (!cheapLabels.emplace(key, position).second)
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Duplicate Cheap Label '@" + label +
                    "' in Standard Label '" +
                    currentStandardLabel + "'.");
            }

            continue;
        }

        // Standard Label definitions.
        if (std::regex_search(line, match, standardLabelPattern))
        {
            const std::string label = match[1].str();
            const std::string key = asmLabelKey(label);

            LabelPosition position;

            // Standard Label targets begin after the label line.
            position.bodyStart = sourcePosition + 1;

            if (!standardLabels.emplace(key, position).second)
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Duplicate Standard Label '" +
                    label + "'.");
            }

            currentStandardLabel = label;
            continue;
        }

        // Identify Loop directives without changing the existing
        // keyword-boundary behavior.
        const std::size_t commandStart =
            line.find_first_not_of(" \t\r");

        if (commandStart == std::string::npos)
            continue;

        bool isLoopDirective =
            line.size() >= commandStart + 4;

        if (isLoopDirective)
        {
            for (std::size_t i = 0; i < 4; ++i)
            {
                if (std::tolower(
                    static_cast<unsigned char>(
                        line[commandStart + i])) != "loop"[i])
                {
                    isLoopDirective = false;
                    break;
                }
            }
        }

        if (!isLoopDirective)
            continue;

        const std::size_t argumentStart = commandStart + 4;

        if (argumentStart < line.size() &&
            !std::isspace(
                static_cast<unsigned char>(line[argumentStart])))
        {
            continue;
        }

        const std::string arguments =
            line.substr(argumentStart);

        std::smatch argumentMatch;

        if (!std::regex_match(
            arguments,
            argumentMatch,
            loopArgumentsPattern))
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid loop syntax. Expected "
                "'loop count, label'.");

            continue;
        }

        // Validate Loop count without integer overflow.
        const std::string countText =
            argumentMatch[1].str();

        unsigned int loopCount = 0;
        bool validCount = true;

        for (char c : countText)
        {
            const unsigned int digit =
                static_cast<unsigned int>(c - '0');

            if (loopCount > (255u - digit) / 10u)
            {
                validCount = false;
                break;
            }

            loopCount = loopCount * 10u + digit;
        }

        if (!validCount)
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid loop count '" + countText +
                "'. Allowed values: 0-255.");

            continue;
        }

        const std::string target =
            argumentMatch[2].str();

        std::size_t targetBodyStart = 0;
        bool foundTarget = false;

        if (!target.empty() && target[0] == '@')
        {
            const std::string cheapName =
                target.substr(1);

            if (currentStandardLabel.empty())
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Cheap Label reference '" + target +
                    "' has no Standard Label scope.");

                continue;
            }

            const std::string key =
                asmLabelKey(currentStandardLabel) +
                '\x1F' + asmLabelKey(cheapName);

            const auto targetIt = cheapLabels.find(key);

            if (targetIt != cheapLabels.end())
            {
                foundTarget = true;
                targetBodyStart = targetIt->second.bodyStart;
            }
            else
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Cheap Label reference '" + target +
                    "' does not exist before this Loop in Standard Label '" +
                    currentStandardLabel + "'.");
            }
        }
        else
        {
            const auto targetIt =
                standardLabels.find(asmLabelKey(target));

            if (targetIt != standardLabels.end())
            {
                foundTarget = true;
                targetBodyStart = targetIt->second.bodyStart;
            }
            else
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Standard Label '" + target +
                    "' does not exist before this Loop.");
            }
        }

        if (!foundTarget)
            continue;

        // The same source section may be referenced by multiple channels.
        // Record the Loop independently for every referenced channel slot.
        for (const int channel : currentChannels)
        {
            LoopInfo info;

            info.count = loopCount;
            info.channel = channel;
            info.lineNumber = lineNumber;
            info.bodyStart = targetBodyStart;
            info.bodyEnd = sourcePosition;

            loops.push_back(info);
        }
    }


    // Phase 2:
    // Validate Loop 0 uniqueness and finite Loop intervals.
    std::unordered_map<int, std::size_t> loopZeroByChannel;

    for (std::size_t i = 0; i < loops.size(); ++i)
    {
        if (loops[i].count != 0)
            continue;

        const auto inserted =
            loopZeroByChannel.emplace(loops[i].channel, i);

        if (!inserted.second)
        {
            errors.push_back(
                "Line " + std::to_string(loops[i].lineNumber) +
                ": Only one Loop 0 is allowed per channel.");
        }
    }

    // Validate finite Loop placement.
    //
    // A channel may contain finite Loops without having a Loop 0.
    // If a Loop 0 exists, finite Loops may be placed before it
    // or completely inside it, but never after or across its boundaries.
    for (const auto& loop : loops)
    {
        if (loop.count == 0)
            continue;

        const auto loopZeroIt =
            loopZeroByChannel.find(loop.channel);

        // No Loop 0 in this channel:
        // independent finite Loops are allowed.
        if (loopZeroIt == loopZeroByChannel.end())
            continue;

        const LoopInfo& loopZero =
            loops[loopZeroIt->second];

        // A finite Loop entirely before Loop 0 is allowed.
        const bool beforeLoopZero =
            loop.bodyEnd < loopZero.bodyStart;

        // A finite Loop entirely inside Loop 0 is allowed.
        const bool insideLoopZero =
            loop.bodyStart >= loopZero.bodyStart &&
            loop.bodyEnd <= loopZero.bodyEnd;

        if (!beforeLoopZero && !insideLoopZero)
        {
            errors.push_back(
                "Line " + std::to_string(loop.lineNumber) +
                ": Finite Loop must be entirely before or inside its channel's Loop 0.");
        }
    }

    // Finite Loop intervals must not overlap.
    // This rejects nested and crossing finite Loops.
    // It applies to both pre-Loop-0 and inside-Loop-0 regions.
    for (std::size_t i = 0; i < loops.size(); ++i)
    {
        if (loops[i].count == 0)
            continue;

        for (std::size_t j = i + 1; j < loops.size(); ++j)
        {
            if (loops[j].count == 0 ||
                loops[i].channel != loops[j].channel)
            {
                continue;
            }

            const bool overlaps =
                loops[i].bodyStart < loops[j].bodyEnd &&
                loops[j].bodyStart < loops[i].bodyEnd;

            if (overlaps)
            {
                errors.push_back(
                    "Line " + std::to_string(loops[j].lineNumber) +
                    ": Finite Loops must not overlap, nest, or cross.");
            }
        }
    }

    return errors.empty();
}
// Validate note durations in the original ASM source.
bool validateNoteDurations(
    const std::string& content,
    std::vector<std::string>& errors)
{
    errors.clear();

    static const std::regex notePattern(
        R"(^\s*note\b\s+([A-G](?:_|b)[0-7])\s*,\s*(.*?)\s*$)");
    static const std::regex noteDirectivePattern(
        R"(^\s*note\b\s+(\S+))");
    static const std::regex restPattern(
        R"(^\s*rest\b\s+(.*?)\s*$)",
        std::regex_constants::icase);

    static const std::regex directivePattern(
        R"(^\s*(note|rest)\b.*$)",
        std::regex_constants::icase);

    static const std::unordered_set<std::string> validDurations = {
        "2", "4", "8", "16", "32", "64"
    };

    std::istringstream input(content);
    std::string line;
    int lineNumber = 0;

    while (std::getline(input, line))
    {
        ++lineNumber;

        // Ignore semicolon comments.
        const auto comment = line.find(';');
        if (comment != std::string::npos)
            line.erase(comment);

        std::smatch match;
        std::string instruction;
        std::string duration;

        if (std::regex_match(line, match, notePattern))
        {
            instruction = "note";
            duration = match[2].str();
        }
        else if (std::regex_match(line, match, restPattern))
        {
            instruction = "rest";
            duration = match[1].str();
        }
        else
        {
            // Report malformed note/rest directives as well.
            if (std::regex_match(line, match, directivePattern))
            {
               const std::string directive = match[1].str();

               if (directive == "note")
               {
                   std::smatch noteMatch;
                   if (std::regex_search(line, noteMatch, noteDirectivePattern))
                   {
                       errors.push_back(
                           "Line " + std::to_string(lineNumber) +
                           ": Invalid note name '" + noteMatch[1].str() +
                           "'. Expected format: C_4 or Db4 "
                           "(uppercase note letter, '_' or lowercase 'b', octave 0-7).");
                   }
                   else
                   {
                       errors.push_back(
                           "Line " + std::to_string(lineNumber) +
                           ": Invalid note syntax. Expected format: note C_4, 8 or note Db4, 8.");
                   }
               }
               else
               {
                   errors.push_back(
                       "Line " + std::to_string(lineNumber) +
                       ": Invalid " + directive +
                       " syntax or missing duration.");
               }
            }
            continue;
        }

        if (validDurations.find(duration) == validDurations.end())
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid " + instruction + " duration '" + duration +
                "'. Allowed values: 2, 4, 8, 16, 32, 64.");
        }
    }

    return errors.empty();
}

// Validate volume_envelope directives.
// Syntax: volume_envelope <volume_attack|volume_decay>, <0-15>, <0-127>
bool validateVolumeEnvelopes(
    const std::string& content,
    std::vector<std::string>& errors)
{
    errors.clear();

    static const std::regex integerPattern(
        R"(^[+-]?\d+$)");

    auto trim = [](const std::string& value)
    {
        const auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
            return std::string();

        const auto last = value.find_last_not_of(" \t\r\n");
        return value.substr(first, last - first + 1);
    };

    auto equalsIgnoreCase = [](const std::string& a,
        const std::string& b)
    {
        if (a.size() != b.size())
            return false;

        return std::equal(
            a.begin(), a.end(), b.begin(),
            [](unsigned char x, unsigned char y)
            {
                return std::tolower(x) == std::tolower(y);
            });
    };

    std::istringstream input(content);
    std::string line;
    int lineNumber = 0;

    while (std::getline(input, line))
    {
        ++lineNumber;

        // Ignore semicolon comments.
        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);
        // Find volume_envelope without relying on regex matching.
        static const std::string directiveName = "volume_envelope";

        auto directivePos = std::search(
            line.begin(),
            line.end(),
            directiveName.begin(),
            directiveName.end(),
            [](unsigned char a, unsigned char b)
            {
                return std::tolower(a) == std::tolower(b);
            });

        if (directivePos == line.end())
            continue;

        const size_t pos =
            static_cast<size_t>(directivePos - line.begin());

        // Ensure this is a complete directive name, not part of another identifier.
        if (pos > 0)
        {
            const unsigned char previous =
                static_cast<unsigned char>(line[pos - 1]);

            if (std::isalnum(previous) || previous == '_')
                continue;
        }

        const size_t afterName = pos + directiveName.size();

        if (afterName < line.size())
        {
            const unsigned char next =
                static_cast<unsigned char>(line[afterName]);

            if (std::isalnum(next) || next == '_')
                continue;
        }

        const std::string arguments =
            trim(line.substr(afterName));

        // Exactly three comma-separated parameters are required.
        const auto firstComma = arguments.find(',');
        const auto secondComma = firstComma == std::string::npos
            ? std::string::npos
            : arguments.find(',', firstComma + 1);

        if (firstComma == std::string::npos ||
            secondComma == std::string::npos ||
            arguments.find(',', secondComma + 1) != std::string::npos)
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid volume_envelope syntax. Expected: "
                "volume_envelope <volume_attack|volume_decay>, <0-15>, <0-127>.");
            continue;
        }

        const std::string type =
            trim(arguments.substr(0, firstComma));
        const std::string value =
            trim(arguments.substr(firstComma + 1,
                secondComma - firstComma - 1));
        const std::string interval =
            trim(arguments.substr(secondComma + 1));

        // Parameter 1: volume change type.
        if (!equalsIgnoreCase(type, "volume_attack") &&
            !equalsIgnoreCase(type, "volume_decay"))
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid volume_envelope type '" + type +
                "'. Expected volume_attack or volume_decay.");
        }

        // Parameter 2: volume change value (0-15).
        if (!std::regex_match(value, integerPattern))
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid volume_envelope value '" + value +
                "'. Expected an integer in the range 0-15.");
        }
        else
        {
            long long number = 0;
            if (!parseSafeInteger(value, 0LL, 15LL, number))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid volume_envelope value '" + value +
                    "'. Allowed range: 0-15.");
            }
        }

        // Parameter 3: volume change interval (0-127).
        if (!std::regex_match(interval, integerPattern))
        {
            errors.push_back(
                "Line " + std::to_string(lineNumber) +
                ": Invalid volume_envelope interval '" + interval +
                "'. Expected an integer in the range 0-127.");
        }
        else
        {
            long long number = 0;
            if (!parseSafeInteger(interval, 0LL, 127LL, number))
            {
                errors.push_back(
                    "Line " + std::to_string(lineNumber) +
                    ": Invalid volume_envelope interval '" + interval +
                    "'. Allowed range: 0-127.");
            }
        }
    }

    return errors.empty();
}

// Resolve channel labels through the music_header pointer table.
// The .WORD order defines channel identity.
// A .WORD 0 entry represents an unused channel and retains its position.
