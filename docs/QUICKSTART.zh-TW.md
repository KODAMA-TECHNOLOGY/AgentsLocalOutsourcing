# Local Harness Bridge — 快速上手與使用教學（繁體中文）

[README](../README.zh-TW.md) | [English](QUICKSTART.en.md) | **繁體中文** | [日本語](QUICKSTART.ja.md)

本教學帶你從零編譯 **Local Harness Bridge**（`dsh-agent.exe` 與 `dsh-desktop-import.exe`）、使用單文件轉換工具自動把 DeepSeek Desktop（桌面版）設定導入成 CLI 無頭設定檔、串接 KoboldCpp，並讓雲端 AI（Antigravity / Codex）正式把繁瑣子任務掛包給本地模型執行。

---

## 步驟 1：下載預編譯執行檔或自行編譯

* **方式 A（最快）：** 直接前往 [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/local-harness-bridge/releases/latest) 下載 `local-harness-bridge-v1.0.0-win-x64.zip`（或單獨下載兩個 `.exe`），解壓縮到任意資料夾即可使用。
* **方式 B（自行編譯）：** 確認本機已安裝 MinGW-w64（`g++.exe`），例如透過 `winget install BrechtSanders.WinLibs.POSIX.UCRT` 安裝後，在專案根目錄執行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

準備完成後會獲得兩個不依賴外部 DLL 的獨立執行檔：
* `dsh-agent.exe`：主控制程式（CLI、Port `1145` HTTP 伺服器、Win32 設定介面、KoboldCpp 行程管理）
* `dsh-desktop-import.exe`：獨立的 Desktop 轉 CLI 設定轉換器

---

## 步驟 2：建立與設定 `agent.config.json`

先複製範本建立設定檔：

```powershell
Copy-Item .\agent.config.example.json .\agent.config.json
```

或直接雙擊 `dsh-agent.exe` 開啟圖形介面進行設定：
1. **Harness 分頁**：選擇已安裝的 DeepSeek Harness 目錄、`DeepSeek Harness.exe` 或 `resources\runtime\cli\bin\dsh.cmd`。**Task profile** 建議維持 `local-agent-cli`（可自訂名稱，但不可使用 `desktop` 或 `headless` 等保留名稱），完成後點擊 **Save Harness**。
2. **Kobold 分頁** *（若要使用本機模型）*：填入 `Executable`（`koboldcpp.exe`）、`Config (.kcpps)`、`Host`（`127.0.0.1`）與 `Port`（`5001`），可點擊 **Start Kobold** 測試啟動。
3. **General 分頁**：設定預設 `Workspace` 與 `Detail`（建議 `final`），點擊 **Save config**。

> **觀念釐清**：General 頁上標示 **Legacy** 的欄位（`Legacy upstream`、`Legacy model`、`Max steps`、`Legacy stream`）以及 `Skills`、`Plugins` 分頁，**只在手動將 `"backend"` 改為 `"legacy"` 時才會生效**；在預設 `"backend": "harness"` 模式下，所有工具與模型連線皆由 DeepSeek Harness 統一接管。

---

## 步驟 3：自動將 DeepSeek Desktop 設定轉為 CLI 配置

因為 `dsh` CLI 禁止直接以 `desktop` Profile 啟動（會報錯 `profile "desktop" is managed exclusively by the Electron application`），請使用 `dsh-desktop-import.exe` 自動搜尋並轉換桌面版設定。

### 先預覽轉換內容（不寫入檔案）
```powershell
.\dsh-desktop-import.exe --dry-run
```

### 正式轉換並驗證
```powershell
# 自動讀取 agent.config.json 中的 harness.path 與 harness.profile 進行轉換與驗證：
.\dsh-desktop-import.exe

# 進階：導入同時將 CLI 預設模型指定為本機 Kobold，並回寫 agent.config.json：
.\dsh-desktop-import.exe --provider kobold --model qwen4-35b-express --effort low --update-config
```

你也可以直接在 `dsh-agent.exe` 介面的 **Harness** 分頁點擊 **Import Desktop** 按鈕一鍵完成。

### `dsh-desktop-import.exe` 在背景做了什麼？
1. **多路徑搜尋桌面設定**：依 `--desktop-dir`、`--dsh-home`、`%DSH_HOME%`、所設定 DeepSeek Harness 安裝目錄內／旁的可攜路徑（`.dsh/profiles/desktop`、`dsh-home`、`data/.dsh` 等）以及 `%USERPROFILE%\.dsh\profiles\desktop` 尋找桌面版配置。
2. **安全備份、不改原檔**：完全不動原本的 `desktop` 資料夾；若目標 Profile 已存在，先備份舊的 `cordis.patch.yml` 與 `package.json` 到 `profiles/.backups/`。
3. **以官方範本初始化**：呼叫 `dsh <profile> --from-default-profile headless --help` 建立與目前 Harness 版本相符的基礎結構。
4. **剔除 UI、保留功能**：移除 `@deepseek-ai/dsh-web-app` 與 `ui-*` / `dsh-client-ui-*` 等僅供視窗介面使用的項目；完整保留 `agent-default-model`、`permission`、`llm-pi-ai`、非 UI Bundles 與外掛 `dependencies`（若有相依外掛會自動執行 `dsh plugin --profile <profile> install`）。
5. **URL 正規化與憑證啟用**：自動替 `openai-completions` 類型的裸網址（如 `http://127.0.0.1:5001`）補上 `/v1`（可用 `--no-v1-normalize` 關閉），並重新開啟在無頭範本中預設停用的 `credentials`、`authorization`、`deepseek-account`。
6. **正式驗證**：執行 `dsh --profile <profile> --dump-config` 確認設定樹可正常組合。

