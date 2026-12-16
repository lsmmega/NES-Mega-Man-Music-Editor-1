#pragma once

#ifndef ASM_PARSER_INTERNAL_H
#define ASM_PARSER_INTERNAL_H

#include "AsmParser.h"
#include <cstddef>
#include <string>
#include <vector>
#include <unordered_map>

// Internal channel table information.
struct MusicTestChannelInfo
{
    bool hasTable = false;

    std::vector<bool> channelEnabled = {
        false, true, true, true, true
    };

    std::unordered_map<std::string, std::vector<int>> channelForLabel;
};

// Channel table helpers.
MusicTestChannelInfo parseMusicHeaderChannelTable(
    const std::string& content);

std::string normalizeChannelLabels(
    const std::string& content,
    std::vector<std::size_t>* sourceLineNumbers = nullptr);
// Validate that every active audio channel has a legal end marker.
bool validateChannelEndMarkers(
    const std::string& content,
    std::vector<std::string>& errors);

// Loop expansion.
bool expandCheapLocalLoops(
    const std::string& content,
    std::string& output,
    std::string& error,
    std::vector<std::size_t>* sourceLineNumbers = nullptr);

// Modulator helpers.
bool parseModulatorSetTable(
    const std::string& content,
    std::vector<std::string>& modulatorSets);

bool parseModulatorSetInstruction(
    const std::string& instruction,
    ModulatorSet& result,
    std::string& error);

#endif
