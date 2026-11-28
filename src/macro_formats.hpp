#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace MacroFormats {

struct ParsedInput {
    uint32_t frame = 0;
    int button = 1;
    bool player2 = false;
    bool down = false;
};

struct ParsedFrameFix {
    int frame = 0;
    float p1x = 0.f;
    float p1y = 0.f;
    float p1rot = 0.f;
    bool p1rotate = true;
    float p2x = 0.f;
    float p2y = 0.f;
    float p2rot = 0.f;
    bool p2rotate = true;
};

struct ParsedMacro {
    std::string author = "N/A";
    std::string description = "N/A";
    float duration = 0.f;
    float gameVersion = 2.2091f;
    float version = 1.0f;
    float framerate = 240.f;
    int seed = 0;
    int coins = 0;
    bool ldm = false;
    std::string botName = "xdBot";
    std::string botVersion = "v2.8.0";
    uint32_t levelId = 0;
    std::string levelName;
    bool xdBotMacro = false;

    std::string detectedFormat;
    std::vector<std::string> warnings;
    std::vector<ParsedInput> inputs;
    std::vector<ParsedFrameFix> frameFixes;
};

std::vector<std::string> const& supportedExtensions();
bool isSupportedMacroFile(std::filesystem::path const& path);
std::string cleanMacroStem(std::filesystem::path const& path);

bool inflateDeflateStream(
    std::vector<uint8_t> const& compressed,
    std::vector<uint8_t>& out,
    std::string& error
);

bool importBytes(
    std::vector<uint8_t> const& data,
    std::filesystem::path const& hintPath,
    ParsedMacro& out,
    std::string& error
);

bool importFile(
    std::filesystem::path const& path,
    ParsedMacro& out,
    std::string& error
);

std::vector<uint8_t> exportGDR2(
    ParsedMacro const& macro,
    bool platformerMode = false
);

} // namespace MacroFormats
