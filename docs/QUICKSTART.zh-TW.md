# AgentsLocalOutsourcing — 快速上手與使用教學（繁體中文）

[README](../README.zh-TW.md) | [English](QUICKSTART.en.md) | [简体中文](QUICKSTART.zh-CN.md) | **繁體中文** | [日本語](QUICKSTART.ja.md)

> [!TIP]
> **對人類：快速上手（在一切開始之前）：**
> 打開你的 AI Agent（Codex、Antigravity、Claude Code、Cursor 等），告訴它：
>
> `「從 https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing 安裝、部署你的外包工技能」`

本教學帶你下載或編譯 **AgentsLocalOutsourcing**（`dsh-agent.exe` 與 `dsh-desktop-import.exe`）、使用單文件工具自動把 DeepSeek Desktop 設定導入成 CLI 無頭設定檔、部署區域網路遠端調用，並讓任何支援自定義 Skill 的雲端 AI 在同任務同品質下最高省下 95% Token。

---

## 步驟 0：在 GitHub 頁面點擊 Star ⭐

在把髒活正式交給本機顯示卡之前，先到 [**AgentsLocalOutsourcing GitHub 頁面**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) 右上角點擊 **⭐ Star**：
* 消耗 **0 雲端 Token** 與 **0 VRAM**
* 方便追蹤後續版本與執行檔更新（`dsh-agent.exe` / `dsh-desktop-import.exe`）
* 順手給本地外包模型滿滿的士氣加成，寫碼清洗更順暢！

---

## 步驟 1：下載預編譯執行檔或自行編譯

* **方式 A（最快）：** 直接前往 [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) 下載 `AgentsLocalOutsourcing-v1.0.0-win-x64.zip`（或單獨下載兩個 `.exe`），解壓縮到任意資料夾即可使用。
* **方式 B（自行編譯）：** 確認本機已安裝 MinGW-w64（`g++.exe`），例如透過 `winget install BrechtSanders.WinLibs.POSIX.UCRT` 安裝後，在專案根目錄執行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

準備完成後會獲得兩個不依賴外部 DLL 的獨立執行檔：
* `dsh-agent.exe`：主控制程式（CLI、Port `1145` 區域網路 HTTP 伺服器、Win32 設定介面、KoboldCpp 行程管理）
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

---

## 步驟 4：實測本機派發任務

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

## 步驟 5：接入任何支援自定義 Skill 的 Agent 客戶端

因為 `integrations/caller-skill/` 採用通用 `SKILL.md` ＋零依賴 Python 包裝器（`delegate.py`），**理論上所有支援自定義 Skill 或自訂 Shell／HTTP 工具的 Agent 客戶端皆可適配**：

* **Codex**：將 `integrations/caller-skill/SKILL.md` 與 `scripts/` 複製到 `%USERPROFILE%\.codex\skills\local-agent\`（或執行 `.\dsh-agent.exe codex-skill --install`）。
* **Antigravity**：將 `integrations/caller-skill/` 放入 `%USERPROFILE%\.gemini\config\plugins\local-agent\`。
* **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**：直接掛載 `integrations/caller-skill/SKILL.md`（或將內容納入 `CLAUDE.md`、`GEMINI.md`、`.cursor/rules`、`AGENTS.md`），並確保 `delegate.py` 可被呼叫即可。
* **自研或企業內部代理**：可直接讓代理呼叫 `delegate.py`，或對接 `http://<HOST>:1145/v1/chat/completions`。

*(在本機 CLI 模式下使用時，請將 `dsh-agent.exe` 所在資料夾加入 `PATH`，或設定環境變數 `LOCAL_AGENT_EXE`。)*

---

## 步驟 6：區域網路（LAN）部署與跨機遠端調用

你可以在一台擁有獨立顯卡的 Windows 主機部署 `AgentsLocalOutsourcing`，讓同一區網內的 **MacBook、輕薄筆電、Linux 電腦或多台開發機** 遠端委派任務：

### 在 Windows GPU 主機端
1. 查看可用的區域網路端點網址：
   ```powershell
   .\dsh-agent.exe lan
   ```
2. 啟動帶金鑰驗證的 LAN HTTP 伺服器（`0.0.0.0:1145`）：
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   *(為確保內網安全，綁定 `0.0.0.0` 時預設必須提供 `--api-key` 或在 `agent.config.json` 設定 `server.api_key`，除非顯式開啟 `allow_no_auth_on_lan: true`。同時請確認 Windows 防火牆在「私人網路」允許 TCP `1145` 連入。)*
3. *（選用）* 若需將主機其他內部埠轉發給區網設備，可使用內建的 `.\dsh-agent.exe portmap`。

### 在區網內的任一遠端裝置（macOS / Linux / Windows）
1. **透過 `delegate.py` 一鍵跨機呼叫**（遠端機器不需安裝 GPU 或 Harness）：
   ```bash
   python delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_STRONG_SECRET" \
     --file ./huge_dataset.csv \
     --task "統計格式錯誤的行數、列出前 5 筆錯誤行號，並輸出整理後的 cleaned.csv"
   ```
   亦可直接設定環境變數 `LOCAL_AGENT_URL` 與 `LOCAL_AGENT_API_KEY`。
2. **或直接呼叫 HTTP 與檔案傳輸 API（單檔上限 64 MiB）**：
   ```powershell
   .\dsh-agent.exe files put .\data.bin data.bin --url http://192.168.1.50:1145
   .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://192.168.1.50:1145
   ```
   ```json
   POST http://192.168.1.50:1145/v1/chat/completions
   Headers: Authorization: Bearer YOUR_STRONG_SECRET   （或 X-API-Key: YOUR_STRONG_SECRET）
   {
     "model": "local-agent",
     "messages": [{"role": "user", "content": "檢查剛上傳的檔案並產出報告"}],
     "files": [".local-agent/uploads/data.bin"],
     "reasoning_effort": "low",
     "stream": false
   }
   ```

---

## 給本地低量化模型派工的實戰訣竅

* **把技術路徑切細鎖死**：明確寫出目標檔案、`grep` 關鍵字、允許修改的範圍與驗收格式；**避免對幾千行大檔下「包含但不限於……」這類開放式指令**，否則本地模型會過度探索導致耗時過長甚至逾時。
* **單機序列化執行**：本地只有一張顯示卡／一個模型實例，一次只派發一個委派任務（`:1145` 端也會自動排隊序列化）。
* **預設用 `--effort low --detail final`**：只有需要排查失敗原因時才調高為 `--detail tools`。
* **主模型必須抽查驗收**：確認 JSON 的 `ok`、`error` 與退出碼後，抽查本地模型回報的行號、diff 或測試輸出，不可直接盲信。

---

## 常見問題排解

* **出現 `profile "desktop" is managed exclusively by the Electron application`**：代表 `harness.profile` 誤填了 `desktop`。請執行 `dsh-desktop-import.exe` 產生 `local-agent-cli` 並改用該名稱。
* **出現 `LAN bind requires server.api_key`**：代表以 `serve --host 0.0.0.0` 啟動但未設定金鑰。請加上 `--api-key <SECRET>` 或於 `agent.config.json` 設定 `server.api_key`。
* **任務執行逾時**：通常是提示範圍過大造成本地模型在大型檔案裡來回搜尋太多次。請縮小指定行數或拆分成具體小步驟後重試一次。
* **Port `5001` 與 `1145` 混淆**：`5001` 是 KoboldCpp 推理埠；`1145` 是 `dsh-agent.exe serve` 對外提供的埠；本機直接跑 `dsh-agent.exe ask` 時**不須**先開 `1145`。
