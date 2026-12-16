#include "AsmParser.h"
#include "AsmParserInternal.h"
#include "AsmLabelUtils.h"
#include <sstream>
#include <vector>
#include <unordered_map>
#include <regex>

// Expand loop directives before parsing notes. Both standard labels (name without
// '@') and cheap local labels ('@name') are supported. Labels are resolved within
// the current channel so a loop target in one channel cannot bind to another.
bool expandCheapLocalLoops(
    const std::string& content,
    std::string& output,
    std::string& error,
    std::vector<std::size_t>* sourceLineNumbers)
{
    // Validate Loop structure before expanding.
    // This prevents invalid Loop nesting or out-of-range finite
    // Loops from being silently expanded when the parser is called
    // without a separate validation step.
    std::vector<std::string> loopErrors;

    if (!validateLoops(content, loopErrors))
    {
        error = loopErrors.empty()
            ? "Loop validation failed."
            : loopErrors.front();

        output.clear();
        return false;
    }
    // Keep pathological loop expansion bounded. The limits apply to the
    // expanded representation, not to the source file or normal song data.
    static const std::size_t kMaxExpandedLines = 250000;
    static const std::size_t kMaxExpandedBytes = 64u * 1024u * 1024u;

    const std::regex channelLabelPattern(
        R"(^\s*(?:[A-Za-z_][A-Za-z0-9_]*_)?(pulse_[12]|triangle|noise)\s*:)",
        std::regex_constants::icase);
    // When a pointer table exists, only its first four .WORD targets
    // identify channel entry points. Keep the legacy suffix-based
    // detection for ASM files without a pointer table.
    const MusicTestChannelInfo channelInfo =
        parseMusicHeaderChannelTable(content);

    const std::regex standardLabelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:)");

    const auto findMappedChannels =
        [&](const std::string& sourceLine)
            -> const std::vector<int>*
        {
            if (!channelInfo.hasTable)
                return nullptr;

            std::smatch labelMatch;
            if (!std::regex_search(
                sourceLine, labelMatch, standardLabelPattern))
            {
                return nullptr;
            }

            const std::string label =
                asmLabelKey(labelMatch[1].str());

            const auto it =
                channelInfo.channelForLabel.find(label);

            return it != channelInfo.channelForLabel.end()
                ? &it->second
                : nullptr;
        };

    const auto isChannelStart =
        [&](const std::string& sourceLine) -> bool
        {
            if (channelInfo.hasTable)
                return findMappedChannels(sourceLine) != nullptr;

            return std::regex_search(
                sourceLine, channelLabelPattern);
        };

    const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase);
    const std::regex anyStandardLabelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:)", std::regex_constants::icase);
    const std::regex localLabelPattern(
        R"(^\s*(@[A-Za-z_][A-Za-z0-9_]*)\s*:)", std::regex_constants::icase);
    const std::regex loopPattern(
        R"(^\s*loop\s+(\d+)\s*,\s*(@?[A-Za-z_][A-Za-z0-9_]*)\b)",
        std::regex_constants::icase);

    std::istringstream input(content);
    std::vector<std::string> expanded;

    // 每条展开行对应的原始 ASM 行号。
    // 0 表示由编辑器生成的辅助标记，不对应原始 ASM 行。
    std::vector<std::size_t> expandedSourceLines;

    if (sourceLineNumbers)
        sourceLineNumbers->clear();

    std::unordered_map<std::string, std::size_t> standardLabels;
    std::unordered_map<std::string, std::size_t> localLabels;
    std::string line;
    bool insideChannel = false;
    std::size_t expandedBytes = 0;
    std::size_t lineNumber = 0;

    const auto appendLine =
        [&](const std::string& value,
            std::size_t sourceLine) -> bool
        {
            if (expanded.size() >= kMaxExpandedLines ||
                value.size() >= kMaxExpandedBytes ||
                expandedBytes > kMaxExpandedBytes - (value.size() + 1))
            {
                return false;
            }

            expanded.push_back(value);
            expandedSourceLines.push_back(sourceLine);
            expandedBytes += value.size() + 1;

            return true;
        };
    while (std::getline(input, line))
    {
        ++lineNumber;
        std::smatch match;
        if (isChannelStart(line))
        {
            insideChannel = true;
            standardLabels.clear();
            localLabels.clear();
            // The channel's own standard label is a valid loop target. Record its
            // destination after the channel header so the marker is parsed on-channel.
            std::smatch labelMatch;
            if (std::regex_search(line, labelMatch, anyStandardLabelPattern))
            {
                if (!appendLine(line, lineNumber))
                    goto expansion_limit_exceeded;
                standardLabels[asmLabelKey(labelMatch[1].str())] = expanded.size();
            }
            else if (!appendLine(line, lineNumber))
            {
                goto expansion_limit_exceeded;
            }
            continue;
        }
        // Preserve music_end and terminate the current channel's loop scope.
        // Following ASM source is copied unchanged until another channel starts.
        if (std::regex_search(line, musicEndPattern))
        {
            if (!appendLine(line, lineNumber))
                goto expansion_limit_exceeded;

            insideChannel = false;
            standardLabels.clear();
            localLabels.clear();

            continue;
        }

        if (!insideChannel)
        {
            if (!appendLine(line, lineNumber))
                goto expansion_limit_exceeded;
            continue;
        }

        if (std::regex_search(line, match, localLabelPattern))
        {
            localLabels[asmLabelKey(match[1].str())] = expanded.size();
            if (!appendLine(line, lineNumber))
                goto expansion_limit_exceeded;
            continue;
        }

        if (std::regex_search(line, match, anyStandardLabelPattern))
        {
            // Cheap Local Labels belong to the most recently defined Standard
            // Label. Do not let a previous scope's label satisfy a later loop.
            localLabels.clear();
            standardLabels[asmLabelKey(match[1].str())] = expanded.size();
            if (!appendLine(line, lineNumber))
                goto expansion_limit_exceeded;
            continue;
        }

        if (std::regex_search(line, match, loopPattern))
        {
            // validateLoops defines the supported range as 0-255.
            // Parse it without stoi so oversized input cannot throw or wrap.
            const std::string countText = match[1].str();
            unsigned int repeatCount = 0;
            for (char digit : countText)
            {
                const unsigned int value =
                    static_cast<unsigned int>(digit - '0');
                if (repeatCount > (255u - value) / 10u)
                {
                    error = "Line " + std::to_string(lineNumber) +
                        ": Invalid loop count '" + countText +
                        "'. Allowed values: 0-255.";
                    return false;
                }
                repeatCount = repeatCount * 10u + value;
            }

            const std::string target = match[2].str();
            const bool isCheapLocal = !target.empty() && target[0] == '@';
            const auto targetIt = isCheapLocal ? localLabels.find(asmLabelKey(target)) : localLabels.end();
            const auto standardIt = isCheapLocal ? standardLabels.end() : standardLabels.find(asmLabelKey(target));
            const bool foundTarget = isCheapLocal
                ? targetIt != localLabels.end()
                : standardIt != standardLabels.end();
            const std::size_t targetPosition = isCheapLocal
                ? (foundTarget ? targetIt->second : 0)
                : (foundTarget ? standardIt->second : 0);
            // Loop targets must have been defined before this directive.
            // Do not silently discard a Loop whose target cannot be resolved.
            if (!foundTarget)
            {
                error = "Line " + std::to_string(lineNumber) +
                    ": " + (isCheapLocal ? "Cheap Label reference '" :
                        "Standard Label '") +
                    target + "' does not exist before this Loop.";
                output.clear();
                return false;
            }

            if (repeatCount == 0)
            {
                if (foundTarget && targetPosition <= expanded.size())
                {
                    const std::string marker = "; __EDITOR_LOOP_POINT__ " + target;
                    if (expanded.size() >= kMaxExpandedLines ||
                        marker.size() + 1 > kMaxExpandedBytes - expandedBytes)
                        goto expansion_limit_exceeded;
                    expanded.insert(
                        expanded.begin() + static_cast<std::ptrdiff_t>(targetPosition),
                        marker
                    );

                    expandedSourceLines.insert(
                        expandedSourceLines.begin() +
                        static_cast<std::ptrdiff_t>(targetPosition),
                        0
                    );

                    expandedBytes += marker.size() + 1;
                    for (auto& entry : standardLabels)
                    {
                        if (entry.second >= targetPosition)
                            ++entry.second;
                    }
                    for (auto& entry : localLabels)
                    {
                        if (entry.second >= targetPosition)
                            ++entry.second;
                    }
                }
                // This second marker identifies the end of the source loop body.
                if (!appendLine(
                    "; __EDITOR_LOOP_POINT__ " + target,
                    0))
                {
                    goto expansion_limit_exceeded;
                }
                continue;
            }

            if (foundTarget && targetPosition < expanded.size())
            {
                // The original body has already been emitted once. For ordinary
                // labels, the label line is included at targetPosition; for the
                // channel's own label, targetPosition is just after its header.
                // Channel labels are recorded immediately after their header, while
                // ordinary labels point at the label line itself. Do not skip the
                // first event when looping back to the channel's own label (e.g. noise).
               const bool targetsChannelHeader =
                   !isCheapLocal &&
                   targetPosition > 0 &&
                   isChannelStart(expanded[targetPosition - 1]);
                const std::size_t bodyStart = targetsChannelHeader
                    ? targetPosition : (isCheapLocal ? targetPosition : targetPosition + 1);
                if (bodyStart <= expanded.size())
                {
                    const std::size_t bodyEnd = expanded.size();
                    const std::size_t bodyLineCount = bodyEnd - bodyStart;
                    std::size_t bodyBytes = 0;
                    for (std::size_t i = bodyStart; i < bodyEnd; ++i)
                    {
                        const std::size_t lineBytes = expanded[i].size() + 1;
                        if (bodyBytes > kMaxExpandedBytes - lineBytes)
                            goto expansion_limit_exceeded;
                        bodyBytes += lineBytes;
                    }

                    // Check both output budgets before making the temporary
                    // body copy or appending any repeated lines.
                    if (bodyLineCount != 0 &&
                        static_cast<std::size_t>(repeatCount) >
                        (kMaxExpandedLines - expanded.size()) / bodyLineCount)
                        goto expansion_limit_exceeded;
                    if (bodyBytes != 0 &&
                        static_cast<std::size_t>(repeatCount) >
                        (kMaxExpandedBytes - expandedBytes) / bodyBytes)
                        goto expansion_limit_exceeded;

                    const std::vector<std::string> body(
                        expanded.begin() + static_cast<std::ptrdiff_t>(bodyStart),
                        expanded.begin() + static_cast<std::ptrdiff_t>(bodyEnd));

                    const std::vector<std::size_t> bodySourceLines(
                        expandedSourceLines.begin() +
                        static_cast<std::ptrdiff_t>(bodyStart),
                        expandedSourceLines.begin() +
                        static_cast<std::ptrdiff_t>(bodyEnd));

                    for (unsigned int i = 0; i < repeatCount; ++i)
                    {
                        for (std::size_t j = 0; j < body.size(); ++j)
                        {
                            if (!appendLine(
                                body[j],
                                bodySourceLines[j]))
                            {
                                goto expansion_limit_exceeded;
                            }
                        }
                    }
                }
            }
            // A loop directive is control flow, not a note event.
            continue;
        }

        if (!appendLine(line, lineNumber))
            goto expansion_limit_exceeded;
    }

    {
        std::ostringstream result;

        for (const auto& expandedLine : expanded)
            result << expandedLine << '\n';

        output = result.str();
}

    if (sourceLineNumbers)
        *sourceLineNumbers = std::move(expandedSourceLines);

    return true;
expansion_limit_exceeded:
    error = "Line " + std::to_string(lineNumber) +
        ": Loop expansion exceeds the editor safety limit (250000 lines or 64 MiB).";
    output.clear();
    return false;
}