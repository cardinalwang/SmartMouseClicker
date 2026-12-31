#include "../src/core/AppConfig.h"
#include "../src/core/DwellEngine.h"
#include "../src/core/HabitLearner.h"
#include "../src/core/MiniJson.h"
#include "../src/core/ScrollBarHeuristic.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] Line " << line << ": " << expr << "\n";
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

void testMiniJsonRoundTripAndErrors() {
    smc::JsonValue::Object root;
    root["boolTrue"] = true;
    root["boolFalse"] = false;
    root["num"] = 42.5;
    root["text"] = std::string("繁體中文 \"quoted\" \\path\nline2");
    smc::JsonValue::Array arr;
    arr.emplace_back("a");
    arr.emplace_back(123);
    root["arr"] = std::move(arr);

    std::string dumped = smc::JsonValue(std::move(root)).dump(2);
    smc::JsonValue parsed;
    std::string err;
    EXPECT(smc::JsonValue::parse(dumped, parsed, &err));
    EXPECT(parsed.isObject());
    EXPECT(parsed.get("boolTrue") && parsed.get("boolTrue")->asBool() == true);
    EXPECT(parsed.get("boolFalse") && parsed.get("boolFalse")->asBool() == false);
    EXPECT(parsed.get("num") && std::abs(parsed.get("num")->asNumber() - 42.5) < 1e-9);
    EXPECT(parsed.get("text") && parsed.get("text")->asString() == "繁體中文 \"quoted\" \\path\nline2");
    EXPECT(parsed.get("arr") && parsed.get("arr")->isArray() && parsed.get("arr")->asArray().size() == 2);

    // Malformed JSON should fail safely without throwing.
    smc::JsonValue bad;
    EXPECT(!smc::JsonValue::parse("{invalid", bad, &err));
    EXPECT(!smc::JsonValue::parse("[1, 2,]", bad, &err));
    EXPECT(!smc::JsonValue::parse("123 trailing", bad, &err));
}

void testAppConfigClampingAndCsv() {
    smc::AppConfig cfg;
    cfg.dwellTimeMs = 10;
    cfg.moveThresholdPx = 999;
    cfg.minSamplesForAutoDouble = 0;
    cfg.doubleClickConfidencePercent = 20;
    cfg.ewmaDecay = 1.5;
    cfg.blacklistedProcesses = {" Game.EXE ", "game.exe", "", "Photopea.exe"};
    cfg.clamp();

    EXPECT(cfg.dwellTimeMs == 150);
    EXPECT(cfg.moveThresholdPx == 50);
    EXPECT(cfg.minSamplesForAutoDouble == 1);
    EXPECT(cfg.doubleClickConfidencePercent == 50);
    EXPECT(std::abs(cfg.ewmaDecay - 0.99) < 1e-9);
    EXPECT(cfg.blacklistedProcesses.size() == 2);
    EXPECT(cfg.isProcessBlacklisted("GAME.EXE"));
    EXPECT(cfg.isProcessBlacklisted("photopea.exe"));
    EXPECT(!cfg.isProcessBlacklisted("notepad.exe"));

    auto parsed = smc::parseProcessListCsv(" Foo.exe, bar.exe; FOO.EXE\nbaz.exe ");
    EXPECT(parsed.size() == 3);
    EXPECT(smc::joinProcessListCsv(parsed) == "foo.exe, bar.exe, baz.exe");
}

