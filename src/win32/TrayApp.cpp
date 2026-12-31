#include "TrayApp.h"
#include "AppStorage.h"
#include "StringUtil.h"

#include <hidusage.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#endif

namespace smc::win32 {

namespace {
constexpr wchar_t kMainClassName[] = L"SmartMouseClicker_MainWnd";
constexpr ULONG_PTR kSyntheticExtraInfo = 0x534D434B;  // "SMCK"

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT kTrayIconId = 1;

constexpr UINT_PTR kTimerTickId = 1;
constexpr UINT_PTR kTimerSecondClickId = 2;
constexpr UINT_PTR kTimerSaveId = 3;
constexpr UINT_PTR kTimerUiRefreshId = 4;

constexpr UINT kTickIntervalMs = 16;
constexpr UINT kDoubleClickGapMs = 30;
constexpr UINT kAutoSaveIntervalMs = 15000;
constexpr UINT kUiRefreshIntervalMs = 500;
constexpr int kHotkeyPauseId = 1;

enum MenuId : UINT {
    IDM_TOGGLE_ENABLED = 2001,
    IDM_MODE_SMART = 2002,
    IDM_MODE_SINGLE = 2003,
    IDM_MODE_DOUBLE = 2004,
    IDM_TOGGLE_LEARNING = 2005,
    IDM_TOGGLE_SCROLL_DRAG = 2006,
    IDM_SETTINGS = 2007,
    IDM_EXIT = 2008,
};

int64_t monotonicMs() {
    return static_cast<int64_t>(GetTickCount64());
}

int64_t epochSec() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

bool areModifiersHeld() {
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
}

uint32_t riFlagsToDownMask(USHORT flags) {
    uint32_t m = 0;
    if (flags & RI_MOUSE_BUTTON_1_DOWN) m |= (1u << 0);
    if (flags & RI_MOUSE_BUTTON_2_DOWN) m |= (1u << 1);
    if (flags & RI_MOUSE_BUTTON_3_DOWN) m |= (1u << 2);
    if (flags & RI_MOUSE_BUTTON_4_DOWN) m |= (1u << 3);
    if (flags & RI_MOUSE_BUTTON_5_DOWN) m |= (1u << 4);
    return m;
}

uint32_t riFlagsToUpMask(USHORT flags) {
    uint32_t m = 0;
    if (flags & RI_MOUSE_BUTTON_1_UP) m |= (1u << 0);
    if (flags & RI_MOUSE_BUTTON_2_UP) m |= (1u << 1);
    if (flags & RI_MOUSE_BUTTON_3_UP) m |= (1u << 2);
    if (flags & RI_MOUSE_BUTTON_4_UP) m |= (1u << 3);
    if (flags & RI_MOUSE_BUTTON_5_UP) m |= (1u << 4);
    return m;
}
}  // namespace

TrayApp::~TrayApp() {
    shutdown();
}

bool TrayApp::init(HINSTANCE hInstance) {
    hInstance_ = hInstance;
    AppStorage::load(config_, learner_);
    config_.clamp();

    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = kMainClassName;
    if (!RegisterClassExW(&wc)) {
        return false;
    }

    // Use a hidden top-level WS_POPUP window (NOT HWND_MESSAGE) so RegisterHotKey
    // and TaskbarCreated broadcasts work reliably.
    hwnd_ = CreateWindowExW(
        0, kMainClassName, L"SmartMouseClicker", WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, hInstance_, this);
    if (!hwnd_) {
        return false;
    }

    iconEnabled_ = createStateIcon(true);
    iconPaused_ = createStateIcon(false);

    registerRawMouse();
    registerPauseHotkey();
    addTrayIcon();
    ring_.create(hInstance_);
    probe_.setIgnoredWindow(ring_.handle());
    probe_.start();

    SetTimer(hwnd_, kTimerSaveId, kAutoSaveIntervalMs, nullptr);
    lastSaveMs_ = monotonicMs();
    return true;
}

int TrayApp::run() {
    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (settings_.isOpen() && IsDialogMessageW(settings_.handle(), &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void TrayApp::shutdown() {
    releaseScrollBarDrag();
    if (hwnd_) {
        KillTimer(hwnd_, kTimerTickId);
        KillTimer(hwnd_, kTimerSecondClickId);
        KillTimer(hwnd_, kTimerSaveId);
        KillTimer(hwnd_, kTimerUiRefreshId);
        UnregisterHotKey(hwnd_, kHotkeyPauseId);
    }
    settings_.close();
    ring_.destroy();
    probe_.stop();
    saveStateIfDirty(true);
    removeTrayIcon();

    if (iconEnabled_) {
        DestroyIcon(iconEnabled_);
        iconEnabled_ = nullptr;
    }
    if (iconPaused_) {
        DestroyIcon(iconPaused_);
        iconPaused_ = nullptr;
    }
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void TrayApp::registerRawMouse() {
    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = HID_USAGE_PAGE_GENERIC;
    rid.usUsage = HID_USAGE_GENERIC_MOUSE;
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = hwnd_;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
}

void TrayApp::registerPauseHotkey() {
    UnregisterHotKey(hwnd_, kHotkeyPauseId);
    RegisterHotKey(hwnd_, kHotkeyPauseId, MOD_NOREPEAT, static_cast<UINT>(config_.pauseHotkeyVk));
}

HICON TrayApp::createStateIcon(bool enabled) {
    constexpr int kSize = 32;
    HDC screenDc = GetDC(nullptr);
    HDC colorDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kSize;
    bmi.bmiHeader.biHeight = -kSize;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP colorBmp = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP maskBmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ReleaseDC(nullptr, screenDc);

    if (!colorBmp || !maskBmp || !bits) {
        if (colorBmp) DeleteObject(colorBmp);
        if (maskBmp) DeleteObject(maskBmp);
        if (colorDc) DeleteDC(colorDc);
        return LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    }

    auto* px = static_cast<uint32_t*>(bits);
    const double cx = (kSize - 1) * 0.5;
    const double cy = (kSize - 1) * 0.5;
    const uint8_t cr = enabled ? 37 : 100;
    const uint8_t cg = enabled ? 99 : 116;
    const uint8_t cb = enabled ? 235 : 139;

    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            double dx = x - cx;
            double dy = y - cy;
            double d = std::hypot(dx, dy);

            uint32_t val = 0;
            // Solid outer circle
            if (d <= 14.2) {
                double a = std::clamp(14.2 - d, 0.0, 1.0);
                uint8_t ai = static_cast<uint8_t>(a * 255.0);
                val = (static_cast<uint32_t>(ai) << 24) |
                      (static_cast<uint32_t>(cr) << 16) |
                      (static_cast<uint32_t>(cg) << 8) |
                      static_cast<uint32_t>(cb);

                // Crisp white inner ring / dot
                if (enabled) {
                    if ((d >= 6.8 && d <= 9.6) || d <= 3.0) {
                        val = 0xFFFFFFFFu;
                    }
                } else {
                    // Pause bars
                    bool barL = (x >= 10 && x <= 13 && y >= 9 && y <= 22);
                    bool barR = (x >= 18 && x <= 21 && y >= 9 && y <= 22);
                    if (barL || barR) {
                        val = 0xFFFFFFFFu;
                    }
                }
            }
            px[y * kSize + x] = val;
        }
    }

    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(colorBmp);
    DeleteObject(maskBmp);
    DeleteDC(colorDc);
    return icon;
}

void TrayApp::addTrayIcon() {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = config_.enabled ? iconEnabled_ : iconPaused_;

    std::wstring tip = config_.enabled
        ? L"SmartMouseClicker（啟用中）- 按右鍵設定"
        : L"SmartMouseClicker（已暫停）- 按 F8 恢復";
    wcsncpy(nid.szTip, tip.c_str(), sizeof(nid.szTip) / sizeof(nid.szTip[0]) - 1);

    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        trayAdded_ = true;
    }
}

void TrayApp::updateTrayIcon() {
    if (!trayAdded_) {
        addTrayIcon();
        return;
    }
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_TIP;
    nid.hIcon = config_.enabled ? iconEnabled_ : iconPaused_;

    std::wstring tip = config_.enabled
        ? L"SmartMouseClicker（啟用中）- " + std::to_wstring(config_.dwellTimeMs) + L"ms"
        : L"SmartMouseClicker（已暫停）- 按 F8 恢復";
    wcsncpy(nid.szTip, tip.c_str(), sizeof(nid.szTip) / sizeof(nid.szTip[0]) - 1);

    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayApp::removeTrayIcon() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void TrayApp::showTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING | (config_.enabled ? MF_CHECKED : 0),
                IDM_TOGGLE_ENABLED, config_.enabled ? L"啟用自動點擊 (F8 暫停)" : L"已暫停 (F8 恢復)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (config_.clickMode == ClickMode::Smart ? MF_CHECKED : 0),
                IDM_MODE_SMART, L"智慧習慣模式（自動判斷單／雙擊）");
    AppendMenuW(menu, MF_STRING | (config_.clickMode == ClickMode::ForceSingle ? MF_CHECKED : 0),
                IDM_MODE_SINGLE, L"僅單擊模式");
    AppendMenuW(menu, MF_STRING | (config_.clickMode == ClickMode::ForceDouble ? MF_CHECKED : 0),
                IDM_MODE_DOUBLE, L"僅雙擊模式");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (config_.learningEnabled ? MF_CHECKED : 0),
                IDM_TOGGLE_LEARNING, L"啟用習慣學習紀錄");
    AppendMenuW(menu, MF_STRING | (config_.autoScrollBarDragEnabled ? MF_CHECKED : 0),
                IDM_TOGGLE_SCROLL_DRAG, L"移到捲軸自動按住拖曳");
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"設定...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"結束程式");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void TrayApp::ensureTickTimer() {
    if (engine_.needsTimer() && !tickTimerRunning_) {
        SetTimer(hwnd_, kTimerTickId, kTickIntervalMs, nullptr);
        tickTimerRunning_ = true;
    } else if (!engine_.needsTimer() && tickTimerRunning_) {
        KillTimer(hwnd_, kTimerTickId);
        tickTimerRunning_ = false;
        ring_.hide();
    }
}

