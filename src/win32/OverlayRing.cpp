#include "OverlayRing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace smc::win32 {

namespace {
constexpr wchar_t kRingClassName[] = L"SmartMouseClicker_OverlayRing";
constexpr double kPi = 3.14159265358979323846;

inline uint32_t premultiplyBgra(uint8_t r, uint8_t g, uint8_t b, double alpha) {
    alpha = std::clamp(alpha, 0.0, 1.0);
    uint8_t a = static_cast<uint8_t>(std::lround(alpha * 255.0));
    uint8_t pr = static_cast<uint8_t>(std::lround(r * alpha));
    uint8_t pg = static_cast<uint8_t>(std::lround(g * alpha));
    uint8_t pb = static_cast<uint8_t>(std::lround(b * alpha));
    return (static_cast<uint32_t>(a) << 24) |
           (static_cast<uint32_t>(pr) << 16) |
           (static_cast<uint32_t>(pg) << 8) |
           static_cast<uint32_t>(pb);
}

inline void blendPixel(uint32_t& dst, uint8_t r, uint8_t g, uint8_t b, double srcA) {
    srcA = std::clamp(srcA, 0.0, 1.0);
    if (srcA <= 0.001) return;
    double dstA = ((dst >> 24) & 0xFF) / 255.0;
    double dstR = ((dst >> 16) & 0xFF) / 255.0;
    double dstG = ((dst >> 8) & 0xFF) / 255.0;
    double dstB = (dst & 0xFF) / 255.0;

    double outA = srcA + dstA * (1.0 - srcA);
    double outR = (r / 255.0) * srcA + dstR * (1.0 - srcA);
    double outG = (g / 255.0) * srcA + dstG * (1.0 - srcA);
    double outB = (b / 255.0) * srcA + dstB * (1.0 - srcA);

    uint8_t a = static_cast<uint8_t>(std::lround(std::clamp(outA, 0.0, 1.0) * 255.0));
    uint8_t pr = static_cast<uint8_t>(std::lround(std::clamp(outR, 0.0, 1.0) * 255.0));
    uint8_t pg = static_cast<uint8_t>(std::lround(std::clamp(outG, 0.0, 1.0) * 255.0));
    uint8_t pb = static_cast<uint8_t>(std::lround(std::clamp(outB, 0.0, 1.0) * 255.0));
    dst = (static_cast<uint32_t>(a) << 24) |
          (static_cast<uint32_t>(pr) << 16) |
          (static_cast<uint32_t>(pg) << 8) |
          static_cast<uint32_t>(pb);
}
}  // namespace

OverlayRing::~OverlayRing() {
    destroy();
}

LRESULT CALLBACK OverlayRing::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool OverlayRing::create(HINSTANCE hInstance) {
    if (hwnd_) return true;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kRingClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kRingClassName, L"", WS_POPUP,
        0, 0, kRingSize, kRingSize,
        nullptr, nullptr, hInstance, nullptr);
    if (!hwnd_) return false;

    HDC screenDc = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screenDc);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kRingSize;
    bmi.bmiHeader.biHeight = -kRingSize;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    dib_ = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);

    if (!memDc_ || !dib_ || !bits) {
        destroy();
        return false;
    }
    pixels_ = static_cast<uint32_t*>(bits);
    oldBmp_ = static_cast<HBITMAP>(SelectObject(memDc_, dib_));
    return true;
}

