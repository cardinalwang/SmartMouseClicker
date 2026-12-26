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

enum class DragReleaseReason {
    None = 0,
    DwellTimeout = 1,
    LateralPeelOff = 2,
    Cancelled = 3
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
        if (dragHolding_) {
            lastCursorX_ = cursorX;
            lastCursorY_ = cursorY;

            if (modifiersHeld || !cfg.enabled) {
                pendingDragRelease_ = DragReleaseReason::Cancelled;
                return;
            }

            int lateralDist = dragIsHorizontal_
                                  ? std::abs(cursorY - dragAnchorY_)
                                  : std::abs(cursorX - dragAnchorX_);
            if (lateralDist > cfg.scrollBarPeelOffPx) {
                pendingDragRelease_ = DragReleaseReason::LateralPeelOff;
                return;
            }

            if (std::abs(cursorX - dragIdleAnchorX_) > cfg.moveThresholdPx ||
                std::abs(cursorY - dragIdleAnchorY_) > cfg.moveThresholdPx) {
                dragIdleAnchorX_ = cursorX;
                dragIdleAnchorY_ = cursorY;
                dragLastMoveMs_ = nowMs;
            }
            return;
        }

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
        if (isSynthetic) {
            if (!dragHolding_) {
                dwellActive_ = false;
                deltaX_ = 0;
                deltaY_ = 0;
                okToClick_ = false;
            }
            return;
        }

        buttonsDownMask_ |= downMask;
        buttonsDownMask_ &= ~upMask;

        dwellActive_ = false;
        deltaX_ = 0;
        deltaY_ = 0;
        okToClick_ = false;

        if (dragHolding_) {
            pendingDragRelease_ = DragReleaseReason::Cancelled;
            lastAutoClick_.valid = false;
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
        if (!dwellActive_ || dragHolding_ || !cfg.enabled || cfg.dwellTimeMs <= 0) {
            return 0.0;
        }
        double elapsed = static_cast<double>(nowMs - dwellStartMs_);
        return std::clamp(elapsed / static_cast<double>(cfg.dwellTimeMs), 0.0, 1.0);
    }

    double getDragReleaseProgress(int64_t nowMs, const AppConfig& cfg) const {
        if (!dragHolding_ || cfg.scrollBarReleaseMs <= 0) {
            return 0.0;
        }
        double elapsed = static_cast<double>(nowMs - dragLastMoveMs_);
        return std::clamp(elapsed / static_cast<double>(cfg.scrollBarReleaseMs), 0.0, 1.0);
    }

    std::optional<ClickFireEvent> pollDwellFire(int64_t nowMs,
                                                int64_t nowEpochSec,
                                                int sysDoubleClickMs,
                                                const ContextKey& ctx,
                                                bool isSelfProcess,
                                                const AppConfig& cfg,
                                                HabitLearner& learner,
                                                bool isHorizontalScrollBar = false) {
        flushPendingManualClick(nowMs, nowEpochSec, sysDoubleClickMs, cfg, learner);

        if (dragHolding_ || !dwellActive_ || !cfg.enabled) {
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

        if (action == PredictedAction::ScrollBarDrag) {
            dragHolding_ = true;
            dragAnchorX_ = lastCursorX_;
            dragAnchorY_ = lastCursorY_;
            dragIdleAnchorX_ = lastCursorX_;
            dragIdleAnchorY_ = lastCursorY_;
            dragIsHorizontal_ = isHorizontalScrollBar;
            dragLastMoveMs_ = nowMs;
            pendingDragRelease_ = DragReleaseReason::None;
            lastAutoClick_.valid = false;

            ClickFireEvent ev;
            ev.action = PredictedAction::ScrollBarDrag;
            ev.x = lastCursorX_;
            ev.y = lastCursorY_;
            ev.context = ctx;
            ev.triggeredByDoubleDwell = false;
            return ev;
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

    DragReleaseReason pollDragRelease(int64_t nowMs, const AppConfig& cfg) {
        if (!dragHolding_) {
            return DragReleaseReason::None;
        }
        if (pendingDragRelease_ != DragReleaseReason::None) {
            DragReleaseReason reason = pendingDragRelease_;
            finishDragHold();
            return reason;
        }
        if (!cfg.enabled) {
            finishDragHold();
            return DragReleaseReason::Cancelled;
        }
        if ((nowMs - dragLastMoveMs_) >= cfg.scrollBarReleaseMs) {
            finishDragHold();
            return DragReleaseReason::DwellTimeout;
        }
        return DragReleaseReason::None;
    }

    bool cancelDragHold() {
        if (!dragHolding_) return false;
        finishDragHold();
        return true;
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
    bool isDragHolding() const { return dragHolding_; }
    bool hasPendingManualClick() const { return pendingManualClick_.valid; }
    bool needsTimer() const { return dwellActive_ || pendingManualClick_.valid || dragHolding_; }
    int lastCursorX() const { return lastCursorX_; }
    int lastCursorY() const { return lastCursorY_; }

private:
    void finishDragHold() {
        dragHolding_ = false;
        pendingDragRelease_ = DragReleaseReason::None;
        dwellActive_ = false;
        deltaX_ = 0;
        deltaY_ = 0;
        okToClick_ = false;
    }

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

    bool dragHolding_ = false;
    int dragAnchorX_ = 0;
    int dragAnchorY_ = 0;
    int dragIdleAnchorX_ = 0;
    int dragIdleAnchorY_ = 0;
    bool dragIsHorizontal_ = false;
    int64_t dragLastMoveMs_ = 0;
    DragReleaseReason pendingDragRelease_ = DragReleaseReason::None;

    LastAutoClick lastAutoClick_;
    PendingManualClick pendingManualClick_;
};

}  // namespace smc
