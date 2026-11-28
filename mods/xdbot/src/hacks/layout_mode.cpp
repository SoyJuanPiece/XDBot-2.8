#include "layout_mode.hpp"

#include <Geode/modify/LevelTools.hpp>
#include <Geode/modify/PlayLayer.hpp>

class $modify(LevelTools) {
    static bool verifyLevelIntegrity(std::string v1, int v2) {
        if (Global::get().layoutMode) return true;
        return LevelTools::verifyLevelIntegrity(v1, v2);
    }
};

class $modify(PlayLayer) {

    void addObject(GameObject * obj) {
        if (!Global::get().layoutMode) return PlayLayer::addObject(obj);

        if (excludedTriggerIDs.contains(obj->m_objectID)) return; 

        PlayLayer::addObject(obj);

        obj->m_activeMainColorID = -1;
        obj->m_activeDetailColorID = -1;
        obj->m_detailUsesHSV = false;
        obj->m_baseUsesHSV = false;
        obj->m_hasNoGlow = true;
        obj->m_isHide = obj->m_objectID == 2065;
        obj->setOpacity(obj->m_objectID == 2065 ? 0 : 255);
        obj->setVisible(obj->m_objectID != 2065);
    }

    bool init(GJGameLevel * level, bool b1) {
        auto& g = Global::get();

#ifdef GEODE_IS_ANDROID

        if (robtopLevelIDs.contains(level->m_levelID.value()))
            return PlayLayer::init(level, b1);

#endif

        g.layoutMode = Mod::get()->getSavedValue<bool>("macro_layout_mode");
        std::string oldString = level->m_levelString;

        if (g.layoutMode)
            level->m_levelString = LayoutMode::getModifiedString(level->m_levelString);

        if (!PlayLayer::init(level, b1)) {
            if (g.layoutMode)
                level->m_levelString = oldString;

            return false;
        }

        if (g.layoutMode)
            level->m_levelString = oldString;

        return true;
    }
};

std::string LayoutMode::getModifiedString(std::string levelString) {
    if (levelString.empty()) return "";

    std::string decompString = ZipUtils::decompressString(levelString.c_str(), true, 0);

    std::vector<std::string> objectStrings = Utils::splitByChar(decompString, ';');
    if (objectStrings.empty()) return "";

    std::string firstPart = objectStrings[0];

    std::vector<std::string> levelSettings = Utils::splitByChar(firstPart, ',');
    if (levelSettings.size() > 1) {
        std::vector<std::string> levelColors = Utils::splitByChar(levelSettings[1], '|');

        if (levelColors.size() >= 6)
            levelColors.erase(levelColors.begin(), levelColors.begin() + 6);

        levelSettings[1] = newColors;
    }

    firstPart = mergeVector(levelSettings);

    std::unordered_set<int> importantGroups;

    for (size_t i = 0; i + 1 < levelSettings.size(); i++) {
        if (levelSettings[i] == "kA36") {
            if (auto grp = numFromString<int>(levelSettings[i + 1]); grp.isOk() && grp.unwrap() != 0)
                importantGroups.insert(grp.unwrap());

            break;
        }
    }

    std::vector<LevelObject> objects;

    for (size_t i = 1; i < objectStrings.size(); i++) {
        std::vector<std::string> result = Utils::splitByChar(objectStrings[i], ',');
        std::map<int, std::string> props;
        size_t hidden = 0;

        for (size_t j = 0; j + 1 < result.size(); j += 2) {
            auto propID = numFromString<int>(result[j]);

            if (propID.isErr()) continue;

            if (result[j] == "135") hidden = j;
            props[propID.unwrap()] = result[j + 1];
        }

        objects.push_back({ result, props, hidden, objectStrings[i] });

        if (!props.contains(1)) continue;

        auto objID = numFromString<int>(props.at(1));
        if (objID.isErr() || !importantTriggerIDs.contains(objID.unwrap())) continue;

        for (size_t j = 0; j < importantTriggerIDs.at(objID.unwrap()).size(); j++) {
            int propID = importantTriggerIDs.at(objID.unwrap())[j];
            if (!props.contains(propID)) continue;

            if (auto val = numFromString<int>(props[propID]); val.isOk() && val.unwrap() != 0)
                importantGroups.insert(val.unwrap());
        }

    }

    std::string newString = "";

    for (LevelObject obj : objects) {

        std::vector<std::string> vec = obj.vecString;
        std::map<int, std::string> props = obj.props;
        size_t hidden = obj.hiddenIndex;

        if (!props.contains(1)) continue;

        auto objIDRes = numFromString<int>(props.at(1));
        if (objIDRes.isErr()) continue;
        int objID = objIDRes.unwrap();

        if (decoObjectIDs.contains(objID) || props.contains(121)) {
            if (!props.contains(57)) continue;

            for (const auto& el : Utils::splitByChar(props.at(57), '.')) {
                if (el.empty()) continue;
                auto grp = numFromString<int>(el);
                if (grp.isErr() || !importantGroups.contains(grp.unwrap())) continue;

                if (!props.contains(135)) {
                    vec.push_back("135");
                    vec.push_back("1");
                }
                newString += ";" + mergeVector(vec);

                break;
            }

            continue;
        }

        if (!solidObjectIDs.contains(objID)) {
            newString += ";" + obj.ogString;
            continue;
        }

        if (props.contains(129)) {
            if (auto scale = numFromString<float>(props[129]); scale.isOk() && scale.unwrap() <= 0.f && hidden == 0) {
                vec.push_back("135");
                vec.push_back("1");

                newString += ";" + mergeVector(vec);
                continue;
            }
        }

        if (hidden != 0 && hidden + 1 < vec.size()) {
            vec.erase(vec.begin() + hidden);
            vec.erase(vec.begin() + hidden);
            newString += ";" + mergeVector(vec);
        }
        else
            newString += ";" + obj.ogString;
    }

    return firstPart + newString + ";";

}

std::string LayoutMode::mergeVector(std::vector<std::string> vec, std::string separator) {
    if (vec.empty()) return "";

    std::string result;

    size_t total_size = 0;
    for (const auto& s : vec)
        total_size += s.size() + separator.size();

    result.reserve(total_size);

    for (size_t i = 0; i < vec.size(); ++i) {
        result += vec[i];

        if (i != vec.size() - 1)
            result += separator;
    }

    return result;
}
