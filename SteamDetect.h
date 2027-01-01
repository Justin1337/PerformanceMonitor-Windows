#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct SteamGame
{
    uint32_t     appId = 0;
    std::wstring name;
    std::wstring installDir;
    std::wstring exePath;    // Best candidate, empty if none found.
    std::wstring displayName;
    std::wstring launcher;
    std::vector<std::wstring> candidates; // Absolute paths pending user confirmation.
};

std::vector<SteamGame> SteamDetectInstalledGames();
// Read-only discovery. Only Steam entries have a nonzero appId.
std::vector<SteamGame> DetectInstalledGames();
