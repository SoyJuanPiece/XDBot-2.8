#pragma once

#include <filesystem>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <functional>
#include <Geode/Geode.hpp>
#include <asp/fs/fs.hpp>
#include "Macros.hpp"

using namespace geode::prelude;
/**
* https://github.com/sol-prog/cpp17-filewatcher/blob/master/FileWatcher.h
*/

enum class FileStatus {created, modified, erased};

class FileWatcher {
public:

    FileWatcher(asp::fs::Path pathToWatch, std::chrono::duration<int, std::milli> delay) : m_pathToWatch(pathToWatch), m_delay{delay} {

        if (pathToWatch.isDir()) {
            auto iterator = asp::fs::iterDirRecursive(pathToWatch.parent().value());
            if (!iterator) return;

            for (auto result : iterator.unwrap()) {
                if (!result) return;
                auto file = result.unwrap();

                auto meta = file.path.metadata();

                m_paths[file.path] = *meta.unwrap().modifiedAt;
            }
        }
    }

    void stop() {
        m_running = false;
    }

    void start(const std::function<void (asp::fs::Path, FileStatus)> &action) {

        while (m_running) {

            std::this_thread::sleep_for(m_delay);
            if (m_pathToWatch.isDir()) {

                auto it = m_paths.begin();
                while (it != m_paths.end()) {
                    if (!it->first.exists()) {
                        action(it->first, FileStatus::erased);
                        it = m_paths.erase(it);
                    }
                    else it++;    
                }

                auto iterator = asp::fs::iterDirRecursive(m_pathToWatch.parent().value());
                if (!iterator) return;

                for (auto result : iterator.unwrap()) {
                    if (!result) return;
                    auto file = result.unwrap();

                    auto meta = file.path.metadata();

                    auto currentFileLastWriteTime = meta.unwrap().modifiedAt;

                    if (!contains(file.path)) {
                        m_paths[file.path] = *currentFileLastWriteTime;
                        action(file.path, FileStatus::created);
                    } else if (m_paths[file.path] != currentFileLastWriteTime) {
                        m_paths[file.path] = *currentFileLastWriteTime;
                        action(file.path, FileStatus::modified);
                    }
                }
            }
        }
        delete this;
    }
private:
    std::unordered_map<asp::fs::Path, asp::time::SystemTime> m_paths;
    std::chrono::duration<int, std::milli> m_delay;
    asp::fs::Path m_pathToWatch = "";
    bool m_running = true;

    bool contains(const asp::fs::Path &key) {
        auto el = m_paths.find(key);
        return el != m_paths.end();
    }
};