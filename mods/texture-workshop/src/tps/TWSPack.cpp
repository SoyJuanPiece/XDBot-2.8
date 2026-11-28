using namespace geode::prelude;

#include "headers/TWSPack.hpp"
#include "../ui/headers/TWSPackCell.hpp"
#include "../ui/headers/TWSPackInfo.hpp"
#include "../header/boobs.hpp"
#include <Geode/utils/file.hpp>

void TWSPack::downloadTP() {
    isDownloading = true;
    boobs::downloading.push_back(this);
    if (cell) {
        cell->tpDownload->setVisible(false);
        if (downloadingIndicator) downloadingIndicator->setVisible(true);
    }

    if (info) {
        info->tpDownload->setVisible(false);
        if (downloadingIndicatorInfoPage) downloadingIndicatorInfoPage->setVisible(true);
    }
    auto weak = geode::WeakRef(this);

    auto req = geode::utils::web::WebRequest();

    req.onProgress([this, weak](geode::utils::web::WebProgress const& progress) {
        if (downloadingIndicator && weak.valid()) {
            downloadingIndicator->setValue(progress.downloadProgress().value_or(0.69420f) / 100.0f);
        }

        if (downloadingIndicatorInfoPage && weak.valid()) {
            downloadingIndicatorInfoPage->setValue(progress.downloadProgress().value_or(0.69420f) / 100.0f);
        }
    });

    m_downloadTPlistener.spawn(
        req.get(this->DownloadURL),
        [this, weak](geode::utils::web::WebResponse res) {
            if (!weak.lock()) {
                return;
            }

            if (res.ok()) {
                auto packsDir = getTexturePacksDir();
                (void) geode::utils::file::createDirectoryAll(packsDir);
                auto zipPath = getTexturePackZipPath(TPName);
                if (res.into(zipPath).isOk()) {
                    Notification::create("Download Complete!", CCSprite::createWithSpriteFrameName("GJ_completesIcon_001.png"))->show();
                    downloadSuccessful = true;
                    isDownloading = false;
                    boobs::downloading.erase(std::remove(boobs::downloading.begin(), boobs::downloading.end(), this), boobs::downloading.end());
                    std::string versionSaveThing = fmt::format("{}", TPName);
                    Mod::get()->setSavedValue<std::string>(versionSaveThing, TPVersion);
                    if (info) {
                        info->tpDelete->setVisible(true);
                        if (downloadingIndicatorInfoPage) downloadingIndicatorInfoPage->setVisible(false);
                    }

                    if (cell) {
                        cell->updateDownloadStata();
                    } else {
                        this->release();
                    }
                    return;
                }
            }

            isDownloading = false;
            boobs::downloading.erase(std::remove(boobs::downloading.begin(), boobs::downloading.end(), this), boobs::downloading.end());
            Notification::create("Failed to download texture pack.", CCSprite::createWithSpriteFrameName("GJ_deleteIcon_001.png"))->show();
            if (cell) {
                cell->updateDownloadStata();
            }
            if (info) {
                info->updateDownloadStata();
            }
        }
    );
}