void testHabitLearnerPriorsOverridesAndDecay() {
    smc::AppConfig cfg;
    smc::HabitLearner learner;

    // Cold-start prior: explorer ListItem defaults to DoubleClick.
    smc::ContextKey desktopItem("Explorer.EXE", "SysListView32", "ListItem");
    smc::ContextKey folderItem("explorer.exe", "DirectUIHWND", "ListItem");
    smc::ContextKey taskbarBtn("explorer.exe", "Shell_TrayWnd", "Button");
    smc::ContextKey chromeLink("chrome.exe", "Chrome_WidgetWin_1", "Hyperlink");

    EXPECT(learner.predict(desktopItem, cfg) == smc::PredictedAction::DoubleClick);
    EXPECT(learner.predict(folderItem, cfg) == smc::PredictedAction::DoubleClick);
    EXPECT(learner.predict(taskbarBtn, cfg) == smc::PredictedAction::SingleClick);
    EXPECT(learner.predict(chromeLink, cfg) == smc::PredictedAction::SingleClick);

    // Self-process always forces SingleClick (or None if disabled).
    EXPECT(learner.predict(desktopItem, cfg, true) == smc::PredictedAction::SingleClick);
    cfg.clickMode = smc::ClickMode::ForceDouble;
    EXPECT(learner.predict(chromeLink, cfg, false) == smc::PredictedAction::DoubleClick);
    EXPECT(learner.predict(chromeLink, cfg, true) == smc::PredictedAction::SingleClick);
    cfg.clickMode = smc::ClickMode::Smart;

    // Disabling cold-start prior reverts desktop icon to SingleClick until learned.
    cfg.desktopExplorerDefaultDouble = false;
    EXPECT(learner.predict(desktopItem, cfg) == smc::PredictedAction::SingleClick);
    cfg.desktopExplorerDefaultDouble = true;

    // Blacklist returns None.
    cfg.blacklistedProcesses.push_back("game.exe");
    smc::ContextKey gameCtx("game.exe", "SDL_app", "Unknown");
    EXPECT(learner.predict(gameCtx, cfg) == smc::PredictedAction::None);

    // Need >= 3 observations before promoting a non-prior context to DoubleClick.
    smc::ContextKey appList("totalcmd.exe", "TMyListBox", "ListItem");
    learner.recordObservation(appList, true, 1.0, 0.9, 100);
    learner.recordObservation(appList, true, 1.0, 0.9, 101);
    EXPECT(learner.predict(appList, cfg) == smc::PredictedAction::SingleClick);
    learner.recordObservation(appList, true, 1.0, 0.9, 102);
    EXPECT(learner.predict(appList, cfg) == smc::PredictedAction::DoubleClick);

    // EWMA allows habit change over time back to SingleClick.
    for (int i = 0; i < 12; ++i) {
        learner.recordObservation(appList, false, 1.0, 0.85, 200 + i);
    }
    EXPECT(learner.predict(appList, cfg) == smc::PredictedAction::SingleClick);

    // Manual overrides always win over learned scores.
    learner.setOverride(appList, smc::RuleOverride::ForceDouble, 300);
    EXPECT(learner.predict(appList, cfg) == smc::PredictedAction::DoubleClick);
    learner.setOverride(appList, smc::RuleOverride::Disabled, 301);
    EXPECT(learner.predict(appList, cfg) == smc::PredictedAction::None);
    learner.setOverride(appList, smc::RuleOverride::ForceSingle, 302);
    EXPECT(learner.predict(appList, cfg) == smc::PredictedAction::SingleClick);

    // Full config + rules state serialization round-trip.
    std::string saved = smc::HabitLearner::serializeState(cfg, learner);
    smc::AppConfig loadedCfg;
    smc::HabitLearner loadedLearner;
    EXPECT(smc::HabitLearner::deserializeState(saved, loadedCfg, loadedLearner));
    EXPECT(loadedCfg.dwellTimeMs == cfg.dwellTimeMs);
    EXPECT(loadedCfg.isProcessBlacklisted("game.exe"));
    EXPECT(loadedLearner.predict(appList, loadedCfg) == smc::PredictedAction::SingleClick);
    const auto* st = loadedLearner.findRule(appList);
    EXPECT(st != nullptr && st->overrideMode == smc::RuleOverride::ForceSingle);
}

void testDwellEngineBasicAndNoRepeatLoop() {
    smc::AppConfig cfg;
    cfg.dwellTimeMs = 500;
    cfg.moveThresholdPx = 6;
    smc::HabitLearner learner;
    smc::DwellEngine engine;
    smc::ContextKey ctx("chrome.exe", "Chrome_WidgetWin_1", "Button");

    // Movement below threshold must NOT start dwell.
    engine.onMouseMove(3, 2, 100, 100, false, 1000, cfg);
    EXPECT(!engine.isDwellActive());
    EXPECT(!engine.pollDwellFire(2000, 10, 500, ctx, false, cfg, learner).has_value());

    // Crossing threshold starts dwell.
    engine.onMouseMove(4, 0, 104, 100, false, 2000, cfg);
    EXPECT(engine.isDwellActive());
    EXPECT(std::abs(engine.getDwellProgress(2250, cfg) - 0.5) < 1e-6);
    EXPECT(!engine.pollDwellFire(2499, 10, 500, ctx, false, cfg, learner).has_value());

    auto fired = engine.pollDwellFire(2500, 10, 500, ctx, false, cfg, learner);
    EXPECT(fired.has_value());
    EXPECT(fired->action == smc::PredictedAction::SingleClick);
    EXPECT(!fired->triggeredByDoubleDwell);
    EXPECT(!engine.isDwellActive());

    // Must not fire again without moving past threshold.
    EXPECT(!engine.pollDwellFire(5000, 15, 500, ctx, false, cfg, learner).has_value());

    // Modifier held cancels dwell.
    engine.onMouseMove(20, 0, 124, 100, false, 6000, cfg);
    EXPECT(engine.isDwellActive());
    engine.onMouseMove(1, 0, 125, 100, true, 6100, cfg);
    EXPECT(!engine.isDwellActive());
}

