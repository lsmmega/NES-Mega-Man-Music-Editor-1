#include "AsmParserInternal.h"
#include "AsmLabelUtils.h"
#include <algorithm>
#include <cctype>
#include <sstream>
#include <regex>

// Extract the four channel labels referenced by the music_header
// or music_test pointer table.
// The fifth .WORD entry is the modulator and is validated separately.
MusicTestChannelInfo parseMusicHeaderChannelTable(
    const std::string& content)
{
    MusicTestChannelInfo info;

    const std::regex musicHeaderPattern(
        R"(^\s*music_header\s*(?:;.*)?$)",
        std::regex_constants::icase);
    const std::regex musicTestPattern(
        R"(^\s*music_test\s*:\s*(?:;.*)?$)",
        std::regex_constants::icase);

    const std::regex wordPattern(
        R"(^\s*\.WORD\s+(0|[A-Za-z_][A-Za-z0-9_]*)\s*$)",
        std::regex_constants::icase);

    const std::regex labelPattern(R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.*)$)");
    static const char* channelNames[] = { "pulse_1", "pulse_2", "triangle", "noise" };

    std::istringstream input(content);
    std::vector<std::string> wordLabels;
    std::string line;
    bool inMusicTestTable = false;
    while (std::getline(input, line))
    {
        // Remove comments before matching headers and .WORD directives.
        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        std::smatch match;
        if (std::regex_match(line, match, musicHeaderPattern) ||
            std::regex_match(line, match, musicTestPattern))
        {
            // Do not merge multiple pointer tables.
            // Duplicate headers are rejected by the ASM validator.
            if (info.hasTable)
                break;

            inMusicTestTable = true;
            info.hasTable = true;
            continue;
        }
        if (inMusicTestTable)
        {
            if (std::regex_match(line, match, wordPattern))
            {
                if (wordLabels.size() < 4)
                    wordLabels.push_back(match[1].str());
                continue;
            }
            // Allow blank lines and comments inside the pointer table.
            const auto first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] == ';')
                continue;

            // The pointer table is a consecutive block of .WORD entries.
            if (first != std::string::npos)
                inMusicTestTable = false;
        }
    }
    if (!info.hasTable)
        return info;

    // A present pointer table starts with all four channels disabled.
    // Only non-zero entries enable their corresponding channel.
    std::fill(info.channelEnabled.begin(),
        info.channelEnabled.end(), false);
    for (std::size_t i = 0; i < wordLabels.size(); ++i)
    {
        if (wordLabels[i] == "0")
            continue;

        info.channelEnabled[i + 1] = true;

        const std::string sourceLabel = asmLabelKey(wordLabels[i]);

        info.channelForLabel[sourceLabel].push_back(
            static_cast<int>(i));
    }

    return info;
}

std::array<std::string, 4> getMusicHeaderChannelLabels(
    const std::string& content)
{
    const MusicTestChannelInfo info =
        parseMusicHeaderChannelTable(content);

    std::array<std::string, 4> labels{};

    for (const auto& entry : info.channelForLabel)
    {
        for (int channelIndex : entry.second)
        {
            if (channelIndex >= 0 && channelIndex < 4)
                labels[channelIndex] = entry.first;
        }
    }

    return labels;
}

std::array<bool, 4> getMusicHeaderChannelEnabled(
    const std::string& content)
{
    const MusicTestChannelInfo info =
        parseMusicHeaderChannelTable(content);

    std::array<bool, 4> enabled{};

    for (int i = 0; i < 4; ++i)
    {
        // Preserve compatibility with ASM files without music_header.
        enabled[i] = !info.hasTable || info.channelEnabled[i + 1];
    }

    return enabled;
}
// Normalize active channel labels while preserving the original
// pointer-table channel positions.
std::string normalizeChannelLabels(
    const std::string& content,
    std::vector<std::size_t>* sourceLineNumbers)
{
    const MusicTestChannelInfo info =
        parseMusicHeaderChannelTable(content);

    if (!info.hasTable || info.channelForLabel.empty())
        return content;

    static const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.*)$)");

    static const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase);

    static const char* channelNames[] = {
        "pulse_1",
        "pulse_2",
        "triangle",
        "noise"
    };

    std::istringstream input(content);
    std::vector<std::string> lines;
    std::string line;

    while (std::getline(input, line))
        lines.push_back(line);

    std::ostringstream output;

    std::vector<std::size_t> normalizedSourceLines;

    // 获取输入行对应的原始 ASM 行号。
    const auto getSourceLine =
        [sourceLineNumbers](std::size_t index) -> std::size_t
        {
            if (!sourceLineNumbers ||
                index >= sourceLineNumbers->size())
            {
                return 0;
            }

            return (*sourceLineNumbers)[index];
        };

    // 输出一行时，同时输出它对应的原始 ASM 行号。
    const auto appendOutputLine =
        [&output, &normalizedSourceLines](
            const std::string& value,
            std::size_t sourceLine)
        {
            output << value << '\n';
            normalizedSourceLines.push_back(sourceLine);
        };

    auto findMappedChannels =
        [&info](const std::string& sourceLine)
        -> const std::vector<int>*
        {
            std::smatch match;

            if (!std::regex_match(sourceLine, match, labelPattern))
                return nullptr;

            std::string sourceLabel = match[1].str();

            const auto found = info.channelForLabel.find(sourceLabel);

            if (found == info.channelForLabel.end())
                return nullptr;

            return &found->second;
        };

    auto isChannelLabel =
        [&findMappedChannels](const std::string& sourceLine)
        {
            // With a pointer table, only referenced labels define channel sections.
            return findMappedChannels(sourceLine) != nullptr;
        };

    std::size_t i = 0;

    while (i < lines.size())
    {
        const std::vector<int>* mappedChannels =
            findMappedChannels(lines[i]);

        // Unreferenced labels are ordinary Standard Labels.
        if (mappedChannels == nullptr)
        {
            appendOutputLine(
                lines[i],
                getSourceLine(i)
            );
            ++i;
            continue;
        }

        // Find the complete mapped channel section.
        std::size_t sectionEnd = i + 1;

        while (sectionEnd < lines.size())
        {
            if (std::regex_search(lines[sectionEnd], musicEndPattern))
            {
                ++sectionEnd;
                break;
            }

            // Any channel label starts a new section, whether mapped or not.
            if (isChannelLabel(lines[sectionEnd]))
                break;

            ++sectionEnd;
        }

        std::smatch labelMatch;

        if (!std::regex_match(lines[i], labelMatch, labelPattern))
        {
            appendOutputLine(
                lines[i],
                getSourceLine(i)
            );
            ++i;
            continue;
        }

        const std::string inlineContent = labelMatch[2].str();

        // Expand the source section into all channels referencing this label.
        for (int channelIndex : *mappedChannels)
        {
            if (channelIndex < 0 || channelIndex >= 4)
                continue;

            appendOutputLine(
                std::string(channelNames[channelIndex]) +
                ": " + inlineContent,
                getSourceLine(i)
            );

            for (std::size_t j = i + 1; j < sectionEnd; ++j)
            {
                appendOutputLine(
                    lines[j],
                    getSourceLine(j)
                );
            }
        }

        i = sectionEnd;
    }

    if (sourceLineNumbers)
    {
        *sourceLineNumbers = std::move(normalizedSourceLines);
    }

    return output.str();
}