#pragma once

#include "../core/AppConfig.h"
#include "../core/HabitLearner.h"

#include <string>

namespace smc::win32 {

class AppStorage {
public:
    static std::wstring resolveConfigPath();
    static bool load(AppConfig& cfg, HabitLearner& learner, std::wstring* usedPath = nullptr);
    static bool save(const AppConfig& cfg, const HabitLearner& learner, std::wstring* usedPath = nullptr);

    static bool isStartWithWindowsEnabled();
    static bool setStartWithWindows(bool enabled);

private:
    static bool tryWriteFile(const std::wstring& path, const std::string& bytes);
    static bool tryReadFile(const std::wstring& path, std::string& bytes);
    static std::wstring getAppDataConfigPath();
    static std::wstring getPortableConfigPath();
};

}  // namespace smc::win32
