#pragma once

#include "MiniJson.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace smc {

enum class ClickMode {
    Smart = 0,
    ForceSingle = 1,
    ForceDouble = 2
};

inline std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

inline std::string trimAscii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

inline std::vector<std::string> parseProcessListCsv(const std::string& csv) {
    std::vector<std::string> result;
    std::string cur;
    auto flush = [&]() {
        std::string item = toLowerAscii(trimAscii(cur));
        cur.clear();
        if (!item.empty() &&
            std::find(result.begin(), result.end(), item) == result.end()) {
            result.push_back(item);
        }
    };
    for (char c : csv) {
        if (c == ',' || c == ';' || c == '\n' || c == '\r') {
            flush();
        } else {
            cur.push_back(c);
        }
    }
    flush();
    return result;
}

inline std::string joinProcessListCsv(const std::vector<std::string>& list) {
    std::string out;
    for (size_t i = 0; i < list.size(); ++i) {
        if (i > 0) out += ", ";
        out += list[i];
    }
    return out;
}

struct AppConfig {
    bool enabled = true;
    int dwellTimeMs = 600;
    int moveThresholdPx = 6;
    ClickMode clickMode = ClickMode::Smart;
    bool learningEnabled = true;
    bool showProgressRing = true;
    bool desktopExplorerDefaultDouble = true;
    bool painFreeDoubleDwellEnabled = true;
    int minSamplesForAutoDouble = 3;
    int doubleClickConfidencePercent = 70;
    double ewmaDecay = 0.90;
    int pauseHotkeyVk = 0x77;  // VK_F8
    bool startWithWindows = false;
    bool autoScrollBarDragEnabled = true;
    int scrollBarReleaseMs = 500;
    int scrollBarPeelOffPx = 120;
    std::vector<std::string> blacklistedProcesses;

    void clamp() {
        dwellTimeMs = std::clamp(dwellTimeMs, 150, 3000);
        moveThresholdPx = std::clamp(moveThresholdPx, 2, 50);
        int modeInt = static_cast<int>(clickMode);
        if (modeInt < 0 || modeInt > 2) clickMode = ClickMode::Smart;
        minSamplesForAutoDouble = std::clamp(minSamplesForAutoDouble, 1, 20);
        doubleClickConfidencePercent = std::clamp(doubleClickConfidencePercent, 50, 95);
        ewmaDecay = std::clamp(ewmaDecay, 0.50, 0.99);
        if (pauseHotkeyVk <= 0 || pauseHotkeyVk > 0xFF) pauseHotkeyVk = 0x77;
        scrollBarReleaseMs = std::clamp(scrollBarReleaseMs, 150, 3000);
        scrollBarPeelOffPx = std::clamp(scrollBarPeelOffPx, 40, 400);

        std::vector<std::string> normalized;
        for (const auto& p : blacklistedProcesses) {
            std::string item = toLowerAscii(trimAscii(p));
            if (!item.empty() &&
                std::find(normalized.begin(), normalized.end(), item) == normalized.end()) {
                normalized.push_back(item);
            }
        }
        blacklistedProcesses = std::move(normalized);
    }

    bool isProcessBlacklisted(const std::string& processName) const {
        if (processName.empty()) return false;
        std::string lower = toLowerAscii(processName);
        return std::find(blacklistedProcesses.begin(), blacklistedProcesses.end(), lower) !=
               blacklistedProcesses.end();
    }

