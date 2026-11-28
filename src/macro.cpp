#include "includes.hpp"
#include "macro_formats.hpp"
#include "ui/record_layer.hpp"
#include "ui/game_ui.hpp"

#include <Geode/modify/PlayLayer.hpp>

void Macro::recordAction(int frame, int button, bool player2, bool hold) {
    PlayLayer* pl = PlayLayer::get();
    if (!pl) return;

    auto& g = Global::get();

    if (g.macro.inputs.empty())
        Macro::updateInfo(pl);

    if (g.tpsEnabled) g.macro.framerate = g.tps;

    if (Macro::flipControls())
      player2 = !player2;

    g.macro.inputs.push_back(input(frame, button, player2, hold));
}

void Macro::recordFrameFix(int frame, PlayerObject* p1, PlayerObject* p2) {
    float p1Rotation = p1->getRotation();
    float p2Rotation = p2->getRotation();

    while (p1Rotation < 0 || p1Rotation > 360)
      p1Rotation += p1Rotation < 0 ? 360.f : -360.f;
    
    while (p2Rotation < 0 || p2Rotation > 360)
      p2Rotation += p2Rotation < 0 ? 360.f : -360.f;

    Global::get().macro.frameFixes.push_back({
      frame,
      { p1->getPosition(), p1Rotation },
      { p2->getPosition(), p2Rotation }
    });
}

bool Macro::flipControls() {
    PlayLayer* pl = PlayLayer::get();
    if (!pl) return GameManager::get()->getGameVariable("0010");

    return pl->m_levelSettings->m_platformerMode ? false : GameManager::get()->getGameVariable("0010");
}

void Macro::autoSave(GJGameLevel* level, int number) {
    if (!level) level = PlayLayer::get() != nullptr ? PlayLayer::get()->m_level : nullptr;
    if (!level) return;

    std::string levelname = level->m_levelName;
    std::filesystem::path autoSavesPath = Mod::get()->getSettingValue<asp::fs::Path>("autosaves_folder").toStdPath().unwrapOr(std::filesystem::path{});
    std::filesystem::path path = autoSavesPath / fmt::format("autosave_{}_{}", levelname, number);

    if (!std::filesystem::exists(autoSavesPath)) return;

    std::string username = GJAccountManager::sharedState() != nullptr ? GJAccountManager::sharedState()->m_username : "";
    int result = Macro::save(username, fmt::format("AutoSave {} in level {}", number, levelname), path.string());

    if (result != 0)
        log::debug("Failed to autosave macro. ID: {}. Path: {}", result, path);
}

void Macro::tryAutosave(GJGameLevel* level, CheckpointObject* cp) {
    auto& g = Global::get();

    if (g.state != state::recording) return;
    if (!g.autosaveEnabled) return;
    if (!g.checkpoints.contains(cp)) return;
    if (g.checkpoints[cp].frame < g.lastAutoSaveFrame) return;

    std::filesystem::path autoSavesPath = g.mod->getSettingValue<asp::fs::Path>("autosaves_folder").toStdPath().unwrapOr(std::filesystem::path{});

    if (!std::filesystem::exists(autoSavesPath))
        return log::debug("Failed to access auto saves path.");

    std::string levelname = level->m_levelName;
    std::filesystem::path path = autoSavesPath / fmt::format("autosave_{}_{}", levelname, g.currentSession);
    std::error_code ec;
    std::filesystem::remove(path.string() + ".gdr", ec); // Remove previous save
    if (ec) log::warn("Failed to remove previous autosave");

    autoSave(level, g.currentSession);

}

void Macro::updateInfo(PlayLayer* pl) {
    if (!pl) return;

    auto& g = Global::get();

    GJGameLevel* level = pl->m_level;
    if (level->m_lowDetailModeToggled != g.macro.ldm)
        g.macro.ldm = level->m_lowDetailModeToggled;

    int id = level->m_levelID.value();
    if (id != g.macro.levelInfo.id)
        g.macro.levelInfo.id = id;

    std::string name = level->m_levelName;
    if (name != g.macro.levelInfo.name)
        g.macro.levelInfo.name = name;

    std::string author = GJAccountManager::sharedState()->m_username;
    if (g.macro.author != author)
        g.macro.author = author;

    if (g.macro.author == "")
        g.macro.author = "N/A";

    g.macro.botInfo.name = "xdBot";
    g.macro.botInfo.version = xdBotVersion;
    g.macro.xdBotMacro = true;
}

