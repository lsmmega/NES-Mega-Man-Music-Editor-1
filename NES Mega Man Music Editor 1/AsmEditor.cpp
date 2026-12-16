#include "AsmEditor.h"
#include "AsmEditorInternal.h"
#include "NoteDifferenceReport.h"
#include "StatusBar.h"
#include "AsmParser.h"
#include "AsmParserInternal.h"
#include "PianoRoll.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace AsmEditorInternal
{
// Valid ASM labels contain only ASCII letters, digits and underscores.
// The first character must be a letter or underscore.
static bool isValidAsmWordLabel(const std::string& name)
{
    if (name.empty())
        return false;

    const auto isLetterOrUnderscore = [](unsigned char c)
    {
        return (c >= 'A' && c <= 'Z') ||
               (c >= 'a' && c <= 'z') ||
               c == '_';
    };

    const auto isLetterDigitOrUnderscore = [&](unsigned char c)
    {
        return isLetterOrUnderscore(c) ||
               (c >= '0' && c <= '9');
    };

    if (!isLetterOrUnderscore(
            static_cast<unsigned char>(name[0])))
        return false;

    for (const unsigned char c : name)
    {
        if (!isLetterDigitOrUnderscore(c))
            return false;
    }

    return true;
}

// A name consisting entirely of a decimal number in 0..65535 is forbidden.
static bool isForbiddenWordLabelDecimal(const std::string& name)
{
    if (name.empty())
        return false;

    unsigned int number = 0;
    for (const unsigned char c : name)
    {
        if (!std::isdigit(c))
            return false;

        number = number * 10u + static_cast<unsigned int>(c - '0');
        if (number > 65535u)
            return false;
    }

    return true;
}

// Validate the supported argument values for music directives.
// This is called both when opening an ASM file and when reloading the preview.
bool validateMusicDirectives(const std::string& content, std::string& error)
{
    static const std::regex directivePattern(
        R"(^\s*(note|base_note|rest|noise_note|duty_cycle|noise_duty_cycle|volume|pitch_envelope|triangle_note_length|modulator|tempo|number_of_note_tied)\b(.*)$)");
    static const std::regex noteArgumentsPattern(
        R"(^\s+(\S+)\s*,\s*(\S+)\s*$)");
    // Valid note names:
    //   A-G followed by '_' and octave 0-7
    //   D, E, G, A, B followed by lowercase 'b' and octave 0-7
    static const std::regex validNoteNamePattern(
        R"((?:[A-G]_[0-7]|[DEGAB]b[0-7]))"
    );
    static const std::regex noiseNoteArgumentsPattern(
        R"(^\s*(\d+)\s*,\s*(\S+)\s*$)");
    static const std::regex singleArgumentPattern(
        R"(^\s+(\S+)\s*$)");
    static const std::vector<std::string> validDurations = {
        "2", "4", "8", "16", "32", "64"
    };

    std::istringstream input(content);
    std::string line;
    int lineNumber = 0;

    while (std::getline(input, line))
    {
        ++lineNumber;
        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);
        // Remove Windows carriage return from CRLF line endings.
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        // Remove leading whitespace before identifying the directive.
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos)
            continue;
        line.erase(0, first);

    std::smatch directiveMatch;
    std::string directive;
    std::string arguments;

    if (line.compare(0, 10, "noise_note") == 0 &&
        (line.size() == 10 ||
         std::isspace(static_cast<unsigned char>(line[10]))))
    {
        directive = "noise_note";
        arguments = line.substr(10);
    }

    else if (line.compare(0, 9, "base_note") == 0 &&
        (line.size() == 9 ||
            std::isspace(static_cast<unsigned char>(line[9]))))
    {
        directive = "base_note";
        arguments = line.substr(9);
    }
    else if (line.compare(0, 4, "note") == 0 &&
             (line.size() == 4 ||
              std::isspace(static_cast<unsigned char>(line[4]))))
    {
        directive = "note";
        arguments = line.substr(4);
    }
    else
    {
        const bool directiveMatched =
            std::regex_match(line, directiveMatch, directivePattern);

        if (!directiveMatched)
        {
            // Detect known directives with incorrect capitalization.
            // Only inspect the first token to avoid matching ASM operands
            // or unrelated identifiers.
            const auto tokenEnd = line.find_first_of(" \t\r");
            const std::string token = line.substr(0, tokenEnd);
            std::string normalizedToken = token;

            std::transform(
                normalizedToken.begin(),
                normalizedToken.end(),
                normalizedToken.begin(),
                [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });

            static const std::vector<std::string> knownDirectives = {
                "note",
                "base_note",
                "rest",
                "noise_note",
                "duty_cycle",
                "noise_duty_cycle",
                "volume",
                "pitch_envelope",
                "triangle_note_length",
                "modulator",
                "tempo",
                "number_of_note_tied"
            };

            if (normalizedToken != token &&
                std::find(
                    knownDirectives.begin(),
                    knownDirectives.end(),
                    normalizedToken) != knownDirectives.end())
            {
                error = "Line " + std::to_string(lineNumber) +
                    ": Invalid directive capitalization '" +
                    token +
                    "'. Directive names must use lowercase.";
                return false;
            }

            continue;
        }
        directive = directiveMatch[1].str();
        arguments = directiveMatch[2].str();
    }

        std::smatch argumentMatch;
        if (directive == "base_note")
        {
            if (!std::regex_match(arguments, argumentMatch,
                singleArgumentPattern))
            {
                error = "Line " + std::to_string(lineNumber) +
                    ": Invalid base_note syntax or missing note name.";
                return false;
            }

            const std::string noteName = argumentMatch[1].str();

            // Require an exact match for the entire note name.
            static const std::regex validBaseNotePattern(
                R"(^(?:[A-G]_[0-7]|[DEGAB]b[0-7])$)"
            );

            const bool validNote =
                std::regex_match(noteName, validBaseNotePattern);

            if (!validNote)
            {
                error = "Line " + std::to_string(lineNumber) +
                    ": Invalid base_note value '" + noteName +
                    "'. Expected note name (e.g. C_4 or Db4).";
                return false;
            }

            continue;
        }
        if (directive == "note" || directive == "rest" ||
            directive == "noise_note")
        {
            const bool isNoiseNote = directive == "noise_note";
            const bool validSyntax = isNoiseNote
                ? std::regex_match(arguments, argumentMatch, noiseNoteArgumentsPattern)
                : directive == "note"
                    ? std::regex_match(arguments, argumentMatch, noteArgumentsPattern)
                    : std::regex_match(arguments, argumentMatch, singleArgumentPattern);

            if (!validSyntax)
            {
                error = "Line " + std::to_string(lineNumber) +
                    ": Invalid " + directive + " syntax or missing duration.";
                return false;
            }

            if (directive == "note")
            {
                const std::string noteName = argumentMatch[1].str();
                const std::string duration = argumentMatch[2].str();

                const bool validValue =
                    std::regex_match(noteName, validNoteNamePattern);

                const bool validDuration =
                    std::find(validDurations.begin(), validDurations.end(), duration)
                    != validDurations.end();

                if (!validValue || !validDuration)
                {
                    error = "Line " + std::to_string(lineNumber) +
                        ": Invalid note parameters '" + noteName + ", " +
                        duration + "'. Expected note name (e.g. C_4 or Db4) " +
                        "and duration 2, 4, 8, 16, 32, or 64.";
                    return false;
                }
            }

            if (isNoiseNote)
            {
                const std::string value = argumentMatch[1].str();
                const std::string duration = argumentMatch[2].str();

                static const std::regex validNoiseNoteValuePattern(
                    R"((?:[0-9]|1[0-5]))");

                const bool validValue =
                    std::regex_match(value, validNoiseNoteValuePattern);

                const bool validDuration =
                    std::find(validDurations.begin(), validDurations.end(), duration)
                    != validDurations.end();
                if (!validValue || !validDuration)
                {
                    error = "Line " + std::to_string(lineNumber) +
                        ": Invalid noise_note parameters '" + value + ", " +
                        duration + "'. Expected value 0-15 and duration 2, 4, 8, 16, 32, or 64.";
                    return false;
                }

                continue;
            }

            const std::string duration =
                directive == "note" ? argumentMatch[2].str() : argumentMatch[1].str();
            if (std::find(validDurations.begin(), validDurations.end(), duration) ==
                validDurations.end())
            {
                error = "Line " + std::to_string(lineNumber) + ": Invalid " +
                    directive + " duration '" + duration +
                    "'. Allowed values: 2, 4, 8, 16, 32, 64.";
                return false;
            }
            continue;
        }

        if (!std::regex_match(arguments, argumentMatch, singleArgumentPattern))
        {
            error = "Line " + std::to_string(lineNumber) +
                ": Invalid " + directive + " syntax or missing value.";
            return false;
        }

        const std::string value = argumentMatch[1].str();
        bool validValue = false;

        if (directive == "duty_cycle")
        {
            validValue = std::regex_match(value, std::regex(R"([0-3])"));
        }
        else if (directive == "noise_duty_cycle")
        {
            validValue = std::regex_match(value, std::regex(R"([0-1])"));
        }
        else if (directive == "volume")
        {
            static const std::regex validVolumePattern(R"(^(?:[1-9]|1[0-5])$)");
            validValue = std::regex_match(value, validVolumePattern);
        }
        else if (directive == "pitch_envelope" ||
                 directive == "triangle_note_length")
        {
            static const std::regex validHexBytePattern(R"(\$[0-9A-Fa-f]{2})");
            validValue = std::regex_match(value, validHexBytePattern);
        }
        else if (directive == "modulator")
        {
            static const std::regex validModulatorPattern(R"((?:[0-9]|[1-5][0-9]|6[0-3]))");
            validValue = std::regex_match(value, validModulatorPattern);
        }
        else if (directive == "tempo")
        {
            static const std::regex validTempoPattern(R"((?:[1-9]|[1-9][0-9]|1[0-9]{2}|2[0-4][0-9]|25[0-5]))");
            validValue = std::regex_match(value, validTempoPattern);
        }
        else if (directive == "number_of_note_tied")
        {
            static const std::regex validNumberOfNoteTiedPattern(R"([1-8])");
            validValue = std::regex_match(value, validNumberOfNoteTiedPattern);
        }
        if (!validValue)
        {
        const std::string allowedValues =
        directive == "duty_cycle" ? "0-3." :
        directive == "noise_duty_cycle" ? "0-1." :
        directive == "volume" ? "1-15." :
        (directive == "pitch_envelope" ||
         directive == "triangle_note_length") ? "$00-$FF." :
        directive == "tempo" ? "1-255." :
        directive == "number_of_note_tied" ? "1-8." :
        "0-63.";

            error = "Line " + std::to_string(lineNumber) + ": Invalid " +
            directive + " value '" + value + "'. Allowed values: " +
            allowedValues;
            return false;
        }
    }

    error.clear();
    return true;
}