    JsonValue toJson() const {
        JsonValue::Object obj;
        obj["enabled"] = enabled;
        obj["dwellTimeMs"] = dwellTimeMs;
        obj["moveThresholdPx"] = moveThresholdPx;
        obj["clickMode"] = static_cast<int>(clickMode);
        obj["learningEnabled"] = learningEnabled;
        obj["showProgressRing"] = showProgressRing;
        obj["desktopExplorerDefaultDouble"] = desktopExplorerDefaultDouble;
        obj["painFreeDoubleDwellEnabled"] = painFreeDoubleDwellEnabled;
        obj["minSamplesForAutoDouble"] = minSamplesForAutoDouble;
        obj["doubleClickConfidencePercent"] = doubleClickConfidencePercent;
        obj["ewmaDecay"] = ewmaDecay;
        obj["pauseHotkeyVk"] = pauseHotkeyVk;
        obj["startWithWindows"] = startWithWindows;
        obj["autoScrollBarDragEnabled"] = autoScrollBarDragEnabled;
        obj["scrollBarReleaseMs"] = scrollBarReleaseMs;
        obj["scrollBarPeelOffPx"] = scrollBarPeelOffPx;

        JsonValue::Array bl;
        for (const auto& p : blacklistedProcesses) {
            bl.emplace_back(p);
        }
        obj["blacklistedProcesses"] = std::move(bl);
        return JsonValue(std::move(obj));
    }

    static AppConfig fromJson(const JsonValue& j) {
        AppConfig cfg;
        if (!j.isObject()) return cfg;

        if (const auto* v = j.get("enabled")) cfg.enabled = v->asBool(cfg.enabled);
        if (const auto* v = j.get("dwellTimeMs")) cfg.dwellTimeMs = v->asInt(cfg.dwellTimeMs);
        if (const auto* v = j.get("moveThresholdPx")) cfg.moveThresholdPx = v->asInt(cfg.moveThresholdPx);
        if (const auto* v = j.get("clickMode")) cfg.clickMode = static_cast<ClickMode>(v->asInt(0));
        if (const auto* v = j.get("learningEnabled")) cfg.learningEnabled = v->asBool(cfg.learningEnabled);
        if (const auto* v = j.get("showProgressRing")) cfg.showProgressRing = v->asBool(cfg.showProgressRing);
        if (const auto* v = j.get("desktopExplorerDefaultDouble")) {
            cfg.desktopExplorerDefaultDouble = v->asBool(cfg.desktopExplorerDefaultDouble);
        }
        if (const auto* v = j.get("painFreeDoubleDwellEnabled")) {
            cfg.painFreeDoubleDwellEnabled = v->asBool(cfg.painFreeDoubleDwellEnabled);
        }
        if (const auto* v = j.get("minSamplesForAutoDouble")) {
            cfg.minSamplesForAutoDouble = v->asInt(cfg.minSamplesForAutoDouble);
        }
        if (const auto* v = j.get("doubleClickConfidencePercent")) {
            cfg.doubleClickConfidencePercent = v->asInt(cfg.doubleClickConfidencePercent);
        }
        if (const auto* v = j.get("ewmaDecay")) cfg.ewmaDecay = v->asNumber(cfg.ewmaDecay);
        if (const auto* v = j.get("pauseHotkeyVk")) cfg.pauseHotkeyVk = v->asInt(cfg.pauseHotkeyVk);
        if (const auto* v = j.get("startWithWindows")) cfg.startWithWindows = v->asBool(cfg.startWithWindows);
        if (const auto* v = j.get("autoScrollBarDragEnabled")) {
            cfg.autoScrollBarDragEnabled = v->asBool(cfg.autoScrollBarDragEnabled);
        }
        if (const auto* v = j.get("scrollBarReleaseMs")) {
            cfg.scrollBarReleaseMs = v->asInt(cfg.scrollBarReleaseMs);
        }
        if (const auto* v = j.get("scrollBarPeelOffPx")) {
            cfg.scrollBarPeelOffPx = v->asInt(cfg.scrollBarPeelOffPx);
        }
        if (const auto* v = j.get("blacklistedProcesses"); v && v->isArray()) {
            for (const auto& item : v->asArray()) {
                if (item.isString()) cfg.blacklistedProcesses.push_back(item.asString());
            }
        }
        cfg.clamp();
        return cfg;
    }
};

}  // namespace smc