void Macro::updateTPS() {
    auto& g = Global::get();

    if (g.state != state::none && !g.macro.inputs.empty()) {
        g.previousTpsEnabled = g.tpsEnabled;
        g.previousTps = g.tps;

        g.tpsEnabled = g.macro.framerate != 240.f;
        if (g.tpsEnabled) g.tps = g.macro.framerate;

        g.mod->setSavedValue("macro_tps", g.tps);
        g.mod->setSavedValue("macro_tps_enabled", g.tpsEnabled);
        
    }
    else if (g.previousTps != 0.f) {
        g.tpsEnabled = g.previousTpsEnabled;
        g.tps = g.previousTps;
        g.previousTps = 0.f;
        g.mod->setSavedValue("macro_tps", g.tps);
        g.mod->setSavedValue("macro_tps_enabled", g.tpsEnabled);
    }

    if (g.layer) static_cast<RecordLayer*>(g.layer)->updateTPS();
}

namespace {

void parsedMacroToMacro(MacroFormats::ParsedMacro const& pm, Macro& out) {
    out = Macro();
    out.author = pm.author;
    out.description = pm.description;
    out.duration = pm.duration;
    out.gameVersion = pm.gameVersion;
    out.version = pm.version;
    out.framerate = pm.framerate > 0.f ? pm.framerate : 240.f;
    out.seed = pm.seed;
    out.coins = pm.coins;
    out.ldm = pm.ldm;
    out.botInfo.name = pm.botName;
    out.botInfo.version = pm.botVersion;
    out.levelInfo.id = pm.levelId;
    out.levelInfo.name = pm.levelName;
    out.xdBotMacro = pm.xdBotMacro;

    out.inputs.reserve(pm.inputs.size());
    for (auto const& in : pm.inputs) {
        out.inputs.emplace_back(static_cast<int>(in.frame), in.button, in.player2, in.down);
    }

    out.frameFixes.reserve(pm.frameFixes.size());
    for (auto const& f : pm.frameFixes) {
        gdr::FrameFix fix;
        fix.frame = f.frame;
        fix.p1.pos = ccp(f.p1x, f.p1y);
        fix.p1.rotation = f.p1rot;
        fix.p1.rotate = f.p1rotate;
        fix.p2.pos = ccp(f.p2x, f.p2y);
        fix.p2.rotation = f.p2rot;
        fix.p2.rotate = f.p2rotate;
        out.frameFixes.push_back(fix);
    }
}

MacroFormats::ParsedMacro macroToParsedMacro(Macro const& in) {
    MacroFormats::ParsedMacro pm;
    pm.author = in.author;
    pm.description = in.description;
    pm.duration = in.duration;
    pm.gameVersion = in.gameVersion;
    pm.version = in.version;
    pm.framerate = in.framerate > 0.f ? in.framerate : 240.f;
    pm.seed = in.seed;
    pm.coins = in.coins;
    pm.ldm = in.ldm;
    pm.botName = in.botInfo.name;
    pm.botVersion = in.botInfo.version;
    pm.levelId = in.levelInfo.id;
    pm.levelName = in.levelInfo.name;
    pm.xdBotMacro = in.xdBotMacro;

    pm.inputs.reserve(in.inputs.size());
    for (auto const& act : in.inputs) {
        pm.inputs.push_back(MacroFormats::ParsedInput{
            act.frame,
            act.button,
            act.player2,
            act.down
        });
    }

    pm.frameFixes.reserve(in.frameFixes.size());
    for (auto const& f : in.frameFixes) {
        pm.frameFixes.push_back(MacroFormats::ParsedFrameFix{
            f.frame,
            f.p1.pos.x, f.p1.pos.y, f.p1.rotation, f.p1.rotate,
            f.p2.pos.x, f.p2.pos.y, f.p2.rotation, f.p2.rotate
        });
    }

    return pm;
}

} // namespace

int Macro::save(std::string author, std::string desc, std::string path, bool json, bool gdr2) {
    auto& g = Global::get();

    if (g.macro.inputs.empty()) return 31;

    std::string extension = gdr2 ? ".gdr2" : (json ? ".gdr.json" : ".gdr");

    int iterations = 0;

    while (std::filesystem::exists(path + extension)) {
        iterations++;

        if (iterations > 1) {
            int length = 3 + std::to_string(iterations - 1).length();
            path.erase(path.length() - length, length);
        }

        path += fmt::format(" ({})", std::to_string(iterations));
    }

    path += extension;

    log::debug("Saving macro to path: {}", path);

    g.macro.author = author;
    g.macro.description = desc;
    float safeFps = g.macro.framerate > 0.f ? g.macro.framerate : 240.f;
    g.macro.duration = g.macro.inputs.back().frame / safeFps;

    std::ofstream f(path, std::ios::binary);

    if (!f)
        return 20;

    std::vector<uint8_t> data;
    if (gdr2) {
        PlayLayer* pl = PlayLayer::get();
        bool plat = (pl && pl->m_levelSettings) ? pl->m_levelSettings->m_platformerMode : false;
        data = MacroFormats::exportGDR2(macroToParsedMacro(g.macro), plat);
    } else {
        data = g.macro.exportData(json);
    }

    f.write(reinterpret_cast<const char*>(data.data()), data.size());

    if (!f) {
        f.close();
        return 21;
    }

    f.close();

    return 0;
}

