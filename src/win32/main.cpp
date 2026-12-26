#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>

#include "TrayApp.h"

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#endif

namespace {
void enableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;

    using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
    auto setCtx = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (setCtx) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (DPI_AWARENESS_CONTEXT)-4
        if (setCtx(reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-4)))) {
            return;
        }
    }

    using SetProcessDPIAwareFn = BOOL(WINAPI*)();
    auto setLegacy = reinterpret_cast<SetProcessDPIAwareFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDPIAware")));
    if (setLegacy) {
        setLegacy();
    }
}
}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    enableDpiAwareness();

    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"SmartMouseClicker_Mutex_v2");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    int exitCode = 0;
    {
        smc::win32::TrayApp app;
        if (!app.init(hInstance)) {
            MessageBoxW(nullptr, L"SmartMouseClicker 初始化失敗。", L"SmartMouseClicker",
                        MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else {
            exitCode = app.run();
        }
    }

    CloseHandle(mutex);
    return exitCode;
}
