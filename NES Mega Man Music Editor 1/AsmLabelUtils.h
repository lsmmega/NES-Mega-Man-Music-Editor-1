#pragma once
#ifndef ASM_LABEL_UTILS_H
#define ASM_LABEL_UTILS_H

#include <algorithm>
#include <cctype>
#include <string>

// ASM label matching is case-sensitive.
// Preserve the original spelling for lookup and duplicate detection.
inline std::string asmLabelKey(const std::string& label)
{
    return label;
}

#endif // ASM_LABEL_UTILS_H