// Validate labels following .WORD directives.
// ".WORD 0" is the only allowed numeric exception.
bool isValidWordLabelFromAsm(const std::string& content)
{
    static const std::regex wordPattern(
        R"(^\s*\.WORD\s+([^\s,;]+))",
        std::regex_constants::icase);

    std::istringstream input(content);
    std::string line;

    while (std::getline(input, line))
    {
        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        std::smatch match;
        if (!std::regex_search(line, match, wordPattern))
            continue;

        const std::string label = match[1].str();

        if (label == "0")
            continue;

        if (isForbiddenWordLabelDecimal(label) ||
            !isValidAsmWordLabel(label))
        {
            return false;
        }
    }

    return true;
}
// Shared semantic validation for ASM content loaded into
// or refreshed in the Piano Roll.
// Document metadata is checked separately when opening a file.
bool validateAsmForPianoRoll(
    const std::string& content,
    std::string& error,
    std::vector<std::string>& warnings)

{
    error.clear();
    warnings.clear();

    if (!isValidWordLabelFromAsm(content))
    {
        error = "ASM .WORD directive contains an illegal label "
            "or forbidden numeric value.";
        return false;
    }
    if (!validateMusicDirectives(content, error))
        return false;

    if (!validatePulseChannelMacros(content, error))
    {
        error = "Macro Whitelist validation failed:\n" + error;
        return false;
    }

    std::vector<std::string> errors;

    if (!validateChannelLabelDefinitions(content, errors))
    {
        error = "Channel Label validation failed:\n";
        for (const auto& item : errors)
            error += item + "\n";
        return false;
    }

    errors.clear();

    if (!validateModulatorMacros(content, errors))
    {
        error = "Modulator Macro Whitelist validation failed:\n";
        for (const auto& item : errors)
            error += item + "\n";
        return false;
    }

    errors.clear();

    if (!validateTempoDurationCompatibility(
        content, errors, warnings))
    {
        error = "Tempo/Duration validation failed:\n";
        for (const auto& item : errors)
            error += item + "\n";
        return false;
    }

    errors.clear();

    if (!validateVolumeEnvelopes(content, errors))
    {
        error = "Volume Envelope validation failed:\n";
        for (const auto& item : errors)
            error += item + "\n";
        return false;
    }

    errors.clear();

    if (!validateLoops(content, errors))
    {
        error = "Loop validation failed:\n";
        for (const auto& item : errors)
            error += item + "\n";
        return false;
    }
    if (!validateChannelEndMarkers(content, errors))
    {
        error = "Channel end-marker validation failed:\n";
        for (const auto& item : errors)
            error += item + "\n";
        return false;
    }

    if (!validateBaseNoteDifferences(content, error))
    {
        error = "Base/Note Difference validation failed:\n" + error;
        return false;
    }

    error.clear();
    return true;
}

