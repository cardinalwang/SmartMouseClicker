#include "UiContextProbe.h"
#include "StringUtil.h"
#include "../core/ScrollBarHeuristic.h"

#include <ole2.h>
#include <uiautomation.h>

#include <chrono>
#include <cstdlib>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "uiautomationcore.lib")
#endif

namespace smc::win32 {

namespace {
int64_t monotonicMs() {
    return static_cast<int64_t>(GetTickCount64());
}

struct EnumFindData {
    POINT pt = {};
    HWND ignoreHwnd = nullptr;
    HWND found = nullptr;
};

BOOL CALLBACK enumWindowsAtPointProc(HWND hwnd, LPARAM lParam) {
    auto* data = reinterpret_cast<EnumFindData*>(lParam);
    if (!hwnd || hwnd == data->ignoreHwnd) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || !IsWindowEnabled(hwnd)) return TRUE;

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TRANSPARENT) != 0 && (exStyle & WS_EX_LAYERED) != 0) {
        return TRUE;
    }

    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc) || !PtInRect(&rc, data->pt)) {
        return TRUE;
    }

    data->found = hwnd;
    return FALSE;
}

HWND refineChildAtPoint(HWND top, POINT pt) {
    HWND cur = top;
    for (int depth = 0; depth < 8 && cur; ++depth) {
        POINT clientPt = pt;
        ScreenToClient(cur, &clientPt);
        HWND child = ChildWindowFromPointEx(
            cur, clientPt, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (!child || child == cur) break;
        cur = child;
    }
    return cur;
}

bool isRectHorizontalScrollBar(const RECT& br) {
    long w = br.right - br.left;
    long h = br.bottom - br.top;
    return (w > 0 && h > 0 && (w * 2 > h * 3));
}

bool isScrollBarInfoVisibleAndInTrack(const SCROLLBARINFO& sbi, POINT pt, bool horizontal) {
    constexpr DWORD kHiddenMask =
        STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN | STATE_SYSTEM_UNAVAILABLE;
    if ((sbi.rgstate[0] & kHiddenMask) != 0) {
        return false;
    }
    if (!PtInRect(&sbi.rcScrollBar, pt)) {
        return false;
    }
    if (horizontal) {
        return pt.x >= (sbi.rcScrollBar.left + sbi.dxyLineButton) &&
               pt.x <= (sbi.rcScrollBar.right - sbi.dxyLineButton);
    }
    return pt.y >= (sbi.rcScrollBar.top + sbi.dxyLineButton) &&
           pt.y <= (sbi.rcScrollBar.bottom - sbi.dxyLineButton);
}

int getWindowDpiSafe(HWND hwnd) {
    if (hwnd) {
        HDC dc = GetDC(hwnd);
        if (dc) {
            int dpi = GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(hwnd, dc);
            if (dpi > 0) return dpi;
        }
    }
    HDC screenDc = GetDC(nullptr);
    if (screenDc) {
        int dpi = GetDeviceCaps(screenDc, LOGPIXELSX);
        ReleaseDC(nullptr, screenDc);
        if (dpi > 0) return dpi;
    }
    return 96;
}
}  // namespace

UiContextProbe::UiContextProbe() : selfPid_(GetCurrentProcessId()) {}

UiContextProbe::~UiContextProbe() {
    stop();
}

void UiContextProbe::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) return;
    running_ = true;
    worker_ = std::thread(&UiContextProbe::workerLoop, this);
}

void UiContextProbe::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        running_ = false;
    }
    cv_.notify_all();
    doneCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

uint64_t UiContextProbe::requestAsyncProbe(POINT pt) {
    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return 0;
        pendingPt_ = pt;
        hasPending_ = true;
        seq = ++requestSeq_;
    }
    cv_.notify_one();
    return seq;
}

ProbeResult UiContextProbe::getCachedResult(POINT pt, int maxDistPx, uint64_t minSeq) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (latest_.valid &&
        latest_.seq >= minSeq &&
        std::abs(latest_.x - pt.x) <= maxDistPx &&
        std::abs(latest_.y - pt.y) <= maxDistPx) {
        return latest_;
    }
    return ProbeResult{};
}

ProbeResult UiContextProbe::probeAt(POINT pt, int timeoutMs) {
    uint64_t targetSeq = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (latest_.valid &&
            std::abs(latest_.x - pt.x) <= 3 &&
            std::abs(latest_.y - pt.y) <= 3 &&
            (monotonicMs() - latest_.timestampMs) <= 250) {
            return latest_;
        }
        if (!running_) {
            return probeWindowOnly(pt, ignoredHwnd_.load());
        }
        pendingPt_ = pt;
        hasPending_ = true;
        targetSeq = ++requestSeq_;
    }
    cv_.notify_one();

    if (timeoutMs > 0) {
        std::unique_lock<std::mutex> lock(mutex_);
        bool ok = doneCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&]() {
            return !running_ || completedSeq_ >= targetSeq;
        });
        if (ok && latest_.valid &&
            latest_.seq >= targetSeq &&
            std::abs(latest_.x - pt.x) <= 6 &&
            std::abs(latest_.y - pt.y) <= 6) {
            return latest_;
        }
    }
    return probeWindowOnly(pt, ignoredHwnd_.load());
}

