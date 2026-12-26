# SmartMouseClicker

基於 [DavidAnson/MouseButtonClicker](https://github.com/DavidAnson/MouseButtonClicker)（MIT 授權）擴充的原生 Win32 C++17 智慧停留自動點擊工具，專為減少手指反覆按壓負擔（如滑鼠手、扳機指）而設計。

> 保留原版極致輕量、零執行時期依賴與精準 Raw Input 追蹤的特性，並新增**系統匣 UI**、**可自訂停頓秒數**、**游標旁倒數進度環**，以及**單擊／雙擊習慣辨識引擎**。

---

## 主要功能

1. **可自訂停頓秒數與防抖門檻（Native Win32 設定視窗）**
   - 停頓觸發秒數：`0.15 秒 ～ 3.00 秒`（步進 `0.05 秒`），套用即刻生效。
   - 防抖移動門檻：`2 ～ 40 px`，避免手部微抖或繪圖板／懸空筆造成誤觸，點擊後須移出門檻才會進入下一輪倒數。
   - 支援全域暫停／恢復快捷鍵 **`F8`**、按住 `Ctrl / Shift / Alt` 自動暫停、以及停用程式黑名單（如遊戲、繪圖區）。
   - 開機自動啟動開關與便攜優先 JSON 設定檔（`SmartMouseClicker.json`）。

2. **游標旁防鋸齒倒數進度環**
   - 純 C++ 32-bit 預乘 Alpha 繪製（無 GDI+ 依賴，穿透滑鼠不搶焦點）。
   - **藍色進度環**：即將觸發 **左鍵單擊**。
   - **橘色雙環進度環**：即將觸發 **左鍵雙擊**。
   - 若判斷與預期不同，只要微移滑鼠即可立即取消。

3. **Click vs. Double Click 使用者習慣辨識引擎**
   - 透過背景執行緒呼叫 **Windows UI Automation (`IUIAutomation`)** 擷取情境鍵：`(程式名稱, 視窗類別, 元件類型)`，不阻塞滑鼠輸入。
   - **三種無痛學習訊號**：
     - **訊號 A（手動操作觀察）**：記錄使用者平時手動在該情境下是單擊或雙擊。
     - **訊號 B（自動單擊後手動補點）**：程式自動單擊後 `1.5 秒` 內，若使用者同處手動補按一下，以高權重（`1.5`）學習為雙擊。
     - **訊號 C（免按鍵二次停頓學習）**：專為手痛／扳機指設計；自動單擊後 `2.5 秒` 內只要微移游標再停在同位置一次，當次直接補發**雙擊**並記錄雙擊習慣。
   - **自身輸入隔離**：透過 `SendInput` `dwExtraInfo` 簽章排除自身模擬點擊，避免回饋迴圈；並對自身視窗強制單擊且不寫入學習資料。
   - **保守安全閥與冷啟動預設**：預設桌面與檔案總管清單項目為雙擊；其他項目須達最少觀察次數（預設 `3` 次）且雙擊信心比例達門檻（預設 `70%`）才會自動升級為雙擊，並可於「習慣規則管理」分頁逐項手動覆寫。

> 註：目前專注於左鍵單擊／雙擊自動化，右鍵觸發暫不在本版範圍內。

---

## 取得執行檔與建置方式

### 下載免安裝執行檔
每次推送至 `main` 分支時，GitHub Actions 會自動編譯 Windows `x64` 與 `x86` 版本：
前往本專案的 **Actions** 頁面 → 點開最新的 `Build and Test` 執行紀錄 → 在 **Artifacts** 下載 `SmartMouseClicker-win-x64.zip`（或 `x86`）解壓執行即可。

### 本機開發與測試
- **Linux 執行核心單元測試**：
  ```bash
  make test
  ```
- **Linux 交叉編譯 Windows 64-bit 執行檔**（需安裝 `g++-mingw-w64-x86-64`）：
  ```bash
  make win64
  ```
- **Windows MSVC 編譯**：
  於 `Developer Command Prompt for VS` 執行：
  ```cmd
  BuildAll.cmd
  ```

---

## 致謝與授權

本專案延續自 David Anson 的 [MouseButtonClicker](https://github.com/DavidAnson/MouseButtonClicker)（原始檔歷史保留於 Git commit 紀錄），採用 **MIT License** 釋出，詳見 [LICENSE](LICENSE)。