void testSignalAPassiveManualLearningAndSyntheticFilter() {
    smc::AppConfig cfg;
    smc::HabitLearner learner;
    smc::DwellEngine engine;
    smc::ContextKey ctx("myapp.exe", "MyList", "ListItem");

    // Synthetic click must NOT create any habit observation.
    engine.onMouseButtonOrWheel(0x1, 0x0, false, true, 100, 100, ctx, false, 1000, 10, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x0, 0x1, false, true, 100, 100, ctx, false, 1010, 10, 500, 4, 4, cfg, learner);
    engine.flushPendingManualClick(3000, 12, 500, cfg, learner);
    EXPECT(learner.findRule(ctx) == nullptr);

    // Real single manual click -> flushed after OS double-click window.
    engine.onMouseButtonOrWheel(0x1, 0x0, false, false, 100, 100, ctx, false, 4000, 13, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x0, 0x1, false, false, 100, 100, ctx, false, 4050, 13, 500, 4, 4, cfg, learner);
    EXPECT(engine.hasPendingManualClick());
    engine.flushPendingManualClick(4400, 13, 500, cfg, learner);
    EXPECT(engine.hasPendingManualClick());
    engine.flushPendingManualClick(4600, 14, 500, cfg, learner);
    EXPECT(!engine.hasPendingManualClick());
    const auto* st1 = learner.findRule(ctx);
    EXPECT(st1 != nullptr && st1->totalObservations == 1 && st1->singleScore > 0.9 && st1->doubleScore == 0.0);

    // Real double manual click within 500ms & 4px -> recorded as DoubleClick.
    engine.onMouseButtonOrWheel(0x1, 0x0, false, false, 200, 200, ctx, false, 5000, 15, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x0, 0x1, false, false, 200, 200, ctx, false, 5040, 15, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x1, 0x0, false, false, 201, 202, ctx, false, 5220, 15, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x0, 0x1, false, false, 201, 202, ctx, false, 5260, 15, 500, 4, 4, cfg, learner);
    EXPECT(!engine.hasPendingManualClick());
    const auto* st2 = learner.findRule(ctx);
    EXPECT(st2 != nullptr && st2->totalObservations == 2 && st2->doubleScore > 0.9);
}

void testSignalBManualCorrectionAfterAutoSingle() {
    smc::AppConfig cfg;
    cfg.dwellTimeMs = 400;
    cfg.moveThresholdPx = 6;
    smc::HabitLearner learner;
    smc::DwellEngine engine;
    smc::ContextKey ctx("files.exe", "FilePane", "DataItem");

    engine.onMouseMove(20, 0, 300, 300, false, 1000, cfg);
    auto fired = engine.pollDwellFire(1400, 20, 500, ctx, false, cfg, learner);
    EXPECT(fired.has_value() && fired->action == smc::PredictedAction::SingleClick);

    // User manually clicks same target 600ms later -> Signal B strong double weight 1.5.
    engine.onMouseButtonOrWheel(0x1, 0x0, false, false, 304, 298, ctx, false, 2000, 21, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x0, 0x1, false, false, 304, 298, ctx, false, 2050, 21, 500, 4, 4, cfg, learner);
    const auto* st = learner.findRule(ctx);
    EXPECT(st != nullptr && st->totalObservations == 1);
    EXPECT(st != nullptr && std::abs(st->doubleScore - 1.5) < 1e-9);
}