HWND UiContextProbe::windowFromPointIgnoring(POINT pt, HWND ignoreHwnd) {
    HWND hwnd = WindowFromPoint(pt);
    if (hwnd && hwnd != ignoreHwnd) {
        return hwnd;
    }
    if (!ignoreHwnd) {
        return hwnd;
    }
    EnumFindData data;
    data.pt = pt;
    data.ignoreHwnd = ignoreHwnd;
    EnumWindows(enumWindowsAtPointProc, reinterpret_cast<LPARAM>(&data));
    if (!data.found) {
        return nullptr;
    }
    return refineChildAtPoint(data.found, pt);
}

ProbeResult UiContextProbe::probeWindowOnly(POINT pt, HWND ignoreHwnd) {
    ProbeResult res;
    res.x = pt.x;
    res.y = pt.y;
    res.timestampMs = monotonicMs();

    HWND hwnd = windowFromPointIgnoring(pt, ignoreHwnd);
    if (!hwnd) {
        return res;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    res.isSelfProcess = (pid != 0 && pid == GetCurrentProcessId());
    res.context = ContextKey(
        queryProcessBaseName(pid),
        queryWindowClassUtf8(hwnd),
        "Unknown"
    );
    res.valid = res.context.isValid();
    return res;
}

std::string UiContextProbe::queryProcessBaseName(DWORD pid) {
    if (pid == 0) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t pathBuf[1024] = {};
    DWORD len = static_cast<DWORD>(sizeof(pathBuf) / sizeof(pathBuf[0]));
    std::string baseName;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &len) && len > 0) {
        std::wstring full(pathBuf, len);
        size_t pos = full.find_last_of(L"\\/");
        std::wstring file = (pos == std::wstring::npos) ? full : full.substr(pos + 1);
        baseName = toLowerAscii(wideToUtf8(file));
    }
    CloseHandle(hProc);
    return baseName;
}

std::string UiContextProbe::queryWindowClassUtf8(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t clsBuf[256] = {};
    int n = GetClassNameW(hwnd, clsBuf, static_cast<int>(sizeof(clsBuf) / sizeof(clsBuf[0])));
    if (n <= 0) return {};
    return wideToUtf8(std::wstring(clsBuf, static_cast<size_t>(n)));
}

std::string UiContextProbe::controlTypeToString(long id) {
    switch (id) {
        case UIA_ButtonControlTypeId:      return "Button";
        case UIA_CalendarControlTypeId:    return "Calendar";
        case UIA_CheckBoxControlTypeId:    return "CheckBox";
        case UIA_ComboBoxControlTypeId:    return "ComboBox";
        case UIA_EditControlTypeId:        return "Edit";
        case UIA_HyperlinkControlTypeId:   return "Hyperlink";
        case UIA_ImageControlTypeId:       return "Image";
        case UIA_ListItemControlTypeId:    return "ListItem";
        case UIA_ListControlTypeId:        return "List";
        case UIA_MenuControlTypeId:        return "Menu";
        case UIA_MenuBarControlTypeId:     return "MenuBar";
        case UIA_MenuItemControlTypeId:    return "MenuItem";
        case UIA_ProgressBarControlTypeId: return "ProgressBar";
        case UIA_RadioButtonControlTypeId: return "RadioButton";
        case UIA_ScrollBarControlTypeId:   return "ScrollBar";
        case UIA_SliderControlTypeId:      return "Slider";
        case UIA_SpinnerControlTypeId:     return "Spinner";
        case UIA_StatusBarControlTypeId:   return "StatusBar";
        case UIA_TabControlTypeId:         return "Tab";
        case UIA_TabItemControlTypeId:     return "TabItem";
        case UIA_TextControlTypeId:        return "Text";
        case UIA_ToolBarControlTypeId:     return "ToolBar";
        case UIA_ToolTipControlTypeId:     return "ToolTip";
        case UIA_TreeControlTypeId:        return "Tree";
        case UIA_TreeItemControlTypeId:    return "TreeItem";
        case UIA_CustomControlTypeId:      return "Custom";
        case UIA_GroupControlTypeId:       return "Group";
        case UIA_ThumbControlTypeId:       return "Thumb";
        case UIA_DataGridControlTypeId:    return "DataGrid";
        case UIA_DataItemControlTypeId:    return "DataItem";
        case UIA_DocumentControlTypeId:    return "Document";
        case UIA_SplitButtonControlTypeId: return "SplitButton";
        case UIA_WindowControlTypeId:      return "Window";
        case UIA_PaneControlTypeId:        return "Pane";
        case UIA_HeaderControlTypeId:      return "Header";
        case UIA_HeaderItemControlTypeId:  return "HeaderItem";
        case UIA_TableControlTypeId:       return "Table";
        case UIA_TitleBarControlTypeId:    return "TitleBar";
        case UIA_SeparatorControlTypeId:   return "Separator";
        default:                           return "Unknown";
    }
}