void OverlayRing::destroy() {
    hide();
    if (memDc_ && oldBmp_) {
        SelectObject(memDc_, oldBmp_);
        oldBmp_ = nullptr;
    }
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    if (memDc_) {
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
    pixels_ = nullptr;
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void OverlayRing::renderBitmap(double progress, RingMode mode) {
    if (!pixels_) return;
    std::memset(pixels_, 0, sizeof(uint32_t) * kRingSize * kRingSize);

    const double cx = (kRingSize - 1) * 0.5;
    const double cy = (kRingSize - 1) * 0.5;
    const double outerR = 17.0;
    const double outerHalfW = 2.4;
    const double innerR = 11.2;
    const double innerHalfW = 1.4;

    uint8_t fgR = 37;
    uint8_t fgG = 99;
    uint8_t fgB = 235;
    const bool isDouble = (mode == RingMode::Double);
    const bool isHolding = (mode == RingMode::ScrollHolding);
    if (isDouble) {
        // Warm Orange (#EA580C) for double click.
        fgR = 234; fgG = 88; fgB = 12;
    } else if (mode == RingMode::ScrollGrab || isHolding) {
        // Emerald Green (#16A34A) for scrollbar drag grab / hold.
        fgR = 22; fgG = 163; fgB = 74;
    }

    const double clampedProgress = std::clamp(progress, 0.0, 1.0);
    // While holding, drain the ring from full to empty as release timeout approaches.
    const double arcFraction = isHolding ? (1.0 - clampedProgress) : clampedProgress;
    const double sweep = arcFraction * 2.0 * kPi;

    for (int y = 0; y < kRingSize; ++y) {
        for (int x = 0; x < kRingSize; ++x) {
            double dx = x - cx;
            double dy = y - cy;
            double dist = std::hypot(dx, dy);

            uint32_t px = 0;

            // Subtle dark halo behind the track for legibility on both light and dark backgrounds.
            double trackSdf = std::abs(dist - outerR) - (outerHalfW + 0.9);
            double trackBgA = std::clamp(0.5 - trackSdf, 0.0, 1.0) * 0.28;
            if (trackBgA > 0.001) {
                px = premultiplyBgra(15, 23, 42, trackBgA);
            }

            // Angle starts at 12 o'clock and increases clockwise.
            double angle = std::atan2(dx, -dy);
            if (angle < 0.0) angle += 2.0 * kPi;

            // Outer progress arc.
            double arcSdf = std::abs(dist - outerR) - outerHalfW;
            double ringCov = std::clamp(0.5 - arcSdf, 0.0, 1.0);
            if (ringCov > 0.001 && sweep > 0.01) {
                double arcA = 0.0;
                if (arcFraction >= 0.999 || angle <= sweep) {
                    arcA = ringCov * 0.92;
                } else {
                    // Rounded start & end caps.
                    double startX = cx;
                    double startY = cy - outerR;
                    double endX = cx + outerR * std::sin(sweep);
                    double endY = cy - outerR * std::cos(sweep);
                    double dCap = std::min(std::hypot(x - startX, y - startY),
                                           std::hypot(x - endX, y - endY)) - outerHalfW;
                    arcA = std::clamp(0.5 - dCap, 0.0, 1.0) * 0.92;
                }
                blendPixel(px, fgR, fgG, fgB, arcA);
            }

            // Inner accent ring indicates Double Click at a glance.
            if (isDouble && sweep > 0.05) {
                double innerSdf = std::abs(dist - innerR) - innerHalfW;
                double innerCov = std::clamp(0.5 - innerSdf, 0.0, 1.0);
                if (innerCov > 0.001 && angle <= sweep) {
                    blendPixel(px, 251, 146, 60, innerCov * 0.85);
                }
            }

            // Hollow inner green ring indicates active Mouse Down drag hold while keeping cursor center clear.
            if (isHolding) {
                double innerSdf = std::abs(dist - innerR) - 1.6;
                double innerCov = std::clamp(0.5 - innerSdf, 0.0, 1.0);
                if (innerCov > 0.001) {
                    double innerHalo = std::clamp(0.5 - (std::abs(dist - innerR) - 2.3), 0.0, 1.0) * 0.28;
                    blendPixel(px, 15, 23, 42, innerHalo);
                    blendPixel(px, fgR, fgG, fgB, innerCov * 0.90);
                }
            }

            pixels_[y * kRingSize + x] = px;
        }
    }
}

void OverlayRing::presentLayered(POINT cursorPt) {
    POINT dstPt = { cursorPt.x - kRingSize / 2, cursorPt.y - kRingSize / 2 };
    SIZE sz = { kRingSize, kRingSize };
    POINT srcPt = { 0, 0 };
    BLENDFUNCTION bf = {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, nullptr, &dstPt, &sz, memDc_, &srcPt, 0, &bf, ULW_ALPHA);
    if (!visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        visible_ = true;
    }
}

void OverlayRing::update(POINT cursorPt, double progress, PredictedAction action) {
    if (!hwnd_ || !memDc_ || action == PredictedAction::None || progress <= 0.02) {
        hide();
        return;
    }

    RingMode mode = RingMode::Single;
    if (action == PredictedAction::DoubleClick) {
        mode = RingMode::Double;
    } else if (action == PredictedAction::ScrollBarDrag) {
        mode = RingMode::ScrollGrab;
    }

    int bucket = static_cast<int>(std::lround(std::clamp(progress, 0.0, 1.0) * 60.0));
    if (bucket != lastProgressBucket_ || mode != lastMode_) {
        renderBitmap(progress, mode);
        lastProgressBucket_ = bucket;
        lastMode_ = mode;
    }

    presentLayered(cursorPt);
}

void OverlayRing::updateDragHold(POINT cursorPt, double releaseProgress) {
    if (!hwnd_ || !memDc_) return;

    int bucket = static_cast<int>(std::lround(std::clamp(releaseProgress, 0.0, 1.0) * 60.0));
    if (bucket != lastProgressBucket_ || lastMode_ != RingMode::ScrollHolding) {
        renderBitmap(releaseProgress, RingMode::ScrollHolding);
        lastProgressBucket_ = bucket;
        lastMode_ = RingMode::ScrollHolding;
    }

    presentLayered(cursorPt);
}

void OverlayRing::hide() {
    if (hwnd_ && visible_) {
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
        lastProgressBucket_ = -1;
    }
}

}  // namespace smc::win32