void testSignalCPainFreeDoubleDwellAndPreview() {
    smc::AppConfig cfg;
    cfg.dwellTimeMs = 400;
    cfg.moveThresholdPx = 6;
    cfg.painFreeDoubleDwellEnabled = true;
    smc::HabitLearner learner;
    smc::DwellEngine engine;
    smc::ContextKey ctx("vault.exe", "VaultList", "ListItem");

    // First dwell fires SingleClick.
    engine.onMouseMove(20, 0, 500, 500, false, 1000, cfg);
    auto first = engine.pollDwellFire(1400, 30, 500, ctx, false, cfg, learner);
    EXPECT(first.has_value() && first->action == smc::PredictedAction::SingleClick);

    // User nudges cursor slightly (10px, > threshold 6, <= radius 24) and dwells again within 2.5s.
    engine.onMouseMove(10, 0, 510, 500, false, 2000, cfg);
    EXPECT(engine.previewAction(2100, ctx, false, cfg, learner) == smc::PredictedAction::DoubleClick);

    auto second = engine.pollDwellFire(2400, 31, 500, ctx, false, cfg, learner);
    EXPECT(second.has_value());
    EXPECT(second->action == smc::PredictedAction::DoubleClick);
    EXPECT(second->triggeredByDoubleDwell);

    const auto* st = learner.findRule(ctx);
    EXPECT(st != nullptr && st->totalObservations == 1 && st->doubleScore > 0.9);

    // When pain-free double-dwell is disabled, second dwell stays SingleClick.
    cfg.painFreeDoubleDwellEnabled = false;
    smc::ContextKey ctx2("vault2.exe", "VaultList", "ListItem");
    engine.onMouseMove(20, 0, 600, 600, false, 5000, cfg);
    (void)engine.pollDwellFire(5400, 34, 500, ctx2, false, cfg, learner);
    engine.onMouseMove(10, 0, 610, 600, false, 6000, cfg);
    auto disabledSecond = engine.pollDwellFire(6400, 35, 500, ctx2, false, cfg, learner);
    EXPECT(disabledSecond.has_value() && disabledSecond->action == smc::PredictedAction::SingleClick);
    EXPECT(!disabledSecond->triggeredByDoubleDwell);
}

void testSelfProcessNeverLearnsOrDoubleDwells() {
    smc::AppConfig cfg;
    cfg.dwellTimeMs = 400;
    cfg.moveThresholdPx = 6;
    smc::HabitLearner learner;
    smc::DwellEngine engine;
    smc::ContextKey selfCtx("smartmouseclicker.exe", "SmartMouseClicker_SettingsWnd", "Button");

    engine.onMouseMove(20, 0, 100, 100, false, 1000, cfg);
    auto first = engine.pollDwellFire(1400, 40, 500, selfCtx, true, cfg, learner);
    EXPECT(first.has_value() && first->action == smc::PredictedAction::SingleClick);

    engine.onMouseMove(10, 0, 110, 100, false, 1800, cfg);
    auto second = engine.pollDwellFire(2200, 41, 500, selfCtx, true, cfg, learner);
    EXPECT(second.has_value() && second->action == smc::PredictedAction::SingleClick);
    EXPECT(!second->triggeredByDoubleDwell);
    EXPECT(learner.findRule(selfCtx) == nullptr);
}