void UiContextProbe::workerLoop() {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* uia = nullptr;
    IUIAutomationTreeWalker* rawWalker = nullptr;
    if (SUCCEEDED(coHr) || coHr == RPC_E_CHANGED_MODE) {
        HRESULT hr = CoCreateInstance(
            CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&uia));
        if (FAILED(hr)) {
            uia = nullptr;
        } else {
            if (FAILED(uia->get_RawViewWalker(&rawWalker))) {
                rawWalker = nullptr;
            }
        }
    }

    while (true) {
        POINT pt = {};
        uint64_t seq = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&]() { return !running_ || hasPending_; });
            if (!running_) break;
            pt = pendingPt_;
            seq = requestSeq_;
            hasPending_ = false;
        }

        const HWND ignoreHwnd = ignoredHwnd_.load();
        HWND targetHwnd = windowFromPointIgnoring(pt, ignoreHwnd);
        ProbeResult res = probeWindowOnly(pt, ignoreHwnd);

        // Layer 1: UI Automation with overlay self-hit exclusion, identifier hints, and parent walk.
        if (uia && !res.isSelfProcess) {
            IUIAutomationElement* elem = nullptr;
            HRESULT hr = uia->ElementFromPoint(pt, &elem);
            if (SUCCEEDED(hr) && elem) {
                bool isIgnoredOverlay = false;
                UIA_HWND natHwnd = nullptr;
                if (SUCCEEDED(elem->get_CurrentNativeWindowHandle(&natHwnd)) &&
                    ignoreHwnd != nullptr &&
                    reinterpret_cast<HWND>(natHwnd) == ignoreHwnd) {
                    isIgnoredOverlay = true;
                }

                std::string elemClassName;
                BSTR cls = nullptr;
                if (SUCCEEDED(elem->get_CurrentClassName(&cls)) && cls) {
                    elemClassName = wideToUtf8(std::wstring(cls, SysStringLen(cls)));
                    SysFreeString(cls);
                    if (elemClassName == "SmartMouseClicker_OverlayRing") {
                        isIgnoredOverlay = true;
                    }
                }

                if (isIgnoredOverlay) {
                    elem->Release();
                    elem = nullptr;
                } else {
                    CONTROLTYPEID ctrlType = 0;
                    if (SUCCEEDED(elem->get_CurrentControlType(&ctrlType))) {
                        res.context.controlType = controlTypeToString(static_cast<long>(ctrlType));
                        if (ctrlType == UIA_ThumbControlTypeId ||
                            ctrlType == UIA_ScrollBarControlTypeId) {
                            RECT br = {};
                            if (SUCCEEDED(elem->get_CurrentBoundingRectangle(&br)) &&
                                isRectHorizontalScrollBar(br)) {
                                res.isHorizontalScrollBar = true;
                            }
                        } else if (ctrlType != UIA_ButtonControlTypeId) {
                            std::string autoId;
                            BSTR aid = nullptr;
                            if (SUCCEEDED(elem->get_CurrentAutomationId(&aid)) && aid) {
                                autoId = wideToUtf8(std::wstring(aid, SysStringLen(aid)));
                                SysFreeString(aid);
                            }
                            if (isScrollBarIdentifierHint(autoId) ||
                                isScrollBarIdentifierHint(elemClassName)) {
                                res.context.controlType = "ScrollBar";
                                RECT br = {};
                                if (SUCCEEDED(elem->get_CurrentBoundingRectangle(&br)) &&
                                    isRectHorizontalScrollBar(br)) {
                                    res.isHorizontalScrollBar = true;
                                }
                            } else if (rawWalker) {
                                // WPF / WinUI 3 / Qt scrollbars often return an inner child element.
                                IUIAutomationElement* cur = elem;
                                cur->AddRef();
                                for (int depth = 0; depth < 2; ++depth) {
                                    IUIAutomationElement* parent = nullptr;
                                    if (FAILED(rawWalker->GetParentElement(cur, &parent)) || !parent) {
                                        break;
                                    }
                                    cur->Release();
                                    cur = parent;
                                    CONTROLTYPEID parentType = 0;
                                    if (SUCCEEDED(cur->get_CurrentControlType(&parentType)) &&
                                        parentType == UIA_ScrollBarControlTypeId) {
                                        res.context.controlType = "ScrollBar";
                                        RECT br = {};
                                        if (SUCCEEDED(cur->get_CurrentBoundingRectangle(&br)) &&
                                            isRectHorizontalScrollBar(br)) {
                                            res.isHorizontalScrollBar = true;
                                        }
                                        break;
                                    }
                                }
                                cur->Release();
                            }
                        }
                    }

                    int pidVal = 0;
                    if (SUCCEEDED(elem->get_CurrentProcessId(&pidVal)) && pidVal > 0) {
                        DWORD elemPid = static_cast<DWORD>(pidVal);
                        res.isSelfProcess = (elemPid == selfPid_.load());
                        std::string elemProc = queryProcessBaseName(elemPid);
                        if (!elemProc.empty()) {
                            res.context.processName = std::move(elemProc);
                        }
                    }
                    if (res.context.windowClass.empty() && !elemClassName.empty()) {
                        res.context.windowClass = elemClassName;
                    }
                    elem->Release();
                    res.valid = res.context.isValid();
                }
            }
        }

        // Layer 2: Win32 scrollbar class check, GetScrollBarInfo, and WM_NCHITTEST fallback.
        if (!res.isSelfProcess &&
            res.context.controlType != "Thumb" &&
            res.context.controlType != "ScrollBar" &&
            res.context.controlType != "Button") {
            HWND cur = targetHwnd;
            for (int depth = 0; depth < 3 && cur; ++depth) {
                std::string clsName = queryWindowClassUtf8(cur);
                if (isScrollBarIdentifierHint(clsName)) {
                    RECT wr = {};
                    res.context.controlType = "ScrollBar";
                    if (GetWindowRect(cur, &wr)) {
                        res.isHorizontalScrollBar = isRectHorizontalScrollBar(wr);
                    }
                    break;
                }

                SCROLLBARINFO sbi = {};
                sbi.cbSize = sizeof(sbi);
                if (GetScrollBarInfo(cur, OBJID_VSCROLL, &sbi) &&
                    isScrollBarInfoVisibleAndInTrack(sbi, pt, false)) {
                    res.context.controlType = "ScrollBar";
                    res.isHorizontalScrollBar = false;
                    break;
                }

                sbi = {};
                sbi.cbSize = sizeof(sbi);
                if (GetScrollBarInfo(cur, OBJID_HSCROLL, &sbi) &&
                    isScrollBarInfoVisibleAndInTrack(sbi, pt, true)) {
                    res.context.controlType = "ScrollBar";
                    res.isHorizontalScrollBar = true;
                    break;
                }

                DWORD_PTR hit = 0;
                if (SendMessageTimeoutW(cur, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y),
                                        SMTO_ABORTIFHUNG, 30, &hit) != 0) {
                    if (hit == HTVSCROLL) {
                        res.context.controlType = "ScrollBar";
                        res.isHorizontalScrollBar = false;
                        break;
                    }
                    if (hit == HTHSCROLL) {
                        res.context.controlType = "ScrollBar";
                        res.isHorizontalScrollBar = true;
                        break;
                    }
                }

                cur = GetParent(cur);
            }
        }

        // Layer 3: Browser / Electron right-edge viewport scrollbar heuristic.
        if (!res.isSelfProcess &&
            res.context.controlType != "Thumb" &&
            res.context.controlType != "ScrollBar" &&
            targetHwnd != nullptr) {
            RECT cr = {};
            if (GetClientRect(targetHwnd, &cr)) {
                POINT corners[2] = { { cr.left, cr.top }, { cr.right, cr.bottom } };
                MapWindowPoints(targetHwnd, nullptr, corners, 2);
                RectInt screenClient = { corners[0].x, corners[0].y, corners[1].x, corners[1].y };
                int dpi = getWindowDpiSafe(targetHwnd);
                if (isBrowserRightEdgeScrollZone(
                        res.context.processName, res.context.windowClass,
                        res.context.controlType, pt.x, pt.y, screenClient, dpi)) {
                    res.context.controlType = "ScrollBar";
                    res.isHorizontalScrollBar = false;
                }
            }
        }

        res.seq = seq;
        res.timestampMs = monotonicMs();

        {
            std::lock_guard<std::mutex> lock(mutex_);
            latest_ = res;
            completedSeq_ = seq;
        }
        doneCv_.notify_all();
    }

    if (rawWalker) rawWalker->Release();
    if (uia) uia->Release();
    if (SUCCEEDED(coHr)) CoUninitialize();
}

}  // namespace smc::win32
