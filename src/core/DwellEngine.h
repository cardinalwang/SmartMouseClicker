#pragma once

#include "AppConfig.h"
#include "HabitLearner.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>

namespace smc {

struct ClickFireEvent {
    PredictedAction action = PredictedAction::None;
    int x = 0;
    int y = 0;
    ContextKey context;
    bool triggeredByDoubleDwell = false;
};

class DwellEngine {
public:
    static constexpr int kSignalBWindowMs = 1500;
    static constexpr int kSignalCWindowMs = 2500;
    static constexpr int kCorrectionRadiusPx = 24;
    static constexpr double kSignalBWeight = 1.5;

    void onMouseMove(int dx,
                     int dy,
                     int cursorX,
                     int cursorY,
                     bool modifiersHeld,
                     int64_t nowMs,
                     const AppConfig& cfg) {
        deltaX_ += dx;
        deltaY_ += dy;
        lastCursorX_ = cursorX;
        lastCursorY_ = cursorY;

        if (!okToClick_) {
            if (std::abs(deltaX_) > cfg.moveThresholdPx ||
                std::abs(deltaY_) > cfg.moveThresholdPx) {
                okToClick_ = true;
            }
        }

        if (modifiersHeld || !cfg.enabled) {
            dwellActive_ = false;
            return;
        }

        if (buttonsDownMask_ == 0 && okToClick_) {
            dwellActive_ = true;
            dwellStartMs_ = nowMs;
        }
    }

    void onMouseButtonOrWheel(uint32_t downMask,
                              uint32_t upMask,
                              bool isWheel,
                              bool isSynthetic,
                              int cursorX,
                              int cursorY,
                              const ContextKey& ctx,
                              bool isSelfProcess,
                              int64_t nowMs,
                              int64_t nowEpochSec,
                              int sysDoubleClickMs,
                              int sysDoubleClickDistX,
                              int sysDoubleClickDistY,
                              const AppConfig& cfg,
                              HabitLearner& learner) {
        dwellActive_ = false;
        deltaX_ = 0;
        deltaY_ = 0;
        okToClick_ = false;

        buttonsDownMask_ |= downMask;
        buttonsDownMask_ &= ~upMask;

        if (isSynthetic) {
            return;
        }

        if (isWheel) {
            lastAutoClick_.valid = false;
            return;
        }

        if (!cfg.learningEnabled || isSelfProcess || !ctx.isValid()) {
            return;
        }

        bool leftDown = (downMask & 0x1u) != 0;
        if (!leftDown) {
            return;
        }

        // Signal B: Manual left-click shortly after an automatic single-click on the same target.
        if (lastAutoClick_.valid &&
            lastAutoClick_.action == PredictedAction::SingleClick &&
            (nowMs - lastAutoClick_.timeMs) <= kSignalBWindowMs &&
            lastAutoClick_.context == ctx &&
            std::abs(cursorX - lastAutoClick_.x) <= kCorrectionRadiusPx &&
            std::abs(cursorY - lastAutoClick_.y) <= kCorrectionRadiusPx) {
            learner.recordObservation(ctx, true, kSignalBWeight, cfg.ewmaDecay, nowEpochSec);
            lastAutoClick_.valid = false;
            pendingManualClick_.valid = false;
            return;
        }

        // Signal A: Second manual click within OS double-click time & distance thresholds.
        int maxDistX = std::max(2, sysDoubleClickDistX);
        int maxDistY = std::max(2, sysDoubleClickDistY);
        if (pendingManualClick_.valid &&
            (nowMs - pendingManualClick_.timeMs) <= sysDoubleClickMs &&
            std::abs(cursorX - pendingManualClick_.x) <= maxDistX &&
            std::abs(cursorY - pendingManualClick_.y) <= maxDistY &&
            pendingManualClick_.context == ctx) {
            learner.recordObservation(ctx, true, 1.0, cfg.ewmaDecay, nowEpochSec);
            pendingManualClick_.valid = false;
            lastAutoClick_.valid = false;
            return;
        }

        // Flush any earlier pending manual click before storing the new one.
        if (pendingManualClick_.valid) {
            learner.recordObservation(
                pendingManualClick_.context, false, 1.0, cfg.ewmaDecay, nowEpochSec);
            pendingManualClick_.valid = false;
        }

        pendingManualClick_.valid = true;
        pendingManualClick_.timeMs = nowMs;
        pendingManualClick_.x = cursorX;
        pendingManualClick_.y = cursorY;
        pendingManualClick_.context = ctx;
    }

    void flushPendingManualClick(int64_t nowMs,
                                 int64_t nowEpochSec,
                                 int sysDoubleClickMs,
                                 const AppConfig& cfg,
                                 HabitLearner& learner) {
        if (!pendingManualClick_.valid) return;
        if ((nowMs - pendingManualClick_.timeMs) > sysDoubleClickMs) {
            if (cfg.learningEnabled && pendingManualClick_.context.isValid()) {
                learner.recordObservation(
                    pendingManualClick_.context, false, 1.0, cfg.ewmaDecay, nowEpochSec);
            }
            pendingManualClick_.valid = false;
        }
    }

