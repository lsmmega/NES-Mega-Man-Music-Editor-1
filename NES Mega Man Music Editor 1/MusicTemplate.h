#pragma once
#include <string>
struct AsmEditorContext;

// Opens the dialog used to configure and create a new music ASM template.
void showMusicOptionDialog(AsmEditorContext* context);

// Returns false if the ASM music title contains forbidden characters.
bool isValidMusicTitleFromAsm(const std::string & content);
