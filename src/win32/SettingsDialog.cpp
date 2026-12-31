#include "SettingsDialog.h"
#include "StringUtil.h"

#include <commctrl.h>

#include <algorithm>
#include <cstdio>

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#endif

namespace smc::win32 {

namespace {
constexpr wchar_t kSettingsClassName[] = L"SmartMouseClicker_SettingsWnd";

enum ControlId : int {
    IDC_TAB = 1001,
    IDC_OK = 1002,
    IDC_CANCEL = 1003,
    IDC_APPLY = 1004,

    IDC_CHK_ENABLED = 1101,
    IDC_TRK_DWELL = 1102,
    IDC_TRK_THRESHOLD = 1103,
    IDC_CMB_MODE = 1104,
    IDC_CHK_RING = 1105,
    IDC_CHK_DOUBLE_DWELL = 1106,
    IDC_CHK_EXPLORER_DEFAULT = 1107,
    IDC_CHK_LEARNING = 1108,
    IDC_CHK_STARTUP = 1109,
    IDC_EDT_BLACKLIST = 1110,
    IDC_CHK_SCROLL_DRAG = 1111,
    IDC_TRK_SCROLL_RELEASE = 1112,

    IDC_EDT_MIN_SAMPLES = 1201,
    IDC_EDT_CONFIDENCE = 1202,
    IDC_LST_RULES = 1203,
    IDC_BTN_RULE_AUTO = 1204,
    IDC_BTN_RULE_SINGLE = 1205,
    IDC_BTN_RULE_DOUBLE = 1206,
    IDC_BTN_RULE_DISABLE = 1207,
    IDC_BTN_RULE_DELETE = 1208,
    IDC_BTN_RULE_CLEAR = 1209,
};

std::wstring formatFixed1(double val) {
    wchar_t buf[32] = {};
    swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.1f", val);
    return buf;
}

std::wstring formatFixed2(double val) {
    wchar_t buf[32] = {};
    swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.2f", val);
    return buf;
}

std::wstring overrideLabel(RuleOverride mode) {
    switch (mode) {
        case RuleOverride::Auto:        return L"自動學習";
        case RuleOverride::ForceSingle: return L"強制單擊";
        case RuleOverride::ForceDouble: return L"強制雙擊";
        case RuleOverride::Disabled:    return L"停用";
        default:                        return L"自動學習";
    }
}

std::wstring predictedLabel(PredictedAction action) {
    switch (action) {
        case PredictedAction::SingleClick:   return L"單擊";
        case PredictedAction::DoubleClick:   return L"雙擊";
        case PredictedAction::ScrollBarDrag: return L"捲軸拖曳";
        case PredictedAction::None:          return L"停用";
        default:                             return L"單擊";
    }
}

std::wstring hotkeyName(int vk) {
    if (vk >= VK_F1 && vk <= VK_F12) {
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    }
    return L"VK_" + std::to_wstring(vk);
}
}  // namespace

SettingsDialog::~SettingsDialog() {
    close();
}

void SettingsDialog::show(HINSTANCE hInstance,
                          HWND parent,
                          const AppConfig& currentCfg,
                          const HabitLearner& currentLearner,
                          SettingsCallbacks callbacks) {
    callbacks_ = std::move(callbacks);
    workingCfg_ = currentCfg;
    workingLearner_ = currentLearner;
    hInstance_ = hInstance;

    if (hwnd_) {
        loadFromState();
        populateRulesList();
        if (callbacks_.getLastContext) {
            ContextKey ctx = callbacks_.getLastContext();
            updateLastContextLabel(ctx, workingLearner_.predict(ctx, workingCfg_, false));
        }
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        return;
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance_;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kSettingsClassName;
    wc.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(101));
    RegisterClassExW(&wc);

    HDC screenDc = GetDC(nullptr);
    dpi_ = GetDeviceCaps(screenDc, LOGPIXELSX);
    ReleaseDC(nullptr, screenDc);
    if (dpi_ <= 0) dpi_ = 96;

    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        font_ = CreateFontIndirectW(&ncm.lfMessageFont);
        LOGFONTW boldLf = ncm.lfMessageFont;
        boldLf.lfWeight = FW_SEMIBOLD;
        boldFont_ = CreateFontIndirectW(&boldLf);
    } else {
        font_ = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        boldFont_ = font_;
    }

