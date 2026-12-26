#pragma once

#include "AppConfig.h"
#include "MiniJson.h"

#include <cstdint>
#include <map>
#include <string>

namespace smc {

struct ContextKey {
    std::string processName;
    std::string windowClass;
    std::string controlType;

    ContextKey() = default;
    ContextKey(std::string proc, std::string wndClass, std::string ctrlType)
        : processName(toLowerAscii(trimAscii(proc))),
          windowClass(trimAscii(wndClass)),
          controlType(trimAscii(ctrlType)) {
        if (controlType.empty()) controlType = "Unknown";
    }

    static std::string sanitizePart(const std::string& s) {
        std::string out = s;
        for (char& c : out) {
            if (c == '|') c = '_';
        }
        return out;
    }

    std::string toKey() const {
        return toLowerAscii(sanitizePart(processName)) + "|" +
               sanitizePart(windowClass) + "|" +
               (controlType.empty() ? "Unknown" : sanitizePart(controlType));
    }

    static ContextKey fromKey(const std::string& key) {
        size_t p1 = key.find('|');
        if (p1 == std::string::npos) return ContextKey(key, "", "Unknown");
        size_t p2 = key.find('|', p1 + 1);
        if (p2 == std::string::npos) {
            return ContextKey(key.substr(0, p1), key.substr(p1 + 1), "Unknown");
        }
        return ContextKey(
            key.substr(0, p1),
            key.substr(p1 + 1, p2 - p1 - 1),
            key.substr(p2 + 1)
        );
    }

    bool isValid() const {
        return !processName.empty();
    }

    bool operator==(const ContextKey& other) const {
        return toKey() == other.toKey();
    }

    bool operator!=(const ContextKey& other) const {
        return !(*this == other);
    }
};

enum class RuleOverride {
    Auto = 0,
    ForceSingle = 1,
    ForceDouble = 2,
    Disabled = 3
};

enum class PredictedAction {
    None = 0,
    SingleClick = 1,
    DoubleClick = 2,
    ScrollBarDrag = 3
};

struct ContextStats {
    double singleScore = 0.0;
    double doubleScore = 0.0;
    int totalObservations = 0;
    RuleOverride overrideMode = RuleOverride::Auto;
    int64_t lastUpdatedEpochSec = 0;

    double doubleRatioPercent() const {
        double total = singleScore + doubleScore;
        if (total <= 0.0) return 0.0;
        return (doubleScore / total) * 100.0;
    }
};

class HabitLearner {
public:
    static bool isScrollBarControlType(const std::string& controlType) {
        return controlType == "Thumb" || controlType == "ScrollBar";
    }

    PredictedAction predict(const ContextKey& ctx,
                            const AppConfig& cfg,
                            bool isSelfProcess = false) const {
        if (isSelfProcess) {
            return cfg.enabled ? PredictedAction::SingleClick : PredictedAction::None;
        }
        if (ctx.isValid() && cfg.isProcessBlacklisted(ctx.processName)) {
            return PredictedAction::None;
        }

        if (ctx.isValid()) {
            auto it = rules_.find(ctx.toKey());
            if (it != rules_.end()) {
                const ContextStats& stats = it->second;
                if (stats.overrideMode == RuleOverride::Disabled) {
                    return PredictedAction::None;
                }
                if (stats.overrideMode == RuleOverride::ForceSingle) {
                    return PredictedAction::SingleClick;
                }
                if (stats.overrideMode == RuleOverride::ForceDouble) {
                    return PredictedAction::DoubleClick;
                }
            }
        }

        if (cfg.autoScrollBarDragEnabled && isScrollBarControlType(ctx.controlType)) {
            return PredictedAction::ScrollBarDrag;
        }

        if (cfg.clickMode == ClickMode::ForceSingle) {
            return PredictedAction::SingleClick;
        }
        if (cfg.clickMode == ClickMode::ForceDouble) {
            return PredictedAction::DoubleClick;
        }

        if (ctx.isValid()) {
            auto it = rules_.find(ctx.toKey());
            if (it != rules_.end()) {
                const ContextStats& stats = it->second;
                double totalScore = stats.singleScore + stats.doubleScore;
                if (stats.totalObservations >= cfg.minSamplesForAutoDouble && totalScore > 0.0) {
                    double pct = (stats.doubleScore / totalScore) * 100.0;
                    return (pct >= static_cast<double>(cfg.doubleClickConfidencePercent))
                               ? PredictedAction::DoubleClick
                               : PredictedAction::SingleClick;
                }
            }
        }

        if (isColdStartDoublePrior(ctx, cfg)) {
            return PredictedAction::DoubleClick;
        }

        return PredictedAction::SingleClick;
    }

