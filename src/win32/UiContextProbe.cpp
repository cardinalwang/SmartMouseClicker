#include "UiContextProbe.h"
#include "StringUtil.h"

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

void UiContextProbe::requestAsyncProbe(POINT pt) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        pendingPt_ = pt;
        hasPending_ = true;
        ++requestSeq_;
    }
    cv_.notify_one();
}

ProbeResult UiContextProbe::getCachedResult(POINT pt, int maxDistPx) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (latest_.valid &&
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
            std::abs(latest_.x - pt.x) <= 8 &&
            std::abs(latest_.y - pt.y) <= 8 &&
            (monotonicMs() - latest_.timestampMs) <= 400) {
            return latest_;
        }
        if (!running_) {
            return probeWindowOnly(pt);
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
            std::abs(latest_.x - pt.x) <= 12 &&
            std::abs(latest_.y - pt.y) <= 12) {
            return latest_;
        }
    }
    return probeWindowOnly(pt);
}

ProbeResult UiContextProbe::probeWindowOnly(POINT pt) {
    ProbeResult res;
    res.x = pt.x;
    res.y = pt.y;
    res.timestampMs = monotonicMs();

    HWND hwnd = WindowFromPoint(pt);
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
    if (SUCCEEDED(coHr) || coHr == RPC_E_CHANGED_MODE) {
        HRESULT hr = CoCreateInstance(
            CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&uia));
        if (FAILED(hr)) {
            uia = nullptr;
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

        ProbeResult res = probeWindowOnly(pt);
        if (uia && !res.isSelfProcess) {
            IUIAutomationElement* elem = nullptr;
            HRESULT hr = uia->ElementFromPoint(pt, &elem);
            if (SUCCEEDED(hr) && elem) {
                CONTROLTYPEID ctrlType = 0;
                if (SUCCEEDED(elem->get_CurrentControlType(&ctrlType))) {
                    res.context.controlType = controlTypeToString(static_cast<long>(ctrlType));
                    if (ctrlType == UIA_ThumbControlTypeId || ctrlType == UIA_ScrollBarControlTypeId) {
                        RECT br = {};
                        if (SUCCEEDED(elem->get_CurrentBoundingRectangle(&br))) {
                            long w = br.right - br.left;
                            long h = br.bottom - br.top;
                            if (w > 0 && h > 0 && (w * 2 > h * 3)) {
                                res.isHorizontalScrollBar = true;
                            }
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
                // If window class was empty or wrapper, keep the HWND class unless empty.
                if (res.context.windowClass.empty()) {
                    BSTR cls = nullptr;
                    if (SUCCEEDED(elem->get_CurrentClassName(&cls)) && cls) {
                        res.context.windowClass = wideToUtf8(std::wstring(cls, SysStringLen(cls)));
                        SysFreeString(cls);
                    }
                }
                elem->Release();
                res.valid = res.context.isValid();
            }
        }
        // Classic Win32 non-client scrollbar fallback (safe off the UI thread with timeout).
        if (!res.isSelfProcess &&
            res.context.controlType != "Thumb" &&
            res.context.controlType != "ScrollBar" &&
            res.context.controlType != "Button") {
            HWND hwnd = WindowFromPoint(pt);
            DWORD_PTR hit = 0;
            if (hwnd &&
                SendMessageTimeoutW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y),
                                    SMTO_ABORTIFHUNG, 30, &hit) != 0) {
                if (hit == HTVSCROLL) {
                    res.context.controlType = "ScrollBar";
                    res.isHorizontalScrollBar = false;
                } else if (hit == HTHSCROLL) {
                    res.context.controlType = "ScrollBar";
                    res.isHorizontalScrollBar = true;
                }
            }
        }
        res.timestampMs = monotonicMs();

        {
            std::lock_guard<std::mutex> lock(mutex_);
            latest_ = res;
            completedSeq_ = seq;
        }
        doneCv_.notify_all();
    }

    if (uia) uia->Release();
    if (SUCCEEDED(coHr)) CoUninitialize();
}

}  // namespace smc::win32