void testScrollBarConfigAndPrediction() {
    smc::AppConfig cfg;
    EXPECT(cfg.autoScrollBarDragEnabled == true);
    EXPECT(cfg.scrollBarReleaseMs == 500);
    EXPECT(cfg.scrollBarPeelOffPx == 120);

    cfg.scrollBarReleaseMs = 10;
    cfg.scrollBarPeelOffPx = 999;
    cfg.clamp();
    EXPECT(cfg.scrollBarReleaseMs == 150);
    EXPECT(cfg.scrollBarPeelOffPx == 400);

    cfg.scrollBarReleaseMs = 850;
    cfg.scrollBarPeelOffPx = 150;
    cfg.autoScrollBarDragEnabled = true;

    smc::HabitLearner learner;
    std::string json = smc::HabitLearner::serializeState(cfg, learner);
    smc::AppConfig loaded;
    smc::HabitLearner loadedLearner;
    EXPECT(smc::HabitLearner::deserializeState(json, loaded, loadedLearner));
    EXPECT(loaded.autoScrollBarDragEnabled == true);
    EXPECT(loaded.scrollBarReleaseMs == 850);
    EXPECT(loaded.scrollBarPeelOffPx == 150);

    // Backward-compatible defaults when JSON omits v2.1 fields.
    smc::AppConfig legacyCfg;
    smc::HabitLearner legacyLearner;
    EXPECT(smc::HabitLearner::deserializeState("{\"version\":1,\"config\":{\"dwellTimeMs\":700}}", legacyCfg, legacyLearner));
    EXPECT(legacyCfg.dwellTimeMs == 700);
    EXPECT(legacyCfg.autoScrollBarDragEnabled == true);
    EXPECT(legacyCfg.scrollBarReleaseMs == 500);
    EXPECT(legacyCfg.scrollBarPeelOffPx == 120);

    smc::ContextKey thumbCtx("notepad.exe", "Edit", "Thumb");
    smc::ContextKey barCtx("explorer.exe", "DirectUIHWND", "ScrollBar");
    EXPECT(learner.predict(thumbCtx, cfg, false) == smc::PredictedAction::ScrollBarDrag);
    EXPECT(learner.predict(barCtx, cfg, false) == smc::PredictedAction::ScrollBarDrag);

    // Self process never auto-drags scrollbars.
    EXPECT(learner.predict(thumbCtx, cfg, true) == smc::PredictedAction::SingleClick);

    // ScrollBarDrag still applies when global clickMode is ForceSingle unless overridden or disabled.
    cfg.clickMode = smc::ClickMode::ForceSingle;
    EXPECT(learner.predict(thumbCtx, cfg, false) == smc::PredictedAction::ScrollBarDrag);

    // Manual override beats auto scrollbar drag.
    learner.setOverride(thumbCtx, smc::RuleOverride::ForceSingle);
    EXPECT(learner.predict(thumbCtx, cfg, false) == smc::PredictedAction::SingleClick);
    learner.setOverride(thumbCtx, smc::RuleOverride::Disabled);
    EXPECT(learner.predict(thumbCtx, cfg, false) == smc::PredictedAction::None);

    // Turning off autoScrollBarDragEnabled reverts ScrollBar back to normal prediction.
    cfg.autoScrollBarDragEnabled = false;
    EXPECT(learner.predict(barCtx, cfg, false) == smc::PredictedAction::SingleClick);
}