bool prepareAsmForPianoRoll(
    const std::string& content,
    std::vector<PianoRollNote>& notes,
    std::string& error,
    std::vector<std::string>& warnings)
{
    error.clear();
    warnings.clear();

    // Perform the complete semantic validation before parsing.
    std::string validationError;
    if (!validateAsmForPianoRoll(
            content,
            validationError,
            warnings))
    {
        error = "ASM validation failed:\n" + validationError;
        return false;
    }

    // Parse into a temporary result. Do not modify the caller's notes
    // unless the complete parse succeeds.
    std::vector<PianoRollNote> parsedNotes;
    g_parseAsmErrorMessage.clear();

    if (!parseAsmNotes(content, parsedNotes))
    {
        const std::string parseError =
            g_parseAsmErrorMessage.empty()
            ? "Unknown parsing error."
            : g_parseAsmErrorMessage;

        error = "ASM Parsing failed:\n" + parseError;
        return false;
    }

    int virtualChannelCount[5] = {};

    for (const auto& n : parsedNotes)
    {
        if (n.isVirtual &&
            n.channel >= 1 &&
            n.channel <= 4 &&
            !n.isRest &&
            !n.isTempoMarker &&
            !n.isCommandMarker &&
            !n.isLoopPoint &&
            n.duration > 0)
        {
            ++virtualChannelCount[n.channel];
        }
    }
    notes.swap(parsedNotes);
    error.clear();
    return true;
}