---

## 步驟 4：實測派發本地任務

先用一條唯讀任務測試端到端是否順暢：

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --detail final --effort low "列出頂層目錄檔案，並用兩句話總結這個專案的用途。"
```

若提示詞較長、包含多行換行或特殊引號，建議透過 stdin 傳入（不會變殼層指令）：

```powershell
Get-Content .\task.txt -Raw -Encoding UTF8 | .\dsh-agent.exe ask --workspace "C:\path\to\project" --detail json
```

延續同一個工作階段（須傳入上次回傳的精確 `session` ID 與相同 workspace）：

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --session session-xxxx "請執行測試腳本並回報通過與否。"
```

---

## 步驟 5：接入雲端代理（Antigravity 與 Codex）

使用專案內提供的 `integrations/caller-skill/`，就能透過 `delegate.py` 過濾原始事件與思考紀錄，避免洗爆雲端上下文。

### 接入 Antigravity
1. 在 `%USERPROFILE%\.gemini\config\plugins\local-agent\` 建立以下目錄結構並複製檔案：
   ```text
   %USERPROFILE%\.gemini\config\plugins\local-agent\
   ├── plugin.json                      # 來自 integrations/caller-skill/plugin.json
   └── skills\local-agent\
       ├── SKILL.md                     # 來自 integrations/caller-skill/SKILL.md
       └── scripts\delegate.py          # 來自 integrations/caller-skill/scripts/delegate.py
   ```
2. 將 `dsh-agent.exe` 所在資料夾加入系統 `PATH`，或設定環境變數 `LOCAL_AGENT_EXE=你的路徑\dsh-agent.exe`。

### 接入 Codex
將 `integrations/caller-skill/SKILL.md` 與 `integrations/caller-skill/scripts/` 複製到 `%USERPROFILE%\.codex\skills\local-agent\`（或執行 `.\dsh-agent.exe codex-skill --install` 匯出內建精簡範本）。

---

## 給本地低量化模型派工的實戰訣竅

* **把技術路徑切細鎖死**：明確寫出目標檔案、`grep` 關鍵字、允許修改的範圍與驗收格式；**避免對幾千行大檔下「包含但不限於……」這類開放式指令**，否則本地模型會過度探索導致耗時過長甚至逾時。
* **單機序列化執行**：本地通常只有一張顯示卡／一個 Kobold 實例，一次只派發一個委派任務，同類小檢查可合併成單一批次。
* **預設用 `--effort low --detail final`**：只有需要排查失敗原因時才調高為 `--detail tools`。
* **主模型必須抽查驗收**：確認 JSON 的 `ok`、`error` 與退出碼後，抽查本地模型回報的行號、diff 或測試輸出，不可直接盲信。

---

## 區域網路 / HTTP API 速查（Port `1145`）

啟動伺服器（`dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_SECRET`）：
* **上傳檔案（單檔最大 64 MiB）**：
  ```powershell
  .\dsh-agent.exe files put .\data.bin data.bin --url http://127.0.0.1:1145
  ```
* **透過 HTTP 派發任務**：
  ```json
  POST http://127.0.0.1:1145/v1/chat/completions
  {
    "messages": [{"role": "user", "content": "檢查剛上傳的檔案並產出報告"}],
    "files": [".local-agent/uploads/data.bin"],
    "reasoning_effort": "low",
    "stream": false
  }
  ```
* **下載交付成果**：
  ```powershell
  .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://127.0.0.1:1145
  ```

---

## 常見問題排解

* **出現 `profile "desktop" is managed exclusively by the Electron application`**：代表 `harness.profile` 誤填了 `desktop`。請執行 `dsh-desktop-import.exe` 產生 `local-agent-cli` 並改用該名稱。
* **任務執行逾時**：通常是提示範圍過大造成本地模型在大型檔案裡來回搜尋太多次。請縮小指定行數或拆分成具體小步驟後重試一次。
* **Port `5001` 與 `1145` 混淆**：`5001` 是 KoboldCpp 推理埠；`1145` 是 `dsh-agent.exe serve` 對外提供的埠；本機直接跑 `dsh-agent.exe ask` 時**不須**先開 `1145`。