    static bool isColdStartDoublePrior(const ContextKey& ctx, const AppConfig& cfg) {
        if (!cfg.desktopExplorerDefaultDouble) return false;
        if (toLowerAscii(ctx.processName) != "explorer.exe") return false;
        if (ctx.controlType != "ListItem") return false;
        return ctx.windowClass == "SysListView32" ||
               ctx.windowClass == "DirectUIHWND" ||
               ctx.windowClass == "UIItemsView";
    }

    void recordObservation(const ContextKey& ctx,
                           bool isDoubleClick,
                           double weight,
                           double decay,
                           int64_t nowEpochSec) {
        if (!ctx.isValid() || weight <= 0.0) return;
        double clampedDecay = std::clamp(decay, 0.50, 0.99);
        ContextStats& stats = rules_[ctx.toKey()];
        stats.singleScore *= clampedDecay;
        stats.doubleScore *= clampedDecay;
        if (isDoubleClick) {
            stats.doubleScore += weight;
        } else {
            stats.singleScore += weight;
        }
        stats.totalObservations += 1;
        stats.lastUpdatedEpochSec = nowEpochSec;
    }

    void setOverride(const ContextKey& ctx, RuleOverride mode, int64_t nowEpochSec = 0) {
        if (!ctx.isValid()) return;
        ContextStats& stats = rules_[ctx.toKey()];
        stats.overrideMode = mode;
        if (nowEpochSec > 0) stats.lastUpdatedEpochSec = nowEpochSec;
    }

    void setOverrideByKey(const std::string& key, RuleOverride mode, int64_t nowEpochSec = 0) {
        if (key.empty()) return;
        ContextStats& stats = rules_[key];
        stats.overrideMode = mode;
        if (nowEpochSec > 0) stats.lastUpdatedEpochSec = nowEpochSec;
    }

    bool removeRule(const ContextKey& ctx) {
        return removeRuleByKey(ctx.toKey());
    }

    bool removeRuleByKey(const std::string& key) {
        return rules_.erase(key) > 0;
    }

    void clearAll() {
        rules_.clear();
    }

    const ContextStats* findRule(const ContextKey& ctx) const {
        auto it = rules_.find(ctx.toKey());
        return (it != rules_.end()) ? &it->second : nullptr;
    }

    const std::map<std::string, ContextStats>& rules() const {
        return rules_;
    }

    JsonValue rulesToJson() const {
        JsonValue::Object obj;
        for (const auto& [k, st] : rules_) {
            JsonValue::Object entry;
            entry["singleScore"] = st.singleScore;
            entry["doubleScore"] = st.doubleScore;
            entry["totalObservations"] = st.totalObservations;
            entry["overrideMode"] = static_cast<int>(st.overrideMode);
            entry["lastUpdatedEpochSec"] = st.lastUpdatedEpochSec;
            obj[k] = JsonValue(std::move(entry));
        }
        return JsonValue(std::move(obj));
    }

    void loadRulesFromJson(const JsonValue& j) {
        rules_.clear();
        if (!j.isObject()) return;
        for (const auto& [k, v] : j.asObject()) {
            if (!v.isObject()) continue;
            ContextStats st;
            if (const auto* f = v.get("singleScore")) st.singleScore = std::max(0.0, f->asNumber(0.0));
            if (const auto* f = v.get("doubleScore")) st.doubleScore = std::max(0.0, f->asNumber(0.0));
            if (const auto* f = v.get("totalObservations")) st.totalObservations = std::max(0, f->asInt(0));
            if (const auto* f = v.get("overrideMode")) {
                int om = f->asInt(0);
                st.overrideMode = (om >= 0 && om <= 3) ? static_cast<RuleOverride>(om) : RuleOverride::Auto;
            }
            if (const auto* f = v.get("lastUpdatedEpochSec")) st.lastUpdatedEpochSec = f->asInt64(0);
            rules_[k] = st;
        }
    }

    static std::string serializeState(const AppConfig& cfg, const HabitLearner& learner) {
        JsonValue::Object root;
        root["version"] = 1;
        root["config"] = cfg.toJson();
        root["rules"] = learner.rulesToJson();
        return JsonValue(std::move(root)).dump(2);
    }

    static bool deserializeState(const std::string& jsonText,
                                 AppConfig& cfg,
                                 HabitLearner& learner,
                                 std::string* err = nullptr) {
        JsonValue root;
        if (!JsonValue::parse(jsonText, root, err) || !root.isObject()) {
            if (err && err->empty()) *err = "Root JSON value is not an object";
            return false;
        }
        if (const auto* c = root.get("config")) {
            cfg = AppConfig::fromJson(*c);
        } else {
            cfg = AppConfig{};
        }
        if (const auto* r = root.get("rules")) {
            learner.loadRulesFromJson(*r);
        } else {
            learner.clearAll();
        }
        return true;
    }

private:
    std::map<std::string, ContextStats> rules_;
};

}  // namespace smc