void updateStatusFilename(AsmEditorContext* context)
{
    if (!context || !context->statusBar) return;
    const std::string& path = context->currentPath;
    const std::string::size_type slash = path.find_last_of("/\\");
    context->statusBar->setFilename(
        path.empty() ? std::string() : path.substr(slash == std::string::npos ? 0 : slash + 1));
}
// Convert a supported ASM note name into its semitone key.
// C_0 = 0, C_1 = 12, ..., B_7 = 95.
// Calculate one complete timeline pass from the parsed notes and tempo markers.
// The timeline is measured in pixels: 96 pixels per beat and four beats per measure.
double calculateMediaDuration(const std::vector<PianoRollNote>& notes)
{
    constexpr double PIXELS_PER_BEAT = 96.0;
    constexpr double NES_FRAME_RATE = 60.0988;
    constexpr int MEASURE_WIDTH = 384;

    int end = 0;
    std::vector<PianoRollNote> tempoMarkers;
    for (const auto& note : notes) {
        if (note.isTempoMarker) {
            if (note.tempoValue > 0 && note.startBeat >= 0)
                tempoMarkers.push_back(note);
        } else if (note.startBeat >= 0 && note.duration > 0) {
            end = (std::max)(end, note.startBeat + note.duration);
        }
    }


    const int playbackEnd = end > 0
        ? ((end + MEASURE_WIDTH - 1) / MEASURE_WIDTH) * MEASURE_WIDTH
        : 0;
    if (playbackEnd <= 0)
        return 0.0;

    std::stable_sort(tempoMarkers.begin(), tempoMarkers.end(),
        [](const PianoRollNote& a, const PianoRollNote& b) {
            return a.startBeat < b.startBeat;
        });
    // A timeline duration cannot be calculated without a Tempo marker
    // at the beginning. File validation is responsible for rejecting
    // ASM files that do not provide a valid Tempo.
    if (tempoMarkers.empty() || tempoMarkers.front().startBeat > 0)
        return 0.0;

    double seconds = 0.0;
    int segmentStart = 0;
    int tempo = 0;
    std::size_t i = 0;
    while (i < tempoMarkers.size() && tempoMarkers[i].startBeat < playbackEnd) {
        const int markerPosition = (std::max)(segmentStart, tempoMarkers[i].startBeat);
        if (markerPosition > segmentStart && tempo > 0)
            seconds += (markerPosition - segmentStart) *
                (4.0 * static_cast<double>(tempo)) /
                (PIXELS_PER_BEAT * NES_FRAME_RATE);

        // Apply all markers at this timeline position. The final marker value
        // wins, matching the playback tick's latest-marker selection behavior.
        const int actualPosition = tempoMarkers[i].startBeat;
        while (i < tempoMarkers.size() && tempoMarkers[i].startBeat == actualPosition) {
            tempo = tempoMarkers[i].tempoValue;
            ++i;
        }
        segmentStart = markerPosition;
    }
    if (playbackEnd > segmentStart && tempo > 0)
        seconds += (playbackEnd - segmentStart) *
            (4.0 * static_cast<double>(tempo)) /
            (PIXELS_PER_BEAT * NES_FRAME_RATE);
    return seconds;
}
}


