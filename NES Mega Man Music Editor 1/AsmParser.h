#ifndef ASM_PARSER_H
#define ASM_PARSER_H

#include <string>
#include <array>
#include <vector>
#include "PianoRoll.h"
extern std::string g_parseAsmErrorMessage;
// Returns the ASM labels assigned to the four music_header channel slots.
std::array<std::string, 4> getMusicHeaderChannelLabels(
    const std::string& content);

// Returns the enabled state of the four music_header channel slots.
std::array<bool, 4> getMusicHeaderChannelEnabled(
    const std::string& content);
// Parse ASM music directives into independent channel timelines.
bool parseAsmNotes(const std::string& content, std::vector<PianoRollNote>& notes);
// Validate that channel labels referenced by the music_test pointer table exist.
// A .WORD 0 entry represents an unused channel and is skipped.
bool validateChannelLabelDefinitions(
    const std::string& content,
    std::vector<std::string>& errors);

// Validate duration values used by note directives.
// Only 2, 4, 8, 16, 32, and 64 are allowed.
bool validateNoteDurations(
    const std::string& content,
    std::vector<std::string>& errors);

// Validate volume_envelope directive parameters.
// Type: volume_attack or volume_decay.
// Value: 0-15. Interval: 0-127.
bool validateVolumeEnvelopes(
    const std::string& content,
    std::vector<std::string>& errors);
// Validate macros used in the music_header modulator section.
// Only modulator_set is allowed. Its parameters are ignored.
bool validateModulatorMacros(
    const std::string& content,
    std::vector<std::string>& errors);

// Validate the four channel labels referenced by music_header.
// The fifth .WORD entry (modulator) is intentionally ignored.
bool validateChannelLabelDefinitions(
    const std::string& content,
    std::vector<std::string>& errors);

bool validateLoops(
    const std::string& content,
    std::vector<std::string>& errors);
bool validateTempoDurationCompatibility(
    const std::string& content,
    std::vector<std::string>& errors,
    std::vector<std::string>& warnings);
#endif // ASM_PARSER_H
