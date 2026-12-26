#include "../src/core/AppConfig.h"
#include "../src/core/DwellEngine.h"
#include "../src/core/HabitLearner.h"
#include "../src/core/MiniJson.h"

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

    std::cout << "Tests passed: " << g_passed << ", failed: " << g_failed << "\n";
    return (g_failed == 0) ? 0 : 1;
}