// Read an ASM source file into memory. Kept in the editor module so file
// loading and editor operations live together in AsmEditor.cpp.
bool readAsmFile(
    const char* path,
    std::string& content,
    std::string& error)
{
    content.clear();
    error.clear();

    if (path == nullptr || path[0] == '\0')
    {
        error = "File path is empty";
        return false;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
        error = "Failed to open file";
        return false;
    }

    std::ostringstream stream;
    stream << file.rdbuf();

    if (file.bad())
    {
        error = "Error occurred while reading file";
        return false;
    }

    content = stream.str();
    return true;
}

// Enable the ASM text editor only when a file is loaded or a new untitled
// document has explicitly been created.
static void setAsmTextEditorMenuEnabled(AsmEditorContext* context, bool enabled)
{
    if (!context || !context->menuBar)
        return;
    const int itemIndex = context->menuBar->find_index("Edit/Text Editor");
    if (itemIndex < 0)
        return;
    context->menuBar->mode(itemIndex, enabled ? 0 : FL_MENU_INACTIVE);
    context->menuBar->redraw();
}

// Disable menu choices for channels whose pointer-table entry is .WORD 0.
// The first four entries in music_test correspond to Pulse 1, Pulse 2,
// Triangle and Noise respectively.
void updateChannelMenuAvailability(AsmEditorContext* context, const std::string& content)
{
    if (!context) return;
    // Channel visibility controls are unavailable until a document exists.
    // This also keeps them disabled at startup and after File > Close.
    bool available[4] = { true, true, true, true };
    if (!context->hasDocument || content.empty())
    {
        for (int i = 0; i < 4; ++i)
        {
            context->channelAvailable[i] = false;
            context->selectedChannel = -1;
            const char* paths[] = {
                "Edit/Channel/Pulse 1", "Edit/Channel/Pulse 2",
                "Edit/Channel/Triangle", "Edit/Channel/Noise"
            };
            if (context->menuBar)
            {
                const int index = context->menuBar->find_index(paths[i]);
                if (index >= 0)
                    context->menuBar->mode(index, FL_MENU_RADIO | FL_MENU_INACTIVE);
            }
            if (context->roll)
                context->roll->setSelectedChannel(-1);
        }
        if (context->menuBar) context->menuBar->redraw();
        return;
    }

    const std::regex musicTestPattern(R"(^\s*music_test\s*:\s*(?:;.*)?$)", std::regex_constants::icase);
    const std::regex musicHeaderPattern(
        R"(^\s*music_header\b)",
        std::regex_constants::icase);
    const std::regex wordPattern(R"(^\s*\.WORD\s+([^\s,;]+))", std::regex_constants::icase);
    std::istringstream input(content);
    std::string line;
    bool inTable = false;
    int slot = 0;
    bool foundTable = false;
    while (std::getline(input, line))
    {
        std::smatch match;
        if (std::regex_search(line, match, musicTestPattern) ||
            std::regex_search(line, match, musicHeaderPattern))
        {
            inTable = true;
            foundTable = true;
            slot = 0;
            continue;
        }
        if (!inTable) continue;
        if (std::regex_search(line, match, wordPattern))
        {
            if (slot < 4)
            {
                std::string target = match[1].str();
                std::transform(target.begin(), target.end(), target.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                available[slot] = (target != "0");
            }
            ++slot;
            continue;
        }
        if (line.find_first_not_of(" \t\r") != std::string::npos && line.find(';') != line.find_first_not_of(" \t\r"))
            inTable = false;
    }
    // Without a recognizable pointer table, leave all channels selectable.
    if (!foundTable) for (int i = 0; i < 4; ++i) available[i] = true;
    if (context->selectedChannel >= 0 && !available[context->selectedChannel])
        context->selectedChannel = -1;

    for (int i = 0; i < 4; ++i)
    {
        context->channelAvailable[i] = available[i];
        if (!available[i] && context->selectedChannel == i)
            context->selectedChannel = -1;
        const char* paths[] = {
            "Edit/Channel/Pulse 1", "Edit/Channel/Pulse 2",
            "Edit/Channel/Triangle", "Edit/Channel/Noise"
        };
        if (context->menuBar)
        {
            const int index = context->menuBar->find_index(paths[i]);
            if (index >= 0)
            {
                int flags = FL_MENU_RADIO;
                if (context->selectedChannel == i) flags |= FL_MENU_VALUE;
                if (!available[i]) flags |= FL_MENU_INACTIVE;
                context->menuBar->mode(index, flags);
            }
        }
    }
    if (context->roll) context->roll->setSelectedChannel(context->selectedChannel < 0 ? -1 : context->selectedChannel + 1);
    if (context->menuBar) context->menuBar->redraw();
}

// Enable document-specific File commands only while a document is active.
void updateDocumentMenuState(AsmEditorContext* context)
{
    if (!context || !context->menuBar)
        return;

    const char* fileItems[] = {
        "File/Close",
        "File/Save",
        "File/Save As..."
    };
    for (const char* item : fileItems)
    {
        const int index = context->menuBar->find_index(item);
        if (index >= 0)
            context->menuBar->mode(index, context->hasDocument ? 0 : FL_MENU_INACTIVE);
    }

    // On document open, reset the Play menu to its idle state:
    // Play enabled; Pause and Stop disabled. Runtime transitions are handled
    // by PlaybackController after Play/Pause/Stop actions.
    const char* playItems[] = { "Play/Play", "Play/Pause", "Play/Stop" };
    for (int i = 0; i < 3; ++i)
    {
        const int index = context->menuBar->find_index(playItems[i]);
        if (index >= 0)
        {
            const bool enabled = context->hasDocument && i == 0;
            context->menuBar->mode(index, enabled ? 0 : FL_MENU_INACTIVE);
        }
    }

    setAsmTextEditorMenuEnabled(context, context->hasDocument);
    context->menuBar->redraw();
}
