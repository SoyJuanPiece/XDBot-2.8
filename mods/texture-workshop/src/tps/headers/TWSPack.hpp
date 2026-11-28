#pragma once
#include <Geode/Geode.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>

using namespace geode::prelude;

class TWSPackCell;
class TWSPackInfo;

inline std::string sanitizePackFilename(std::string name) {
    for (char& ch : name) {
        if (ch == '/' || ch == '\\' || ch == ':') {
            ch = '_';
        }
    }
    return name;
}

inline asp::fs::Path getTexturePacksDir() {
    if (auto* mod = Loader::get()->getInstalledMod("geode.texture-loader")) {
        return mod->getConfigDir() / "packs";
    }
    return Mod::get()->getConfigDir() / "packs";
}

inline asp::fs::Path getTexturePackZipPath(std::string const& packName) {
    return getTexturePacksDir() / fmt::format("{}.zip", sanitizePackFilename(packName));
}

class TWSPack : public cocos2d::CCObject {
    public:
        TWSPackCell* cell = nullptr;
        TWSPackInfo* info = nullptr;

        std::string TPName, DownloadURL, IconURL, TPDescription, TPCreator, TPVersion, GDVersion;
        int ID, downloads;
        bool featured;

        Slider* downloadingIndicator = nullptr;
        Slider* downloadingIndicatorInfoPage = nullptr;

        static TWSPack* create(int id, std::string name, std::string downloadURL, std::string iconURL, std::string description, std::string creator, std::string version, std::string gdVersion, bool isFeatured, int downloads) {
            auto tp = new TWSPack();

            tp->ID = id;
            tp->TPName = name;
            tp->DownloadURL = downloadURL;
            tp->IconURL = iconURL;
            tp->TPDescription = description;
            tp->TPCreator = creator;
            tp->TPVersion = version;
            tp->GDVersion = gdVersion;
            tp->featured = isFeatured;
            tp->downloads = downloads;


            return tp;
        };

        void downloadTP();
        bool isDownloading = false;
        bool downloadSuccessful = false;

        async::TaskHolder<geode::utils::web::WebResponse> m_downloadTPlistener;
};