    int winW = sc(660);
    int winH = sc(624);
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int posX = std::max(0, (screenW - winW) / 2);
    int posY = std::max(0, (screenH - winH) / 2);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, winW, winH };
    AdjustWindowRectEx(&rc, style, FALSE, 0);

    hwnd_ = CreateWindowExW(
        0, kSettingsClassName, L"SmartMouseClicker 設定",
        style, posX, posY, rc.right - rc.left, rc.bottom - rc.top,
        parent, nullptr, hInstance_, this);
    if (!hwnd_) return;

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetForegroundWindow(hwnd_);
}

void SettingsDialog::close() {
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
    if (font_ && font_ != GetStockObject(DEFAULT_GUI_FONT)) {
        if (boldFont_ && boldFont_ != font_) {
            DeleteObject(boldFont_);
        }
        DeleteObject(font_);
    }
    font_ = nullptr;
    boldFont_ = nullptr;
    tab1Controls_.clear();
    tab2Controls_.clear();
    listedKeys_.clear();
}

void SettingsDialog::refreshLiveInfo(const ContextKey& lastCtx, const HabitLearner& learner) {
    if (!hwnd_) return;
    workingLearner_ = learner;
    updateLastContextLabel(lastCtx, workingLearner_.predict(lastCtx, workingCfg_, false));
    if (activeTab_ == 1) {
        populateRulesList();
    }
}

void SettingsDialog::refreshContextOnly(const ContextKey& lastCtx, PredictedAction pred) {
    if (!hwnd_) return;
    updateLastContextLabel(lastCtx, pred);
}

HWND SettingsDialog::createCtrl(const wchar_t* cls,
                                const wchar_t* text,
                                DWORD style,
                                DWORD exStyle,
                                int x, int y, int w, int h,
                                int id,
                                HWND parent) {
    HWND ctrl = CreateWindowExW(
        exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
        sc(x), sc(y), sc(w), sc(h),
        parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        hInstance_, nullptr);
    if (ctrl && font_) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    }
    return ctrl;
}