bool Macro::isSupportedMacroFile(std::filesystem::path const& path) {
    return MacroFormats::isSupportedMacroFile(path);
}

bool Macro::importBytes(
    std::vector<uint8_t> const& data,
    std::filesystem::path const& hintPath,
    Macro& out,
    std::string& error,
    std::vector<std::string>* warnings
) {
    MacroFormats::ParsedMacro pm;
    if (!MacroFormats::importBytes(data, hintPath, pm, error)) {
        return false;
    }
    parsedMacroToMacro(pm, out);
    if (warnings) *warnings = std::move(pm.warnings);
    return true;
}

bool Macro::importFile(
    std::filesystem::path const& path,
    Macro& out,
    std::string& error,
    std::vector<std::string>* warnings
) {
    MacroFormats::ParsedMacro pm;
    if (!MacroFormats::importFile(path, pm, error)) {
        return false;
    }
    parsedMacroToMacro(pm, out);
    if (warnings) *warnings = std::move(pm.warnings);
    return true;
}

bool Macro::loadXDFile(std::filesystem::path path) {
    Macro newMacro;
    std::string error;
    if (!Macro::importFile(path, newMacro, error)) {
        return false;
    }

    Global::get().macro = newMacro;
    return true;
}

Macro Macro::XDtoGDR(std::filesystem::path path) {
    Macro newMacro;
    std::string error;
    if (!Macro::importFile(path, newMacro, error)) {
        newMacro.description = "fail";
    }
    return newMacro;
}

void Macro::resetVariables() {
    auto& g = Global::get();

    g.ignoreFrame = -1;
    g.ignoreJumpButton = -1;

    g.delayedFrameReleaseMain[0] = -1;
    g.delayedFrameReleaseMain[1] = -1;

    g.delayedFrameInput[0] = -1;
    g.delayedFrameInput[1] = -1;

    g.addSideHoldingMembers[0] = false;
    g.addSideHoldingMembers[1] = false;
    for (int x = 0; x < 2; x++) {
        for (int y = 0; y < 2; y++)
            g.delayedFrameRelease[x][y] = -1;
    }
}

void Macro::resetState(bool cp) {
    auto& g = Global::get();

    g.restart = false;
    g.state = state::none;

    if (!cp)
        g.checkpoints.clear();

    Interface::updateLabels();
    Interface::updateButtons();

    Macro::resetVariables();
}

void Macro::togglePlaying() {
    if (Global::hasIncompatibleMods()) return;

    auto& g = Global::get();
    
    if (g.layer) {
        static_cast<RecordLayer*>(g.layer)->playing->toggle(Global::get().state != state::playing);
        static_cast<RecordLayer*>(g.layer)->togglePlaying(nullptr);
    } else {
        RecordLayer* layer = RecordLayer::create();
        layer->togglePlaying(nullptr);
        layer->onClose(nullptr);
    }
}

void Macro::toggleRecording() {
    if (Global::hasIncompatibleMods()) return;
    
    auto& g = Global::get();
    
    if (g.layer) {
        static_cast<RecordLayer*>(g.layer)->recording->toggle(Global::get().state != state::recording);
        static_cast<RecordLayer*>(g.layer)->toggleRecording(nullptr);
    } else {
        RecordLayer* layer = RecordLayer::create();
        layer->toggleRecording(nullptr);
        layer->onClose(nullptr);
    }
}

bool Macro::shouldStep() {
    auto& g = Global::get();

    if (g.stepFrame) return true;
    if (Global::getCurrentFrame() == 0) return true;

    // if (g.ignoreFrame != -1) return true;
    // if (g.ignoreJumpButton != -1) return true;

    // if (g.delayedFrameReleaseMain[0] != -1) return true;
    // if (g.delayedFrameReleaseMain[1] != -1) return true;

    // if (g.delayedFrameInput[0] != -1) return true;
    // if (g.delayedFrameInput[1] != -1) return true;

    // for (int x = 0; x < 2; x++) {
    //     for (int y = 0; y < 2; y++) {
    //         if (g.delayedFrameRelease[x][y] != -1) return true;
    //     }
    // }

    return false;
}