void testScrollBarDragEngineLifecycle() {
    smc::AppConfig cfg;
    cfg.dwellTimeMs = 400;
    cfg.moveThresholdPx = 6;
    cfg.scrollBarReleaseMs = 500;
    cfg.scrollBarPeelOffPx = 120;
    smc::HabitLearner learner;
    smc::DwellEngine engine;
    smc::ContextKey vBar("notepad.exe", "Notepad", "Thumb");

    // 1. Vertical scrollbar grab using shared dwellTimeMs; staying within <=120px holds indefinitely even when motionless.
    engine.onMouseMove(20, 0, 1000, 300, false, 1000, cfg);
    EXPECT(engine.previewAction(1200, vBar, false, cfg, learner) == smc::PredictedAction::ScrollBarDrag);
    auto grab = engine.pollDwellFire(1400, 50, 500, vBar, false, cfg, learner, false);
    EXPECT(grab.has_value() && grab->action == smc::PredictedAction::ScrollBarDrag);
    EXPECT(engine.isDragHolding());
    EXPECT(!engine.isDragOutsideBand());
    EXPECT(engine.needsTimer());

    // Synthetic LEFTDOWN arriving from OS must not disturb drag hold.
    engine.onMouseButtonOrWheel(0x1, 0x0, false, true, 1000, 300, vBar, false, 1405, 50, 500, 4, 4, cfg, learner);
    EXPECT(engine.isDragHolding());
    EXPECT(engine.pollDragRelease(1410, cfg) == smc::DragReleaseReason::None);

    // Motionless inside band well past scrollBarReleaseMs -> stays held with 0.0 progress.
    EXPECT(engine.pollDragRelease(3000, cfg) == smc::DragReleaseReason::None);
    EXPECT(engine.isDragHolding());
    EXPECT(engine.getDragReleaseProgress(3000, cfg) == 0.0);

    // Moving vertically and laterally up to exactly 120px stays inside band.
    engine.onMouseMove(120, 80, 1120, 380, false, 3100, cfg);
    EXPECT(!engine.isDragOutsideBand());
    EXPECT(engine.pollDragRelease(4000, cfg) == smc::DragReleaseReason::None);
    EXPECT(engine.getDragReleaseProgress(4000, cfg) == 0.0);

    // 2. Crossing >120px starts countdown; moving back inside cancels countdown and keeps dragging.
    engine.onMouseMove(10, 0, 1130, 380, false, 4100, cfg);
    EXPECT(engine.isDragOutsideBand());
    EXPECT(engine.pollDragRelease(4350, cfg) == smc::DragReleaseReason::None);
    EXPECT(std::abs(engine.getDragReleaseProgress(4350, cfg) - 0.5) < 1e-6);

    // Return inside <=120px before timeout -> timer cancels and hold continues.
    engine.onMouseMove(-30, 0, 1100, 380, false, 4400, cfg);
    EXPECT(!engine.isDragOutsideBand());
    EXPECT(engine.getDragReleaseProgress(4400, cfg) == 0.0);
    EXPECT(engine.pollDragRelease(5500, cfg) == smc::DragReleaseReason::None);
    EXPECT(engine.isDragHolding());

    // 3. Crossing >120px and remaining outside (even while continuing to move further away) releases after scrollBarReleaseMs.
    engine.onMouseMove(30, 0, 1130, 380, false, 6000, cfg);
    EXPECT(engine.isDragOutsideBand());
    // Moving further outside at 6200ms must NOT reset the leave timer started at 6000ms.
    engine.onMouseMove(50, 10, 1180, 390, false, 6200, cfg);
    EXPECT(engine.pollDragRelease(6499, cfg) == smc::DragReleaseReason::None);
    EXPECT(engine.pollDragRelease(6500, cfg) == smc::DragReleaseReason::LateralPeelOff);
    EXPECT(!engine.isDragHolding());
    EXPECT(!engine.isDwellActive());
    // Must not immediately start another click/grab without crossing move threshold.
    EXPECT(!engine.pollDwellFire(7000, 52, 500, vBar, false, cfg, learner, false).has_value());

    // 4. Horizontal scrollbar stays held during wide X movement, peels off after Y >120px for scrollBarReleaseMs.
    engine.onMouseMove(20, 0, 400, 800, false, 8000, cfg);
    auto grab3 = engine.pollDwellFire(8400, 55, 500, vBar, false, cfg, learner, true);
    EXPECT(grab3.has_value() && engine.isDragHolding());
    engine.onMouseMove(250, 0, 650, 800, false, 8500, cfg);
    EXPECT(!engine.isDragOutsideBand());
    EXPECT(engine.pollDragRelease(9500, cfg) == smc::DragReleaseReason::None);
    engine.onMouseMove(0, 130, 650, 930, false, 9600, cfg);
    EXPECT(engine.isDragOutsideBand());
    EXPECT(engine.pollDragRelease(10099, cfg) == smc::DragReleaseReason::None);
    EXPECT(engine.pollDragRelease(10100, cfg) == smc::DragReleaseReason::LateralPeelOff);

    // 5. Real mouse button press cancels drag immediately without recording Signal A/B observations.
    engine.onMouseMove(20, 0, 1000, 300, false, 11000, cfg);
    (void)engine.pollDwellFire(11400, 56, 500, vBar, false, cfg, learner, false);
    EXPECT(engine.isDragHolding());
    engine.onMouseButtonOrWheel(0x1, 0x0, false, false, 1000, 300, vBar, false, 11500, 56, 500, 4, 4, cfg, learner);
    engine.onMouseButtonOrWheel(0x0, 0x1, false, false, 1000, 300, vBar, false, 11520, 56, 500, 4, 4, cfg, learner);
    EXPECT(engine.pollDragRelease(11520, cfg) == smc::DragReleaseReason::Cancelled);
    EXPECT(!engine.isDragHolding());
    EXPECT(!engine.hasPendingManualClick());
    EXPECT(learner.findRule(vBar) == nullptr);

    // 6. Modifier held cancels drag immediately.
    engine.onMouseMove(20, 0, 1000, 300, false, 12000, cfg);
    (void)engine.pollDwellFire(12400, 57, 500, vBar, false, cfg, learner, false);
    EXPECT(engine.isDragHolding());
    engine.onMouseMove(1, 0, 1001, 300, true, 12500, cfg);
    EXPECT(engine.pollDragRelease(12500, cfg) == smc::DragReleaseReason::Cancelled);
    EXPECT(!engine.isDragHolding());
}

