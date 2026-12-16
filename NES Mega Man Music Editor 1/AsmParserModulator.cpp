#include "AsmParserInternal.h"
#include "AsmLabelUtils.h"
#include "SafeInteger.h"

#include <string>
#include <vector>
#include <sstream>
#include <regex>
#include <algorithm>
#include <cctype>

// Read the fifth .WORD entry from music_header and collect modulator_set
// instructions from the referenced Standard Label section.
// The four channel pointer entries are deliberately left untouched.
bool parseModulatorSetTable(
    const std::string& content,
    std::vector<std::string>& modulatorSets)
{
    modulatorSets.clear();

    static const std::regex musicHeaderPattern(
        R"(^\s*music_header\s*(?:;.*)?$)",
        std::regex_constants::icase);
    static const std::regex musicTestPattern(
        R"(^\s*music_test\s*:\s*$)",
        std::regex_constants::icase);
    static const std::regex wordPattern(
        R"(^\s*\.WORD\s+(0|[A-Za-z_][A-Za-z0-9_]*)\s*$)",
        std::regex_constants::icase);

    static const std::regex labelPattern(
        R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.*)$)");

    static const std::regex modulatorSetPattern(
        R"(^\s*modulator_set\b)",
        std::regex_constants::icase);

    std::string modulatorLabel;
    bool foundHeader = false;
    bool readingPointerTable = false;
    int wordCount = 0;

    // Locate the fifth .WORD entry belonging to the pointer table.
    {
        std::istringstream input(content);
        std::string line;

        while (std::getline(input, line))
        {
            const std::size_t commentPosition = line.find(';');
            if (commentPosition != std::string::npos)
                line.erase(commentPosition);

            std::smatch match;

            if (!foundHeader)
            {
                if (std::regex_match(line, match, musicHeaderPattern) ||
                    std::regex_match(line, match, musicTestPattern))
                {
                    foundHeader = true;
                    readingPointerTable = true;
                }
                continue;
            }

            if (!readingPointerTable)
                break;

            if (std::regex_match(line, match, wordPattern))
            {
                ++wordCount;

                if (wordCount == 5)
                {
                    modulatorLabel = match[1].str();
                    break;
                }

                continue;
            }

            // Blank lines and comments are allowed inside the pointer table.
            const std::size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos)
                continue;

            // The pointer table is a consecutive block of .WORD entries.
            readingPointerTable = false;
            break;
        }
    }

    // A zero or missing fifth entry means there is no Modulator table.
    if (modulatorLabel.empty() || modulatorLabel == "0")
        return false;

    const std::string targetLabel = asmLabelKey(modulatorLabel);
    bool insideModulatorSection = false;

    auto collectModulatorSet =
        [&modulatorSets](const std::string& sourceLine)
        {
            std::string instruction = sourceLine;

            const std::size_t commentPosition = instruction.find(';');
            if (commentPosition != std::string::npos)
                instruction.erase(commentPosition);

            const std::size_t first =
                instruction.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
                return;

            const std::size_t last =
                instruction.find_last_not_of(" \t\r\n");
            instruction = instruction.substr(first, last - first + 1);

            if (std::regex_search(instruction, modulatorSetPattern))
                modulatorSets.push_back(instruction);
        };

    std::istringstream input(content);
    std::string line;

    while (std::getline(input, line))
    {
        std::string sourceLine = line;

        const std::size_t commentPosition = sourceLine.find(';');
        if (commentPosition != std::string::npos)
            sourceLine.erase(commentPosition);

        std::smatch labelMatch;

        if (std::regex_match(sourceLine, labelMatch, labelPattern))
        {
            const std::string currentLabel =
                asmLabelKey(labelMatch[1].str());

            if (!insideModulatorSection)
            {
                if (currentLabel != targetLabel)
                    continue;

                insideModulatorSection = true;

                // Also support an instruction on the same line as its label.
                collectModulatorSet(labelMatch[2].str());
                continue;
            }

            // A Standard Label starts a new section. Do not read its contents.
            break;
        }

        if (insideModulatorSection)
            collectModulatorSet(sourceLine);
    }

    return insideModulatorSection;
}

// Parse one complete modulator_set instruction into six parameters.
// The ranges match validateModulatorMacros() in AsmValidation.cpp.
bool parseModulatorSetInstruction(
    const std::string& instruction,
    ModulatorSet& result,
    std::string& error)
{
    static const std::regex modulatorSetPattern(
        R"(^\s*modulator_set\b)",
        std::regex_constants::icase);

    std::string line = instruction;

    // Remove ASM comments.
    const size_t commentPosition = line.find(';');
    if (commentPosition != std::string::npos)
        line.erase(commentPosition);

    std::smatch match;

    if (!std::regex_search(line, match, modulatorSetPattern))
    {
        error = "Invalid modulator_set instruction.";
        return false;
    }

    std::string arguments =
        line.substr(static_cast<size_t>(match.length()));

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
            params.push_back(trim(arguments.substr(start)));
            break;
        }

        params.push_back(
            trim(arguments.substr(start, comma - start)));

        start = comma + 1;
    }

    if (params.size() != 6)
    {
        error =
            "Invalid modulator_set parameter count. "
            "Expected exactly 6 parameters.";
        return false;
    }

    ModulatorSet parsed{};

    // Parameters 1-3: Timer change rate, direction change count,
    // and frame rate.
    static const int numericIndices[] = { 0, 1, 2, 4, 5 };
    static const int maxValues[] = { 7, 31, 255, 0, 15, 127 };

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
            error =
                "Invalid parameter " +
                std::to_string(index + 1) +
                " in modulator_set. Expected a non-negative integer.";
            return false;
        }

        int number = 0;

        if (!parseSafeInteger(
            value,
            0,
            maxValues[index],
            number))
        {
            error =
                "Parameter " +
                std::to_string(index + 1) +
                " in modulator_set is out of range (0-" +
                std::to_string(maxValues[index]) + ").";
            return false;
        }

        switch (index)
        {
        case 0:
            parsed.timerChangeRate = number;
            break;

        case 1:
            parsed.directionChangeCount = number;
            break;

        case 2:
            parsed.frameRate = number;
            break;

        case 4:
            parsed.envelopeAmount = number;
            break;

        case 5:
            parsed.envelopeInterval = number;
            break;
        }
    }

    // Parameter 4: volume envelope type.
    parsed.envelopeType = params[3];

    std::string normalizedType = parsed.envelopeType;

    std::transform(
        normalizedType.begin(),
        normalizedType.end(),
        normalizedType.begin(),
        [](unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });

    if (normalizedType != "volume_decay" &&
        normalizedType != "volume_attack")
    {
        error =
            "Invalid parameter 4 in modulator_set. "
            "Only volume_decay or volume_attack is allowed.";
        return false;
    }

    result = parsed;
    error.clear();
    return true;
}