    double getDwellProgress(int64_t nowMs, const AppConfig& cfg) const {
        if (!dwellActive_ || !cfg.enabled || cfg.dwellTimeMs <= 0) {
            return 0.0;
        }
        double elapsed = static_cast<double>(nowMs - dwellStartMs_);
        return std::clamp(elapsed / static_cast<double>(cfg.dwellTimeMs), 0.0, 1.0);
    }

    std::optional<ClickFireEvent> pollDwellFire(int64_t nowMs,
                                                int64_t nowEpochSec,
                                                int sysDoubleClickMs,
                                                const ContextKey& ctx,
                                                bool isSelfProcess,
                                                const AppConfig& cfg,
                                                HabitLearner& learner) {
        flushPendingManualClick(nowMs, nowEpochSec, sysDoubleClickMs, cfg, learner);

        if (!dwellActive_ || !cfg.enabled) {
            return std::nullopt;
        }
        if ((nowMs - dwellStartMs_) < cfg.dwellTimeMs) {
            return std::nullopt;
        }

        dwellActive_ = false;
        deltaX_ = 0;
        deltaY_ = 0;
        okToClick_ = false;

        PredictedAction action = learner.predict(ctx, cfg, isSelfProcess);
        if (action == PredictedAction::None) {
            return std::nullopt;
        }

        bool triggeredByDoubleDwell = false;

        // Signal C: Pain-free double-dwell on the same target after an automatic single-click.
        if (!isSelfProcess &&
            cfg.clickMode == ClickMode::Smart &&
            cfg.painFreeDoubleDwellEnabled &&
            action == PredictedAction::SingleClick &&
            lastAutoClick_.valid &&
            lastAutoClick_.action == PredictedAction::SingleClick &&
            (nowMs - lastAutoClick_.timeMs) <= kSignalCWindowMs &&
            lastAutoClick_.context == ctx &&
            std::abs(lastCursorX_ - lastAutoClick_.x) <= kCorrectionRadiusPx &&
            std::abs(lastCursorY_ - lastAutoClick_.y) <= kCorrectionRadiusPx) {
            action = PredictedAction::DoubleClick;
            triggeredByDoubleDwell = true;
            if (cfg.learningEnabled && ctx.isValid()) {
                learner.recordObservation(ctx, true, 1.0, cfg.ewmaDecay, nowEpochSec);
            }
            lastAutoClick_.valid = false;
        } else {
            lastAutoClick_.valid = !isSelfProcess && ctx.isValid();
            lastAutoClick_.timeMs = nowMs;
            lastAutoClick_.x = lastCursorX_;
            lastAutoClick_.y = lastCursorY_;
            lastAutoClick_.context = ctx;
            lastAutoClick_.action = action;
        }

        ClickFireEvent ev;
        ev.action = action;
        ev.x = lastCursorX_;
        ev.y = lastCursorY_;
        ev.context = ctx;
        ev.triggeredByDoubleDwell = triggeredByDoubleDwell;
        return ev;
    }

    // Predicts what the upcoming dwell click would be (including Signal C upgrade preview)
    // without mutating state.
    PredictedAction previewAction(int64_t nowMs,
                                  const ContextKey& ctx,
                                  bool isSelfProcess,
                                  const AppConfig& cfg,
                                  const HabitLearner& learner) const {
        PredictedAction action = learner.predict(ctx, cfg, isSelfProcess);
        if (action == PredictedAction::SingleClick &&
            !isSelfProcess &&
            cfg.clickMode == ClickMode::Smart &&
            cfg.painFreeDoubleDwellEnabled &&
            lastAutoClick_.valid &&
            lastAutoClick_.action == PredictedAction::SingleClick &&
            (nowMs - lastAutoClick_.timeMs) <= kSignalCWindowMs &&
            lastAutoClick_.context == ctx &&
            std::abs(lastCursorX_ - lastAutoClick_.x) <= kCorrectionRadiusPx &&
            std::abs(lastCursorY_ - lastAutoClick_.y) <= kCorrectionRadiusPx) {
            return PredictedAction::DoubleClick;
        }
        return action;
    }

    void cancelDwell() {
        dwellActive_ = false;
        deltaX_ = 0;
        deltaY_ = 0;
        okToClick_ = false;
    }

    bool isDwellActive() const { return dwellActive_; }
    bool hasPendingManualClick() const { return pendingManualClick_.valid; }
    bool needsTimer() const { return dwellActive_ || pendingManualClick_.valid; }
    int lastCursorX() const { return lastCursorX_; }
    int lastCursorY() const { return lastCursorY_; }

private:
    struct LastAutoClick {
        bool valid = false;
        int64_t timeMs = 0;
        int x = 0;
        int y = 0;
        ContextKey context;
        PredictedAction action = PredictedAction::None;
    };

    struct PendingManualClick {
        bool valid = false;
        int64_t timeMs = 0;
        int x = 0;
        int y = 0;
        ContextKey context;
    };

    int deltaX_ = 0;
    int deltaY_ = 0;
    bool okToClick_ = false;
    uint32_t buttonsDownMask_ = 0;
    bool dwellActive_ = false;
    int64_t dwellStartMs_ = 0;
    int lastCursorX_ = 0;
    int lastCursorY_ = 0;

    LastAutoClick lastAutoClick_;
    PendingManualClick pendingManualClick_;
};

}  // namespace smc
