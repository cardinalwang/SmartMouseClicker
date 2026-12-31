#pragma once

#include "../core/AppConfig.h"
#include "../core/HabitLearner.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace smc::win32 {

struct SettingsCallbacks {
    std::function<void(const AppConfig&, const HabitLearner&)> onApply;
    std::function<ContextKey()> getLastContext;
    std::function<std::wstring()> getConfigPath;
};

class SettingsDialog {
public:
    SettingsDialog() = default;
    ~SettingsDialog();

    SettingsDialog(const SettingsDialog&) = delete;
    SettingsDialog& operator=(const SettingsDialog&) = delete;

    void show(HINSTANCE hInstance,
              HWND parent,
              const AppConfig& currentCfg,
              const HabitLearner& currentLearner,
              SettingsCallbacks callbacks);
    void close();
    void refreshLiveInfo(const ContextKey& lastCtx, const HabitLearner& learner);
    void refreshContextOnly(const ContextKey& lastCtx, PredictedAction pred);
    bool isOpen() const { return hwnd_ != nullptr; }
    HWND handle() const { return hwnd_; }

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void createControls(HWND hWnd);
    void loadFromState();
    void readControlsToWorking();
    void applyChanges(bool closeAfter);
    void switchTab(int tabIndex);
    void populateRulesList();
    void updateSliderLabels();
    void setSelectedRuleOverride(RuleOverride mode);
    void deleteSelectedRule();
    void clearAllRules();
    void updateLastContextLabel(const ContextKey& ctx, PredictedAction pred);
    int sc(int px) const { return MulDiv(px, dpi_, 96); }

    HWND createCtrl(const wchar_t* cls,
                    const wchar_t* text,
                    DWORD style,
                    DWORD exStyle,
                    int x, int y, int w, int h,
                    int id,
                    HWND parent);

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    HFONT boldFont_ = nullptr;
    int dpi_ = 96;
    int activeTab_ = 0;

    AppConfig workingCfg_;
    HabitLearner workingLearner_;
    SettingsCallbacks callbacks_;
    std::vector<std::string> listedKeys_;

    // Shared controls
    HWND tab_ = nullptr;
    HWND btnOk_ = nullptr;
    HWND btnCancel_ = nullptr;
    HWND btnApply_ = nullptr;

    // Tab 1 controls
    std::vector<HWND> tab1Controls_;
    HWND chkEnabled_ = nullptr;
    HWND trkDwell_ = nullptr;
    HWND lblDwellVal_ = nullptr;
    HWND trkThreshold_ = nullptr;
    HWND lblThresholdVal_ = nullptr;
    HWND cmbMode_ = nullptr;
    HWND chkRing_ = nullptr;
    HWND chkScrollDrag_ = nullptr;
    HWND trkScrollRelease_ = nullptr;
    HWND lblScrollReleaseVal_ = nullptr;
    HWND chkDoubleDwell_ = nullptr;
    HWND chkExplorerDefault_ = nullptr;
    HWND chkLearning_ = nullptr;
    HWND chkStartup_ = nullptr;
    HWND edtBlacklist_ = nullptr;
    HWND lblHotkeyHint_ = nullptr;
    HWND lblStoragePath_ = nullptr;

    // Tab 2 controls
    std::vector<HWND> tab2Controls_;
    HWND edtMinSamples_ = nullptr;
    HWND edtConfidence_ = nullptr;
    HWND lstRules_ = nullptr;
    HWND btnRuleAuto_ = nullptr;
    HWND btnRuleSingle_ = nullptr;
    HWND btnRuleDouble_ = nullptr;
    HWND btnRuleDisable_ = nullptr;
    HWND btnRuleDelete_ = nullptr;
    HWND btnRuleClear_ = nullptr;
    HWND lblLastContext_ = nullptr;
};

}  // namespace smc::win32