void SettingsDialog::createControls(HWND hWnd) {
    tab_ = createCtrl(WC_TABCONTROLW, L"", WS_TABSTOP | WS_CLIPSIBLINGS, 0, 12, 10, 636, 564, IDC_TAB, hWnd);

    TCITEMW tie = {};
    tie.mask = TCIF_TEXT;
    wchar_t tabText1[] = L"基本設定";
    wchar_t tabText2[] = L"習慣規則管理";
    tie.pszText = tabText1;
    SendMessageW(tab_, TCM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&tie));
    tie.pszText = tabText2;
    SendMessageW(tab_, TCM_INSERTITEMW, 1, reinterpret_cast<LPARAM>(&tie));

    // Bottom dialog buttons
    btnOk_ = createCtrl(L"BUTTON", L"確定", BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 388, 584, 80, 30, IDC_OK, hWnd);
    btnCancel_ = createCtrl(L"BUTTON", L"取消", BS_PUSHBUTTON | WS_TABSTOP, 0, 478, 584, 80, 30, IDC_CANCEL, hWnd);
    btnApply_ = createCtrl(L"BUTTON", L"套用", BS_PUSHBUTTON | WS_TABSTOP, 0, 568, 584, 80, 30, IDC_APPLY, hWnd);

    // -------------------- Tab 1: Basic Settings --------------------
    auto addT1 = [&](HWND c) { if (c) tab1Controls_.push_back(c); return c; };

    chkEnabled_ = addT1(createCtrl(L"BUTTON", L"啟用自動點擊（滑鼠停頓後自動觸發左鍵）",
                                   BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 48, 500, 24, IDC_CHK_ENABLED, hWnd));
    if (boldFont_) SendMessageW(chkEnabled_, WM_SETFONT, reinterpret_cast<WPARAM>(boldFont_), TRUE);

    addT1(createCtrl(L"STATIC", L"停頓觸發秒數：", 0, 0, 30, 86, 130, 22, 0, hWnd));
    trkDwell_ = addT1(createCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP,
                                 0, 162, 80, 370, 32, IDC_TRK_DWELL, hWnd));
    SendMessageW(trkDwell_, TBM_SETRANGE, TRUE, MAKELONG(3, 60));  // 0.15s .. 3.00s in 0.05s steps
    SendMessageW(trkDwell_, TBM_SETTICFREQ, 5, 0);
    SendMessageW(trkDwell_, TBM_SETPAGESIZE, 0, 2);
    lblDwellVal_ = addT1(createCtrl(L"STATIC", L"0.60 秒", SS_RIGHT, 0, 540, 86, 84, 22, 0, hWnd));
    if (boldFont_) SendMessageW(lblDwellVal_, WM_SETFONT, reinterpret_cast<WPARAM>(boldFont_), TRUE);
    addT1(createCtrl(L"STATIC", L"範圍：0.15 秒（極快）～ 3.00 秒（較慢），步進 0.05 秒（捲軸抓起共用此秒數）", 0, 0, 164, 112, 460, 18, 0, hWnd));

    addT1(createCtrl(L"STATIC", L"防抖移動門檻：", 0, 0, 30, 144, 130, 22, 0, hWnd));
    trkThreshold_ = addT1(createCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP,
                                     0, 162, 138, 370, 32, IDC_TRK_THRESHOLD, hWnd));
    SendMessageW(trkThreshold_, TBM_SETRANGE, TRUE, MAKELONG(2, 40));
    SendMessageW(trkThreshold_, TBM_SETTICFREQ, 4, 0);
    lblThresholdVal_ = addT1(createCtrl(L"STATIC", L"6 px", SS_RIGHT, 0, 540, 144, 84, 22, 0, hWnd));
    if (boldFont_) SendMessageW(lblThresholdVal_, WM_SETFONT, reinterpret_cast<WPARAM>(boldFont_), TRUE);

    addT1(createCtrl(L"STATIC", L"點擊模式：", 0, 0, 30, 188, 130, 22, 0, hWnd));
    cmbMode_ = addT1(createCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                0, 164, 184, 300, 120, IDC_CMB_MODE, hWnd));
    SendMessageW(cmbMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"智慧習慣判斷（自動單擊／雙擊）"));
    SendMessageW(cmbMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"一律單擊（僅左鍵單擊）"));
    SendMessageW(cmbMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"一律雙擊（僅左鍵雙擊）"));

    chkRing_ = addT1(createCtrl(L"BUTTON", L"游標旁顯示倒數進度環（藍＝單擊／橘＝雙擊／綠＝捲軸拖曳）",
                                BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 226, 595, 24, IDC_CHK_RING, hWnd));
    chkScrollDrag_ = addT1(createCtrl(L"BUTTON", L"移到捲軸自動按住拖曳（共用停頓秒數，綠色進度環）",
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 256, 595, 24, IDC_CHK_SCROLL_DRAG, hWnd));

    addT1(createCtrl(L"STATIC", L"離開捲軸放開秒數：", 0, 0, 48, 290, 130, 22, 0, hWnd));
    trkScrollRelease_ = addT1(createCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP,
                                         0, 180, 284, 352, 32, IDC_TRK_SCROLL_RELEASE, hWnd));
    SendMessageW(trkScrollRelease_, TBM_SETRANGE, TRUE, MAKELONG(3, 60));  // 0.15s .. 3.00s in 0.05s steps
    SendMessageW(trkScrollRelease_, TBM_SETTICFREQ, 5, 0);
    SendMessageW(trkScrollRelease_, TBM_SETPAGESIZE, 0, 2);
    lblScrollReleaseVal_ = addT1(createCtrl(L"STATIC", L"0.50 秒", SS_RIGHT, 0, 540, 290, 84, 22, 0, hWnd));
    if (boldFont_) SendMessageW(lblScrollReleaseVal_, WM_SETFONT, reinterpret_cast<WPARAM>(boldFont_), TRUE);
    addT1(createCtrl(L"STATIC", L"需偏離捲軸超過 120px 且持續此秒數才自動放開（按 Esc／實體鍵可立即放開）",
                     0, 0, 182, 316, 442, 18, 0, hWnd));

    chkDoubleDwell_ = addT1(createCtrl(L"BUTTON", L"免按鍵二次停頓自動補雙擊（2.5 秒內微移再停同處即雙擊並學習）",
                                       BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 346, 595, 24, IDC_CHK_DOUBLE_DWELL, hWnd));
    chkExplorerDefault_ = addT1(createCtrl(L"BUTTON", L"桌面與檔案總管清單項目預設為雙擊（冷啟動預設）",
                                           BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 376, 580, 24, IDC_CHK_EXPLORER_DEFAULT, hWnd));
    chkLearning_ = addT1(createCtrl(L"BUTTON", L"啟用使用者習慣學習（觀察手動點擊／補點／二次停頓）",
                                    BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 406, 580, 24, IDC_CHK_LEARNING, hWnd));
    chkStartup_ = addT1(createCtrl(L"BUTTON", L"Windows 開機時自動啟動",
                                   BS_AUTOCHECKBOX | WS_TABSTOP, 0, 30, 436, 580, 24, IDC_CHK_STARTUP, hWnd));

    addT1(createCtrl(L"STATIC", L"停用程式黑名單（以逗號分隔，例如 game.exe, photopea.exe）：",
                     0, 0, 30, 472, 590, 20, 0, hWnd));
    edtBlacklist_ = addT1(createCtrl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
                                     WS_EX_CLIENTEDGE, 30, 494, 594, 26, IDC_EDT_BLACKLIST, hWnd));

    lblHotkeyHint_ = addT1(createCtrl(L"STATIC", L"全域暫停／恢復快捷鍵：F8　（按住 Ctrl / Shift / Alt 時也會暫停倒數）",
                                      0, 0, 30, 528, 594, 18, 0, hWnd));
    lblStoragePath_ = addT1(createCtrl(L"STATIC", L"", SS_PATHELLIPSIS, 0, 30, 548, 594, 18, 0, hWnd));

    // -------------------- Tab 2: Habit Rules Management --------------------
    auto addT2 = [&](HWND c) { if (c) tab2Controls_.push_back(c); return c; };

    addT2(createCtrl(L"STATIC", L"最少觀察次數：", 0, 0, 30, 52, 110, 22, 0, hWnd));
    edtMinSamples_ = addT2(createCtrl(L"EDIT", L"3", ES_NUMBER | WS_TABSTOP | ES_CENTER,
                                      WS_EX_CLIENTEDGE, 142, 48, 52, 24, IDC_EDT_MIN_SAMPLES, hWnd));

    addT2(createCtrl(L"STATIC", L"雙擊信心門檻 (%)：", 0, 0, 220, 52, 130, 22, 0, hWnd));
    edtConfidence_ = addT2(createCtrl(L"EDIT", L"70", ES_NUMBER | WS_TABSTOP | ES_CENTER,
                                      WS_EX_CLIENTEDGE, 354, 48, 56, 24, IDC_EDT_CONFIDENCE, hWnd));
    addT2(createCtrl(L"STATIC", L"(建議 3 次 / 70%，未達門檻保守單擊)", 0, 0, 420, 52, 214, 22, 0, hWnd));

    lstRules_ = addT2(createCtrl(WC_LISTVIEWW, L"",
                                 LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                                 WS_EX_CLIENTEDGE, 28, 82, 602, 398, IDC_LST_RULES, hWnd));
    ListView_SetExtendedListViewStyle(lstRules_, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

    struct ColDef { const wchar_t* title; int width; int fmt; };
    const ColDef cols[] = {
        { L"程式",     116, LVCFMT_LEFT },
        { L"視窗類別", 136, LVCFMT_LEFT },
        { L"元件類型",  92, LVCFMT_LEFT },
        { L"單擊",      54, LVCFMT_RIGHT },
        { L"雙擊",      54, LVCFMT_RIGHT },
        { L"預測",      64, LVCFMT_CENTER },
        { L"覆寫",      80, LVCFMT_CENTER },
    };
    for (int i = 0; i < static_cast<int>(sizeof(cols) / sizeof(cols[0])); ++i) {
        LVCOLUMNW lvc = {};
        lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        lvc.fmt = cols[i].fmt;
        lvc.cx = sc(cols[i].width);
        lvc.pszText = const_cast<wchar_t*>(cols[i].title);
        SendMessageW(lstRules_, LVM_INSERTCOLUMNW, i, reinterpret_cast<LPARAM>(&lvc));
    }

    btnRuleAuto_    = addT2(createCtrl(L"BUTTON", L"設為自動", BS_PUSHBUTTON | WS_TABSTOP, 0,  28, 492, 92, 28, IDC_BTN_RULE_AUTO, hWnd));
    btnRuleSingle_  = addT2(createCtrl(L"BUTTON", L"強制單擊", BS_PUSHBUTTON | WS_TABSTOP, 0, 128, 492, 92, 28, IDC_BTN_RULE_SINGLE, hWnd));
    btnRuleDouble_  = addT2(createCtrl(L"BUTTON", L"強制雙擊", BS_PUSHBUTTON | WS_TABSTOP, 0, 228, 492, 92, 28, IDC_BTN_RULE_DOUBLE, hWnd));
    btnRuleDisable_ = addT2(createCtrl(L"BUTTON", L"停用此區", BS_PUSHBUTTON | WS_TABSTOP, 0, 328, 492, 92, 28, IDC_BTN_RULE_DISABLE, hWnd));
    btnRuleDelete_  = addT2(createCtrl(L"BUTTON", L"刪除選取", BS_PUSHBUTTON | WS_TABSTOP, 0, 428, 492, 92, 28, IDC_BTN_RULE_DELETE, hWnd));
    btnRuleClear_   = addT2(createCtrl(L"BUTTON", L"全部清空", BS_PUSHBUTTON | WS_TABSTOP, 0, 538, 492, 92, 28, IDC_BTN_RULE_CLEAR, hWnd));

    lblLastContext_ = addT2(createCtrl(L"STATIC", L"最近偵測情境：（尚未偵測）",
                                       SS_PATHELLIPSIS, 0, 28, 534, 602, 22, 0, hWnd));

    switchTab(0);
}