void TrayApp::sendLeftClickPair() {
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[0].mi.dwExtraInfo = kSyntheticExtraInfo;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    inputs[1].mi.dwExtraInfo = kSyntheticExtraInfo;
    syntheticGuardUntilMs_ = monotonicMs() + 60;
    SendInput(2, inputs, sizeof(INPUT));
}

void TrayApp::sendLeftDown() {
    INPUT input = {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    input.mi.dwExtraInfo = kSyntheticExtraInfo;
    syntheticGuardUntilMs_ = monotonicMs() + 60;
    SendInput(1, &input, sizeof(INPUT));
}

void TrayApp::sendLeftUp() {
    INPUT input = {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    input.mi.dwExtraInfo = kSyntheticExtraInfo;
    syntheticGuardUntilMs_ = monotonicMs() + 60;
    SendInput(1, &input, sizeof(INPUT));
}

void TrayApp::releaseScrollBarDrag() {
    if (engine_.cancelDragHold()) {
        sendLeftUp();
        ring_.hide();
    }
}

void TrayApp::injectAction(PredictedAction action) {
    if (action == PredictedAction::None) return;
    if (action == PredictedAction::ScrollBarDrag) {
        sendLeftDown();
        return;
    }
    sendLeftClickPair();
    if (action == PredictedAction::DoubleClick) {
        pendingSecondClick_ = true;
        SetTimer(hwnd_, kTimerSecondClickId, kDoubleClickGapMs, nullptr);
    }
}

void TrayApp::handleDoubleClickSecondTap() {
    KillTimer(hwnd_, kTimerSecondClickId);
    if (!pendingSecondClick_) return;
    pendingSecondClick_ = false;
    sendLeftClickPair();
}

void TrayApp::handleRawInput(LPARAM lParam) {
    UINT cbSize = 0;
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT,
                        nullptr, &cbSize, sizeof(RAWINPUTHEADER)) != 0 ||
        cbSize == 0) {
        return;
    }

    std::vector<BYTE> buf(cbSize);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT,
                        buf.data(), &cbSize, sizeof(RAWINPUTHEADER)) != cbSize) {
        return;
    }

    const auto* raw = reinterpret_cast<const RAWINPUT*>(buf.data());
    if (raw->header.dwType != RIM_TYPEMOUSE) return;

    LONG dx = 0;
    LONG dy = 0;
    const LONG rawX = raw->data.mouse.lLastX;
    const LONG rawY = raw->data.mouse.lLastY;

    if ((raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
        dx = rawX;
        dy = rawY;
    } else if (rawX != 0 || rawY != 0) {
        // Scale [0, 65535] absolute coordinates to [0, 4095] to match typical 4K pixel deltas.
        LONG scaledX = rawX >> 4;
        LONG scaledY = rawY >> 4;
        if (lastAbsValid_) {
            dx = scaledX - lastAbsX_;
            dy = scaledY - lastAbsY_;
        }
        lastAbsX_ = scaledX;
        lastAbsY_ = scaledY;
        lastAbsValid_ = true;
    }

    POINT pt = {};
    GetCursorPos(&pt);
    int64_t nowMs = monotonicMs();

    const USHORT btnFlags = raw->data.mouse.usButtonFlags;
    uint32_t downMask = riFlagsToDownMask(btnFlags);
    uint32_t upMask = riFlagsToUpMask(btnFlags);
    bool isWheel = (btnFlags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL)) != 0;

    if (downMask == 0 && upMask == 0 && !isWheel) {
        if (dx == 0 && dy == 0) return;
        bool modsHeld = areModifiersHeld();
        engine_.onMouseMove(static_cast<int>(dx), static_cast<int>(dy),
                            pt.x, pt.y, modsHeld, nowMs, config_);
        if (engine_.isDragHolding()) {
            DragReleaseReason rel = engine_.pollDragRelease(nowMs, config_);
            if (rel != DragReleaseReason::None) {
                ring_.hide();
                sendLeftUp();
            } else if (config_.showProgressRing) {
                ring_.updateDragHold(pt, engine_.getDragReleaseProgress(nowMs, config_));
            }
        } else {
            ring_.hide();
            dwellProbeLocked_ = false;
            if (engine_.isDwellActive()) {
                dwellProbeMinSeq_ = probe_.requestAsyncProbe(pt);
            }
        }
        ensureTickTimer();
    } else {
        bool isSynthetic = (raw->data.mouse.ulExtraInformation == kSyntheticExtraInfo) ||
                           (nowMs <= syntheticGuardUntilMs_);
        // If user manually interrupts a pending double-click second tap, cancel it.
        if (!isSynthetic && (downMask != 0 || isWheel) && pendingSecondClick_) {
            KillTimer(hwnd_, kTimerSecondClickId);
            pendingSecondClick_ = false;
        }

        ProbeResult pr;
        if (!isSynthetic && !isWheel && (downMask & 0x1u) != 0 && !engine_.isDragHolding()) {
            pr = probe_.getCachedResult(pt, 6, 0);
            if (!pr.valid) {
                pr = UiContextProbe::probeWindowOnly(pt, ring_.handle());
            }
            if (pr.valid && !pr.isSelfProcess) {
                lastContext_ = pr.context;
            }
        }

        bool wasHolding = engine_.isDragHolding();
        engine_.onMouseButtonOrWheel(
            downMask, upMask, isWheel, isSynthetic,
            pt.x, pt.y, pr.context, pr.isSelfProcess,
            nowMs, epochSec(),
            static_cast<int>(GetDoubleClickTime()),
            GetSystemMetrics(SM_CXDOUBLECLK),
            GetSystemMetrics(SM_CYDOUBLECLK),
            config_, learner_);
        if (wasHolding && engine_.pollDragRelease(nowMs, config_) != DragReleaseReason::None) {
            ring_.hide();
            sendLeftUp();
        }
        if (!isSynthetic && !isWheel && !wasHolding && !pr.isSelfProcess && (downMask & 0x1u) != 0) {
            rulesDirty_ = true;
        }

        if (!engine_.isDragHolding()) {
            ring_.hide();
            dwellProbeLocked_ = false;
        }
        ensureTickTimer();
    }
}

