#pragma once

#include <string>
#include <vector>

#include "PianoRoll.h"

struct AsmEditorContext;

namespace AsmEditorInternal
{
bool validateMusicDirectives(const std::string& content, std::string& error);
bool isValidWordLabelFromAsm(const std::string& content);
bool validateAsmForPianoRoll(
    const std::string& content,
    std::string& error,
    std::vector<std::string>& warnings);
bool prepareAsmForPianoRoll(
    const std::string& content,
    std::vector<PianoRollNote>& notes,
    std::string& error,
    std::vector<std::string>& warnings);
void updateStatusFilename(AsmEditorContext* context);
double calculateMediaDuration(const std::vector<PianoRollNote>& notes);
}
