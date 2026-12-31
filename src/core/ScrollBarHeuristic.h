#pragma once

#include "AppConfig.h"

#include <cmath>
#include <string>

namespace smc {

struct RectInt {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

inline bool containsAsciiCaseInsensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    return toLowerAscii(haystack).find(toLowerAscii(needle)) != std::string::npos;
}

inline bool isScrollBarIdentifierHint(const std::string& text) {
    if (text.empty()) return false;
    std::string lower = toLowerAscii(text);
    return lower.find("scrollbar") != std::string::npos ||
           lower.find("vscroll") != std::string::npos ||
           lower.find("hscroll") != std::string::npos ||
           lower.find("verticalthumb") != std::string::npos ||
           lower.find("horizontalthumb") != std::string::npos;
}

inline bool isKnownBrowserOrElectronContext(const std::string& processName,
                                            const std::string& windowClass) {
    std::string proc = toLowerAscii(trimAscii(processName));
    static const char* kKnownProcesses[] = {
        "chrome.exe", "msedge.exe", "brave.exe", "firefox.exe",
        "vivaldi.exe", "opera.exe", "waterfox.exe", "floorp.exe",
        "arc.exe", "code.exe", "electron.exe", "slack.exe",
        "discord.exe", "teams.exe", "ms-teams.exe", "line.exe",
        "obsidian.exe", "notion.exe"
    };
    for (const char* known : kKnownProcesses) {
        if (proc == known) return true;
    }

    if (windowClass == "Chrome_RenderWidgetHostHWND" ||
        windowClass == "Intermediate D3D Window" ||
        windowClass == "MozillaWindowClass") {
        return true;
    }
    if (windowClass.rfind("Chrome_WidgetWin_", 0) == 0) {
        return true;
    }
    return false;
}

inline bool isNonScrollableInteractiveControl(const std::string& controlType) {
    return controlType == "Button" ||
           controlType == "Hyperlink" ||
           controlType == "TabItem" ||
           controlType == "MenuItem" ||
           controlType == "CheckBox" ||
           controlType == "RadioButton" ||
           controlType == "ComboBox" ||
           controlType == "Edit" ||
           controlType == "TitleBar" ||
           controlType == "Slider" ||
           controlType == "Spinner" ||
           controlType == "SplitButton" ||
           controlType == "HeaderItem";
}

inline bool isBrowserRightEdgeScrollZone(const std::string& processName,
                                         const std::string& windowClass,
                                         const std::string& uiaControlType,
                                         int ptX,
                                         int ptY,
                                         const RectInt& clientRectScreen,
                                         int dpi = 96) {
    if (!isKnownBrowserOrElectronContext(processName, windowClass)) {
        return false;
    }
    if (isNonScrollableInteractiveControl(uiaControlType)) {
        return false;
    }

    int w = clientRectScreen.right - clientRectScreen.left;
    int h = clientRectScreen.bottom - clientRectScreen.top;
    if (w < 200 || h < 120) {
        return false;
    }

    double scale = (dpi > 0 ? static_cast<double>(dpi) : 96.0) / 96.0;
    int edgeWidth = static_cast<int>(std::lround(22.0 * scale));
    bool isRenderChild = (windowClass == "Chrome_RenderWidgetHostHWND" ||
                          windowClass == "Intermediate D3D Window");
    int topExclude = static_cast<int>(std::lround((isRenderChild ? 18.0 : 110.0) * scale));
    int bottomExclude = static_cast<int>(std::lround(18.0 * scale));

    if (clientRectScreen.top + topExclude >= clientRectScreen.bottom - bottomExclude) {
        return false;
    }

    return ptX >= (clientRectScreen.right - edgeWidth) &&
           ptX <= clientRectScreen.right &&
           ptY >= (clientRectScreen.top + topExclude) &&
           ptY <= (clientRectScreen.bottom - bottomExclude);
}

}  // namespace smc
