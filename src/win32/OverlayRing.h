#pragma once

#include "../core/HabitLearner.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace smc::win32 {

class OverlayRing {
public:
    OverlayRing() = default;
    ~OverlayRing();

    OverlayRing(const OverlayRing&) = delete;
    OverlayRing& operator=(const OverlayRing&) = delete;

    bool create(HINSTANCE hInstance);
    void destroy();

    void update(POINT cursorPt, double progress, PredictedAction action);
    void hide();

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void renderBitmap(double progress, bool isDouble);

    static constexpr int kRingSize = 48;
    HWND hwnd_ = nullptr;
    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HBITMAP oldBmp_ = nullptr;
    uint32_t* pixels_ = nullptr;
    bool visible_ = false;
    int lastProgressBucket_ = -1;
    bool lastIsDouble_ = false;
};

}  // namespace smc::win32
