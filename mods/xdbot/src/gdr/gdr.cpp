#include <Geode/Geode.hpp>

#include "gdr.hpp"

cocos2d::CCPoint dataFromString(std::string dataString) {
    std::stringstream ss(dataString);
    std::string item;

    float xPos = 0.f;
    float yPos = 0.f;

    for (int i = 0; i < 3; i++) {
        if (!std::getline(ss, item, ',')) break;
        if (i == 1)
            xPos = geode::utils::numFromString<float>(item).unwrapOr(0.f);
        else if (i == 2)
            yPos = geode::utils::numFromString<float>(item).unwrapOr(0.f);
    }

    return { xPos, yPos };
}

std::vector<std::string> splitByChar(std::string str, char splitChar) {
    std::vector<std::string> strs;
    strs.reserve(std::count(str.begin(), str.end(), splitChar) + 1);

    size_t start = 0;
    size_t end = str.find(splitChar);
    while (end != std::string::npos) {
        strs.emplace_back(str.substr(start, end - start));
        start = end + 1;
        end = str.find(splitChar, start);
    }
    strs.emplace_back(str.substr(start));

    return strs;
}

geode::prelude::VersionInfo getVersion(std::vector<std::string> nums) {
    auto parsePart = [&](size_t idx) -> int {
        if (idx >= nums.size()) return 0;
        std::string s = nums[idx];
        auto pos = s.find_first_of("-+");
        if (pos != std::string::npos) s = s.substr(0, pos);
        return geode::utils::numFromString<int>(s).unwrapOr(0);
    };

    size_t major = static_cast<size_t>(std::max(0, parsePart(0)));
    size_t minor = static_cast<size_t>(std::max(0, parsePart(1)));
    size_t patch = static_cast<size_t>(std::max(0, parsePart(2)));

    return geode::prelude::VersionInfo(major, minor, patch);
}
