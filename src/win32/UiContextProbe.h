#pragma once

#include "../core/HabitLearner.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace smc::win32 {

struct ProbeResult {
    ContextKey context;
    bool isSelfProcess = false;
    bool isHorizontalScrollBar = false;
    int x = 0;
    int y = 0;
    int64_t timestampMs = 0;
    uint64_t seq = 0;
    bool valid = false;
};

class UiContextProbe {
public:
    UiContextProbe();
    ~UiContextProbe();

    UiContextProbe(const UiContextProbe&) = delete;
    UiContextProbe& operator=(const UiContextProbe&) = delete;

    void start();
    void stop();

    void setIgnoredWindow(HWND hwnd) { ignoredHwnd_.store(hwnd); }

    // Non-blocking background pre-fetch for cursor dwell. Returns assigned sequence number.
    uint64_t requestAsyncProbe(POINT pt);

    // Returns the latest cached probe result if near pt (within maxDistPx) and seq >= minSeq.
    ProbeResult getCachedResult(POINT pt, int maxDistPx = 3, uint64_t minSeq = 0) const;

    // Fast synchronous fallback using HWND/process/class info (no COM call on UI thread),
    // or waits briefly for the background UIA worker if within timeoutMs.
    ProbeResult probeAt(POINT pt, int timeoutMs = 40);

    static ProbeResult probeWindowOnly(POINT pt, HWND ignoreHwnd = nullptr);

private:
    void workerLoop();
    static HWND windowFromPointIgnoring(POINT pt, HWND ignoreHwnd);
    static std::string controlTypeToString(long controlTypeId);
    static std::string queryProcessBaseName(DWORD pid);
    static std::string queryWindowClassUtf8(HWND hwnd);

    std::thread worker_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable doneCv_;
    bool running_ = false;
    bool hasPending_ = false;
    POINT pendingPt_ = {};
    uint64_t requestSeq_ = 0;
    uint64_t completedSeq_ = 0;
    ProbeResult latest_;
    std::atomic<DWORD> selfPid_{0};
    std::atomic<HWND> ignoredHwnd_{nullptr};
};

}  // namespace smc::win32