void testBrowserScrollBarHeuristic() {
    EXPECT(smc::isScrollBarIdentifierHint("VerticalScrollBar"));
    EXPECT(smc::isScrollBarIdentifierHint("my_vscroll_track"));
    EXPECT(smc::isScrollBarIdentifierHint("HorizontalThumb"));
    EXPECT(!smc::isScrollBarIdentifierHint("SubmitButton"));
    EXPECT(!smc::isScrollBarIdentifierHint(""));

    EXPECT(smc::isKnownBrowserOrElectronContext("chrome.exe", "Chrome_WidgetWin_1"));
    EXPECT(smc::isKnownBrowserOrElectronContext("MSEDGE.EXE", "Chrome_RenderWidgetHostHWND"));
    EXPECT(smc::isKnownBrowserOrElectronContext("firefox.exe", "MozillaWindowClass"));
    EXPECT(smc::isKnownBrowserOrElectronContext("code.exe", "Chrome_WidgetWin_1"));
    EXPECT(!smc::isKnownBrowserOrElectronContext("notepad.exe", "Edit"));

    smc::RectInt fullRect{0, 0, 1920, 1080};

    // Chrome render child: right edge inside viewport -> true (96 DPI, 22px edge, 18px top/bottom).
    EXPECT(smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Document", 1910, 500, fullRect, 96));
    EXPECT(smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Pane", 1898, 25, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Document", 1890, 500, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Document", 1910, 10, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Document", 1910, 1070, fullRect, 96));

    // Top-level Chrome_WidgetWin_1 excludes top 110px (tabs/address bar/close button).
    EXPECT(!smc::isBrowserRightEdgeScrollZone("msedge.exe", "Chrome_WidgetWin_1", "Unknown", 1910, 50, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("msedge.exe", "Chrome_WidgetWin_1", "Unknown", 1910, 105, fullRect, 96));
    EXPECT(smc::isBrowserRightEdgeScrollZone("msedge.exe", "Chrome_WidgetWin_1", "Unknown", 1910, 200, fullRect, 96));

    // Firefox and Electron (code.exe) right-edge support.
    EXPECT(smc::isBrowserRightEdgeScrollZone("firefox.exe", "MozillaWindowClass", "Document", 1912, 400, fullRect, 96));
    EXPECT(smc::isBrowserRightEdgeScrollZone("code.exe", "Chrome_WidgetWin_1", "Pane", 1912, 400, fullRect, 96));

    // Interactive UIA controls must NEVER trigger right-edge scrollbar heuristic.
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Button", 1910, 500, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Hyperlink", 1910, 500, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "TabItem", 1910, 500, fullRect, 96));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Edit", 1910, 500, fullRect, 96));

    // Non-browser apps must return false.
    EXPECT(!smc::isBrowserRightEdgeScrollZone("notepad.exe", "Edit", "Document", 1910, 500, fullRect, 96));

    // Tiny windows must return false.
    smc::RectInt tinyRect{0, 0, 180, 100};
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_RenderWidgetHostHWND", "Document", 175, 50, tinyRect, 96));

    // High-DPI (144 DPI = 150%): edgeWidth = 33px, topExclude on top-level = 165px.
    EXPECT(smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_WidgetWin_1", "Document", 1888, 300, fullRect, 144));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_WidgetWin_1", "Document", 1880, 300, fullRect, 144));
    EXPECT(!smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_WidgetWin_1", "Document", 1910, 140, fullRect, 144));
    EXPECT(smc::isBrowserRightEdgeScrollZone("chrome.exe", "Chrome_WidgetWin_1", "Document", 1910, 170, fullRect, 144));
}

}  // namespace

int main() {
    testMiniJsonRoundTripAndErrors();
    testAppConfigClampingAndCsv();
    testHabitLearnerPriorsOverridesAndDecay();
    testDwellEngineBasicAndNoRepeatLoop();
    testSignalAPassiveManualLearningAndSyntheticFilter();
    testSignalBManualCorrectionAfterAutoSingle();
    testSignalCPainFreeDoubleDwellAndPreview();
    testSelfProcessNeverLearnsOrDoubleDwells();
    testScrollBarConfigAndPrediction();
    testScrollBarDragEngineLifecycle();
    testBrowserScrollBarHeuristic();

    std::cout << "Tests passed: " << g_passed << ", failed: " << g_failed << "\n";
    return (g_failed == 0) ? 0 : 1;
}
