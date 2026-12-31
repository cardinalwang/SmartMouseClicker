#pragma once

#include "../core/AppConfig.h"
#include "../core/DwellEngine.h"
#include "../core/HabitLearner.h"
#include "OverlayRing.h"
#include "SettingsDialog.h"
#include "UiContextProbe.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

namespace smc::win32 {

class TrayApp {
public:
    TrayApp() = default;
    ~TrayApp();

    TrayApp(const TrayApp&) = delete;
    TrayApp& operator=(const TrayApp&) = delete;

    bool init(HINSTANCE hInstance);
    int run();
    void shutdown();

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void registerRawMouse();
    void registerPauseHotkey();
    void addTrayIcon();
    void updateTrayIcon();
    void removeTrayIcon();
    HICON createStateIcon(bool enabled);
    void showTrayMenu();

    void handleRawInput(LPARAM lParam);
    void handleTickTimer();
    void handleDoubleClickSecondTap();
    void sendLeftClickPair();
    void sendLeftDown();
    void sendLeftUp();
    void releaseScrollBarDrag();
    void injectAction(PredictedAction action);
    void ensureTickTimer();
    void saveStateIfDirty(bool force = false);
    void toggleEnabled();
    void openSettings();
    void applySettings(const AppConfig& newCfg, const HabitLearner& newLearner);

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT taskbarCreatedMsg_ = 0;

    HICON iconEnabled_ = nullptr;
    HICON iconPaused_ = nullptr;
    bool trayAdded_ = false;
    bool tickTimerRunning_ = false;

    AppConfig config_;
    HabitLearner learner_;
    DwellEngine engine_;
    UiContextProbe probe_;
    OverlayRing ring_;
    SettingsDialog settings_;

    ContextKey lastContext_;
    bool dwellProbeLocked_ = false;
    uint64_t dwellProbeMinSeq_ = 0;
    ProbeResult dwellProbeResult_;
    bool lastAbsValid_ = false;
    LONG lastAbsX_ = 0;
    LONG lastAbsY_ = 0;

    bool pendingSecondClick_ = false;
    int64_t syntheticGuardUntilMs_ = 0;
    int64_t lastSaveMs_ = 0;
    bool rulesDirty_ = false;
};

}  // namespace smc::win32