void SettingsDialog::switchTab(int tabIndex) {
    activeTab_ = (tabIndex == 1) ? 1 : 0;
    for (HWND c : tab1Controls_) {
        ShowWindow(c, activeTab_ == 0 ? SW_SHOW : SW_HIDE);
    }
    for (HWND c : tab2Controls_) {
        ShowWindow(c, activeTab_ == 1 ? SW_SHOW : SW_HIDE);
    }
    if (activeTab_ == 1) {
        populateRulesList();
    }
}

void SettingsDialog::loadFromState() {
    workingCfg_.clamp();
    SendMessageW(chkEnabled_, BM_SETCHECK, workingCfg_.enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    int dwellPos = std::clamp((workingCfg_.dwellTimeMs + 25) / 50, 3, 60);
    SendMessageW(trkDwell_, TBM_SETPOS, TRUE, dwellPos);
    SendMessageW(trkThreshold_, TBM_SETPOS, TRUE, std::clamp(workingCfg_.moveThresholdPx, 2, 40));
    SendMessageW(cmbMode_, CB_SETCURSEL, static_cast<int>(workingCfg_.clickMode), 0);

    SendMessageW(chkRing_, BM_SETCHECK, workingCfg_.showProgressRing ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkScrollDrag_, BM_SETCHECK, workingCfg_.autoScrollBarDragEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    int relPos = std::clamp((workingCfg_.scrollBarReleaseMs + 25) / 50, 3, 60);
    SendMessageW(trkScrollRelease_, TBM_SETPOS, TRUE, relPos);
    EnableWindow(trkScrollRelease_, workingCfg_.autoScrollBarDragEnabled ? TRUE : FALSE);
    EnableWindow(lblScrollReleaseVal_, workingCfg_.autoScrollBarDragEnabled ? TRUE : FALSE);

    SendMessageW(chkDoubleDwell_, BM_SETCHECK, workingCfg_.painFreeDoubleDwellEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkExplorerDefault_, BM_SETCHECK, workingCfg_.desktopExplorerDefaultDouble ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkLearning_, BM_SETCHECK, workingCfg_.learningEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkStartup_, BM_SETCHECK, workingCfg_.startWithWindows ? BST_CHECKED : BST_UNCHECKED, 0);

    std::wstring blText = utf8ToWide(joinProcessListCsv(workingCfg_.blacklistedProcesses));
    SetWindowTextW(edtBlacklist_, blText.c_str());

    SetWindowTextW(edtMinSamples_, std::to_wstring(workingCfg_.minSamplesForAutoDouble).c_str());
    SetWindowTextW(edtConfidence_, std::to_wstring(workingCfg_.doubleClickConfidencePercent).c_str());

    std::wstring hint = L"全域暫停／恢復快捷鍵：" + hotkeyName(workingCfg_.pauseHotkeyVk) +
                        L"　（按住 Ctrl / Shift / Alt 時自動取消倒數）";
    SetWindowTextW(lblHotkeyHint_, hint.c_str());

    if (callbacks_.getConfigPath) {
        std::wstring path = L"設定檔位置：" + callbacks_.getConfigPath();
        SetWindowTextW(lblStoragePath_, path.c_str());
    }

    updateSliderLabels();
}

void SettingsDialog::updateSliderLabels() {
    int dwellPos = static_cast<int>(SendMessageW(trkDwell_, TBM_GETPOS, 0, 0));
    std::wstring dwellText = formatFixed2((dwellPos * 50) / 1000.0) + L" 秒";
    SetWindowTextW(lblDwellVal_, dwellText.c_str());

    int thPos = static_cast<int>(SendMessageW(trkThreshold_, TBM_GETPOS, 0, 0));
    std::wstring thText = std::to_wstring(thPos) + L" px";
    SetWindowTextW(lblThresholdVal_, thText.c_str());

    int relPos = static_cast<int>(SendMessageW(trkScrollRelease_, TBM_GETPOS, 0, 0));
    std::wstring relText = formatFixed2((relPos * 50) / 1000.0) + L" 秒";
    SetWindowTextW(lblScrollReleaseVal_, relText.c_str());
}

void SettingsDialog::readControlsToWorking() {
    workingCfg_.enabled = (SendMessageW(chkEnabled_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int dwellPos = static_cast<int>(SendMessageW(trkDwell_, TBM_GETPOS, 0, 0));
    workingCfg_.dwellTimeMs = dwellPos * 50;
    workingCfg_.moveThresholdPx = static_cast<int>(SendMessageW(trkThreshold_, TBM_GETPOS, 0, 0));

    int modeSel = static_cast<int>(SendMessageW(cmbMode_, CB_GETCURSEL, 0, 0));
    if (modeSel >= 0 && modeSel <= 2) {
        workingCfg_.clickMode = static_cast<ClickMode>(modeSel);
    }

    workingCfg_.showProgressRing = (SendMessageW(chkRing_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    workingCfg_.autoScrollBarDragEnabled = (SendMessageW(chkScrollDrag_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int relPos = static_cast<int>(SendMessageW(trkScrollRelease_, TBM_GETPOS, 0, 0));
    workingCfg_.scrollBarReleaseMs = relPos * 50;
    workingCfg_.painFreeDoubleDwellEnabled = (SendMessageW(chkDoubleDwell_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    workingCfg_.desktopExplorerDefaultDouble = (SendMessageW(chkExplorerDefault_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    workingCfg_.learningEnabled = (SendMessageW(chkLearning_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    workingCfg_.startWithWindows = (SendMessageW(chkStartup_, BM_GETCHECK, 0, 0) == BST_CHECKED);

    int blLen = GetWindowTextLengthW(edtBlacklist_);
    std::wstring blWide(static_cast<size_t>(std::max(0, blLen)) + 1, L'\0');
    GetWindowTextW(edtBlacklist_, blWide.data(), static_cast<int>(blWide.size()));
    blWide.resize(static_cast<size_t>(std::max(0, blLen)));
    workingCfg_.blacklistedProcesses = parseProcessListCsv(wideToUtf8(blWide));

    wchar_t numBuf[32] = {};
    GetWindowTextW(edtMinSamples_, numBuf, 31);
    int minSamples = _wtoi(numBuf);
    if (minSamples > 0) workingCfg_.minSamplesForAutoDouble = minSamples;

    GetWindowTextW(edtConfidence_, numBuf, 31);
    int confidence = _wtoi(numBuf);
    if (confidence > 0) workingCfg_.doubleClickConfidencePercent = confidence;

    workingCfg_.clamp();
}

void SettingsDialog::populateRulesList() {
    if (!lstRules_) return;
    SendMessageW(lstRules_, WM_SETREDRAW, FALSE, 0);
    SendMessageW(lstRules_, LVM_DELETEALLITEMS, 0, 0);
    listedKeys_.clear();

    AppConfig tempCfg = workingCfg_;
    tempCfg.clickMode = ClickMode::Smart;

    int row = 0;
    for (const auto& [key, st] : workingLearner_.rules()) {
        ContextKey ctx = ContextKey::fromKey(key);
        listedKeys_.push_back(key);

        std::wstring proc = utf8ToWide(ctx.processName);
        std::wstring cls = utf8ToWide(ctx.windowClass);
        std::wstring ctrl = utf8ToWide(ctx.controlType);
        std::wstring singleStr = formatFixed1(st.singleScore);
        std::wstring doubleStr = formatFixed1(st.doubleScore);
        std::wstring predStr = predictedLabel(workingLearner_.predict(ctx, tempCfg, false));
        std::wstring overStr = overrideLabel(st.overrideMode);

        LVITEMW lvi = {};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = row;
        lvi.iSubItem = 0;
        lvi.pszText = const_cast<wchar_t*>(proc.c_str());
        SendMessageW(lstRules_, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&lvi));

        auto setSub = [&](int col, const std::wstring& txt) {
            LVITEMW si = {};
            si.iSubItem = col;
            si.pszText = const_cast<wchar_t*>(txt.c_str());
            SendMessageW(lstRules_, LVM_SETITEMTEXTW, row, reinterpret_cast<LPARAM>(&si));
        };
        setSub(1, cls);
        setSub(2, ctrl);
        setSub(3, singleStr);
        setSub(4, doubleStr);
        setSub(5, predStr);
        setSub(6, overStr);
        ++row;
    }

    SendMessageW(lstRules_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lstRules_, nullptr, TRUE);
}

void SettingsDialog::setSelectedRuleOverride(RuleOverride mode) {
    int sel = static_cast<int>(SendMessageW(lstRules_, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
    if (sel < 0 || static_cast<size_t>(sel) >= listedKeys_.size()) return;
    workingLearner_.setOverrideByKey(listedKeys_[static_cast<size_t>(sel)], mode);
    populateRulesList();
    ListView_SetItemState(lstRules_, sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

void SettingsDialog::deleteSelectedRule() {
    int sel = static_cast<int>(SendMessageW(lstRules_, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
    if (sel < 0 || static_cast<size_t>(sel) >= listedKeys_.size()) return;
    workingLearner_.removeRuleByKey(listedKeys_[static_cast<size_t>(sel)]);
    populateRulesList();
}

void SettingsDialog::clearAllRules() {
    int ans = MessageBoxW(hwnd_, L"確定要清除所有已學習的習慣規則與覆寫設定嗎？",
                          L"SmartMouseClicker", MB_YESNO | MB_ICONQUESTION);
    if (ans == IDYES) {
        workingLearner_.clearAll();
        populateRulesList();
    }
}

void SettingsDialog::updateLastContextLabel(const ContextKey& ctx, PredictedAction pred) {
    if (!lblLastContext_) return;
    if (!ctx.isValid()) {
        SetWindowTextW(lblLastContext_, L"最近偵測情境：（尚未偵測）");
        return;
    }
    std::wstring msg = L"最近偵測情境：" + utf8ToWide(ctx.processName) + L" | " +
                       utf8ToWide(ctx.windowClass) + L" | " +
                       utf8ToWide(ctx.controlType) +
                       L"  →  將執行：" + predictedLabel(pred);
    SetWindowTextW(lblLastContext_, msg.c_str());
}

void SettingsDialog::applyChanges(bool closeAfter) {
    readControlsToWorking();
    if (callbacks_.onApply) {
        callbacks_.onApply(workingCfg_, workingLearner_);
    }
    if (closeAfter) {
        close();
    } else {
        loadFromState();
        populateRulesList();
    }
}

LRESULT CALLBACK SettingsDialog::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsDialog* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsDialog*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handleMessage(hWnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT SettingsDialog::handleMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            createControls(hWnd);
            loadFromState();
            populateRulesList();
            if (callbacks_.getLastContext) {
                ContextKey ctx = callbacks_.getLastContext();
                updateLastContextLabel(ctx, workingLearner_.predict(ctx, workingCfg_, false));
            }
            return 0;

        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lParam) == trkDwell_ ||
                reinterpret_cast<HWND>(lParam) == trkThreshold_ ||
                reinterpret_cast<HWND>(lParam) == trkScrollRelease_) {
                updateSliderLabels();
            }
            return 0;

        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lParam);
            if (nm && nm->idFrom == IDC_TAB && nm->code == TCN_SELCHANGE) {
                int sel = static_cast<int>(SendMessageW(tab_, TCM_GETCURSEL, 0, 0));
                switchTab(sel);
            }
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            switch (id) {
                case IDC_OK:               applyChanges(true); return 0;
                case IDC_APPLY:            applyChanges(false); return 0;
                case IDC_CANCEL:           close(); return 0;
                case IDC_CHK_SCROLL_DRAG: {
                    BOOL en = (SendMessageW(chkScrollDrag_, BM_GETCHECK, 0, 0) == BST_CHECKED) ? TRUE : FALSE;
                    EnableWindow(trkScrollRelease_, en);
                    EnableWindow(lblScrollReleaseVal_, en);
                    return 0;
                }
                case IDC_BTN_RULE_AUTO:    setSelectedRuleOverride(RuleOverride::Auto); return 0;
                case IDC_BTN_RULE_SINGLE:  setSelectedRuleOverride(RuleOverride::ForceSingle); return 0;
                case IDC_BTN_RULE_DOUBLE:  setSelectedRuleOverride(RuleOverride::ForceDouble); return 0;
                case IDC_BTN_RULE_DISABLE: setSelectedRuleOverride(RuleOverride::Disabled); return 0;
                case IDC_BTN_RULE_DELETE:  deleteSelectedRule(); return 0;
                case IDC_BTN_RULE_CLEAR:   clearAllRules(); return 0;
                default: break;
            }
            break;
        }

        case WM_CLOSE:
            close();
            return 0;

        case WM_DESTROY:
            hwnd_ = nullptr;
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace smc::win32
