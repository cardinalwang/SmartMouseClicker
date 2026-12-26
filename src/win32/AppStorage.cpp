#include "AppStorage.h"
#include "StringUtil.h"

#include <shlobj.h>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

namespace smc::win32 {

namespace {
constexpr wchar_t kConfigFileName[] = L"SmartMouseClicker.json";
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"SmartMouseClicker";

bool fileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

bool ensureDirectoryExists(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return true;
    }
    return CreateDirectoryW(dir.c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS;
}
}  // namespace

std::wstring AppStorage::getPortableConfigPath() {
    return getExecutableDir() + L"\\" + kConfigFileName;
}

std::wstring AppStorage::getAppDataConfigPath() {
    wchar_t appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\SmartMouseClicker";
        ensureDirectoryExists(dir);
        return dir + L"\\" + kConfigFileName;
    }
    return getPortableConfigPath();
}

std::wstring AppStorage::resolveConfigPath() {
    std::wstring portable = getPortableConfigPath();
    if (fileExists(portable)) {
        return portable;
    }
    std::wstring appData = getAppDataConfigPath();
    if (fileExists(appData)) {
        return appData;
    }
    // Check whether the executable directory is writable.
    std::wstring probePath = getExecutableDir() + L"\\.smc_write_probe";
    HANDLE h = CreateFileW(probePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return portable;
    }
    return appData;
}

bool AppStorage::tryReadFile(const std::wstring& path, std::string& bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    bytes.resize(static_cast<size_t>(size.QuadPart));
    DWORD totalRead = 0;
    while (totalRead < static_cast<DWORD>(bytes.size())) {
        DWORD chunk = 0;
        if (!ReadFile(h, bytes.data() + totalRead,
                      static_cast<DWORD>(bytes.size()) - totalRead, &chunk, nullptr) ||
            chunk == 0) {
            CloseHandle(h);
            return false;
        }
        totalRead += chunk;
    }
    CloseHandle(h);
    return true;
}

bool AppStorage::tryWriteFile(const std::wstring& path, const std::string& bytes) {
    std::wstring tmpPath = path + L".tmp";
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || written != static_cast<DWORD>(bytes.size())) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool AppStorage::load(AppConfig& cfg, HabitLearner& learner, std::wstring* usedPath) {
    std::wstring path = resolveConfigPath();
    if (usedPath) *usedPath = path;
    std::string content;
    if (!tryReadFile(path, content)) {
        cfg.startWithWindows = isStartWithWindowsEnabled();
        return false;
    }
    bool ok = HabitLearner::deserializeState(content, cfg, learner);
    cfg.startWithWindows = isStartWithWindowsEnabled();
    return ok;
}

bool AppStorage::save(const AppConfig& cfg, const HabitLearner& learner, std::wstring* usedPath) {
    std::string content = HabitLearner::serializeState(cfg, learner);
    std::wstring primary = resolveConfigPath();
    if (tryWriteFile(primary, content)) {
        if (usedPath) *usedPath = primary;
        return true;
    }
    std::wstring fallback = getAppDataConfigPath();
    if (fallback != primary && tryWriteFile(fallback, content)) {
        if (usedPath) *usedPath = fallback;
        return true;
    }
    return false;
}

bool AppStorage::isStartWithWindowsEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG rc = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
}

bool AppStorage::setStartWithWindows(bool enabled) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LONG rc = ERROR_SUCCESS;
    if (enabled) {
        std::wstring quoted = L"\"" + getExecutablePath() + L"\"";
        DWORD bytes = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
        rc = RegSetValueExW(hKey, kRunValueName, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(quoted.c_str()), bytes);
    } else {
        rc = RegDeleteValueW(hKey, kRunValueName);
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

}  // namespace smc::win32