void TrayApp::handleTickTimer() {
    POINT pt = {};
    GetCursorPos(&pt);
    int64_t nowMs = monotonicMs();
    int64_t nowSec = epochSec();
    int sysDblMs = static_cast<int>(GetDoubleClickTime());

    if (engine_.isDragHolding()) {
        if (areModifiersHeld() || (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
            releaseScrollBarDrag();
            ensureTickTimer();
            return;
        }
        DragReleaseReason rel = engine_.pollDragRelease(nowMs, config_);
        if (rel != DragReleaseReason::None) {
            ring_.hide();
            sendLeftUp();
        } else if (config_.showProgressRing) {
            ring_.updateDragHold(pt, engine_.getDragReleaseProgress(nowMs, config_));
        } else {
            ring_.hide();
        }
        ensureTickTimer();
        return;
    }

    if (areModifiersHeld() && engine_.isDwellActive()) {
        engine_.cancelDwell();
        dwellProbeLocked_ = false;
        ring_.hide();
    }

    if (engine_.isDwellActive()) {
        if (!dwellProbeLocked_) {
            ProbeResult pr = probe_.getCachedResult(pt, 3, dwellProbeMinSeq_);
            if (pr.valid) {
                dwellProbeResult_ = pr;
                dwellProbeLocked_ = true;
            }
        }

        double progress = engine_.getDwellProgress(nowMs, config_);

        if (dwellProbeLocked_) {
            if (dwellProbeResult_.valid && !dwellProbeResult_.isSelfProcess) {
                lastContext_ = dwellProbeResult_.context;
            }
            PredictedAction preview = engine_.previewAction(
                nowMs, dwellProbeResult_.context, dwellProbeResult_.isSelfProcess, config_, learner_);
            if (config_.showProgressRing && progress >= 0.12 && preview != PredictedAction::None) {
                ring_.update(pt, progress, preview);
            } else {
                ring_.hide();
            }
        } else {
            // Never show the ring before the background probe locks the element under the cursor.
            ring_.hide();
        }

        if (progress >= 1.0) {
            if (!dwellProbeLocked_) {
                ring_.hide();
                dwellProbeResult_ = probe_.probeAt(pt, 50);
                dwellProbeLocked_ = true;
                if (dwellProbeResult_.valid && !dwellProbeResult_.isSelfProcess) {
                    lastContext_ = dwellProbeResult_.context;
                }
            }

            auto fire = engine_.pollDwellFire(
                nowMs, nowSec, sysDblMs,
                dwellProbeResult_.context, dwellProbeResult_.isSelfProcess,
                config_, learner_, dwellProbeResult_.isHorizontalScrollBar);
            if (fire.has_value()) {
                dwellProbeLocked_ = false;
                // Always hide OverlayRing BEFORE injecting mouse input.
                ring_.hide();
                if (fire->action == PredictedAction::ScrollBarDrag) {
                    injectAction(fire->action);
                    if (config_.showProgressRing) {
                        ring_.updateDragHold(pt, 0.0);
                    }
                } else {
                    if (fire->triggeredByDoubleDwell) {
                        rulesDirty_ = true;
                    }
                    injectAction(fire->action);
                }
            }
        }
    } else {
        ring_.hide();
        dwellProbeLocked_ = false;
        if (engine_.hasPendingManualClick()) {
            engine_.flushPendingManualClick(nowMs, nowSec, sysDblMs, config_, learner_);
            if (!engine_.hasPendingManualClick()) {
                rulesDirty_ = true;
            }
        }
    }

    ensureTickTimer();
}

void TrayApp::saveStateIfDirty(bool force) {
    int64_t nowMs = monotonicMs();
    if (!force && (!rulesDirty_ || (nowMs - lastSaveMs_) < kAutoSaveIntervalMs)) {
        return;
    }
    if (AppStorage::save(config_, learner_)) {
        rulesDirty_ = false;
        lastSaveMs_ = nowMs;
    }
}

void TrayApp::toggleEnabled() {
    releaseScrollBarDrag();
    config_.enabled = !config_.enabled;
    engine_.cancelDwell();
    dwellProbeLocked_ = false;
    ring_.hide();
    ensureTickTimer();
    updateTrayIcon();
    rulesDirty_ = true;
    saveStateIfDirty(true);
}

void TrayApp::openSettings() {
    releaseScrollBarDrag();
    dwellProbeLocked_ = false;
    SettingsCallbacks cb;
    cb.onApply = [this](const AppConfig& newCfg, const HabitLearner& newLearner) {
        applySettings(newCfg, newLearner);
    };
    cb.getLastContext = [this]() { return lastContext_; };
    cb.getConfigPath = []() { return AppStorage::resolveConfigPath(); };
    settings_.show(hInstance_, hwnd_, config_, learner_, std::move(cb));
    if (settings_.isOpen()) {
        SetTimer(hwnd_, kTimerUiRefreshId, kUiRefreshIntervalMs, nullptr);
    }
}

void TrayApp::applySettings(const AppConfig& newCfg, const HabitLearner& newLearner) {
    releaseScrollBarDrag();
    bool prevStartup = config_.startWithWindows;
    int prevHotkey = config_.pauseHotkeyVk;

    config_ = newCfg;
    config_.clamp();
    learner_ = newLearner;

    if (config_.startWithWindows != prevStartup) {
        AppStorage::setStartWithWindows(config_.startWithWindows);
    }
    if (config_.pauseHotkeyVk != prevHotkey) {
        registerPauseHotkey();
    }

    engine_.cancelDwell();
    dwellProbeLocked_ = false;
    ring_.hide();
    ensureTickTimer();
    updateTrayIcon();
    rulesDirty_ = true;
    saveStateIfDirty(true);
}

LRESULT CALLBACK TrayApp::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrayApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TrayApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handleMessage(hWnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT TrayApp::handleMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (taskbarCreatedMsg_ != 0 && msg == taskbarCreatedMsg_) {
        trayAdded_ = false;
        addTrayIcon();
        return 0;
    }

    switch (msg) {
        case WM_INPUT:
            handleRawInput(lParam);
            return 0;

        case WM_TIMER:
            if (wParam == kTimerTickId) {
                handleTickTimer();
            } else if (wParam == kTimerSecondClickId) {
                handleDoubleClickSecondTap();
            } else if (wParam == kTimerSaveId) {
                saveStateIfDirty(false);
                if (settings_.isOpen()) {
                    settings_.refreshLiveInfo(lastContext_, learner_);
                }
            } else if (wParam == kTimerUiRefreshId) {
                if (settings_.isOpen()) {
                    settings_.refreshContextOnly(
                        lastContext_, learner_.predict(lastContext_, config_, false));
                } else {
                    KillTimer(hwnd_, kTimerUiRefreshId);
                }
            }
            return 0;

        case WM_HOTKEY:
            if (wParam == kHotkeyPauseId) {
                toggleEnabled();
            }
            return 0;

        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                showTrayMenu();
            } else if (lParam == WM_LBUTTONDBLCLK) {
                openSettings();
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDM_TOGGLE_ENABLED:
                    toggleEnabled();
                    return 0;
                case IDM_MODE_SMART:
                    config_.clickMode = ClickMode::Smart;
                    rulesDirty_ = true;
                    saveStateIfDirty(true);
                    return 0;
                case IDM_MODE_SINGLE:
                    config_.clickMode = ClickMode::ForceSingle;
                    rulesDirty_ = true;
                    saveStateIfDirty(true);
                    return 0;
                case IDM_MODE_DOUBLE:
                    config_.clickMode = ClickMode::ForceDouble;
                    rulesDirty_ = true;
                    saveStateIfDirty(true);
                    return 0;
                case IDM_TOGGLE_LEARNING:
                    config_.learningEnabled = !config_.learningEnabled;
                    rulesDirty_ = true;
                    saveStateIfDirty(true);
                    return 0;
                case IDM_TOGGLE_SCROLL_DRAG:
                    if (config_.autoScrollBarDragEnabled) {
                        releaseScrollBarDrag();
                    }
                    config_.autoScrollBarDragEnabled = !config_.autoScrollBarDragEnabled;
                    rulesDirty_ = true;
                    saveStateIfDirty(true);
                    return 0;
                case IDM_SETTINGS:
                    openSettings();
                    return 0;
                case IDM_EXIT:
                    releaseScrollBarDrag();
                    PostQuitMessage(0);
                    return 0;
                default:
                    break;
            }
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace smc::win32
