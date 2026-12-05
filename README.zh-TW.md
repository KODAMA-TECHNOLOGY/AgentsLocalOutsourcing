# Local Harness Bridge（本地算力外包橋接器）

[English](README.md) | **繁體中文** | [日本語](README.ja.md)

> **非官方開源專案（GPL-3.0）：** 本專案為獨立開發的開源第三方橋接與輔助工具，用於串接 **DeepSeek Harness** 與 **KoboldCpp**，並非 DeepSeek 官方產品。

這是一套輕量級 Windows C++ 控制面（`dsh-agent.exe`）與獨立的 Desktop 轉 CLI 設定轉換器（`dsh-desktop-import.exe`）。它可以讓雲端 AI 代理（如 Antigravity、Codex、Claude Code 或任何相容 OpenAI API 的用戶端）將邊界明確、高 Token 消耗的常規子任務外包給本機 AI 執行，大幅節省雲端 Token 額度。

---

## 為什麼需要這個工具？

雲端旗艦模型非常適合架構設計、複雜推理與最終審查，但若讓它親自讀取幾千行程式碼、翻找大量 Log 或反覆試跑建置與測試，會消耗極大量雲端上下文與費用。

`local-agent` 將雲端模型與你本機安裝的 **DeepSeek Harness CLI**（`dsh.cmd`）及本地推理引擎（如 **KoboldCpp**）串接起來：本地代理會在你的電腦上跑完 `read` / `write` / `edit` / `glob` / `grep` / `pwsh` 工具迴圈，最後透過包裝腳本**只把精簡後的最終結論、Session ID 與交付檔案清單回傳給雲端模型**。

```text
雲端主模型（Antigravity / Codex / 區域網路用戶端）
   │  (delegate.py / CLI / HTTP :1145)
   ▼
dsh-agent.exe  (C++ 橋接層、排隊序列化、檔案傳輸、Win32 設定介面、Kobold 行程管理)
   │  (dsh.cmd --profile <headless-profile> --json -)
   ▼
DeepSeek Harness CLI  (本地工具鏈：read, write, edit, glob, grep, pwsh)
   │  (OpenAI 相容 /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  你設定的模型供應商
```

---

## 核心元件

| 檔案 / 執行檔 | 用途說明 |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | 單檔案 C++20 Win32 程式：整合 CLI（`ask`、`serve`、`harness`、`files`、`kobold`、`status`）、相容 OpenAI 的 HTTP 伺服器（`:1145`）、圖形設定介面、KoboldCpp 行程管理與 TCP 連接埠轉發。 |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | 額外獨立的單檔案 C++20 工具：自動從你設定的 DeepSeek Harness 目錄與 `$DSH_HOME` 搜尋 **DeepSeek Desktop**（Electron 桌面版）設定檔，自動剔除僅限桌面 UI 的元件與設定、正規化 OpenAI Provider 網址、保留憑證與非 UI 套件、用官方 `headless` 範本初始化 CLI 設定檔並執行 `dsh --dump-config` 驗證。 |
| **`integrations/caller-skill/`** | 給 Antigravity / Codex 用的可攜式 Skill 與 Python 包裝腳本（`delegate.py`），可過濾冗長原始事件與思考日誌。 |
| **`build.ps1`** | 零第三方相依套件的 MinGW-w64 靜態編譯腳本，一次建置兩個獨立 `.exe`。 |

---

## 快速開始

完整圖解與操作步驟請參閱三語快速上手指南：
* **繁體中文**：[docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)
* **English**：[docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **日本語**：[docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)

### 1. 事前準備
* **Windows 10/11 (x64)**
* 已安裝 **DeepSeek Harness**（內含 `DeepSeek Harness.exe` 與 `resources\runtime\cli\bin\dsh.cmd`）
* **MinGW-w64 (`g++.exe`)** 編譯環境（例如 `winget install BrechtSanders.WinLibs.POSIX.UCRT`）
* *（選用）* **KoboldCpp**（`koboldcpp.exe` + `.kcpps` 模型設定檔）供本機推理使用，以及 **Python 3.10+** 執行 Skill 包裝腳本與測試

### 2. 下載預編譯執行檔（推薦）或自行從原始碼編譯

* **直接下載 Windows x64 執行檔**：前往 [**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/local-harness-bridge/releases/latest) 下載 `dsh-agent.exe`、`dsh-desktop-import.exe` 或整合壓縮包（含 `SHA256SUMS.txt` 校驗檔）。
* **或自行編譯兩個單檔案執行檔**：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```
編譯完成後會在根目錄產生：
* `dsh-agent.exe`
* `dsh-desktop-import.exe`

*（也可搭配 `-Target agent` 或 `-Target import` 單獨編譯。）*

### 3. 設定並自動導入 DeepSeek Desktop 配置
1. 將 `agent.config.example.json` 複製為 `agent.config.json`（或直接雙擊打開 `dsh-agent.exe` GUI，在 **Harness** 分頁指定安裝路徑後儲存）。
2. 執行獨立轉換工具，自動將桌面版設定轉成 CLI 可用的無頭（Headless）Profile：
   ```powershell
   # 先預覽偵測與轉換結果，不實際寫入任何檔案：
   .\dsh-desktop-import.exe --dry-run

   # 正式轉換並導入（預設寫入 agent.config.json 的 harness.profile 或 local-agent-cli）：
   .\dsh-desktop-import.exe
   ```
   你也可以直接在 `dsh-agent.exe` GUI 的 **Harness** 分頁點擊 **Import Desktop** 按鈕一鍵匯入。

### 4. 執行第一個本地任務
```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final "請摘要這個專案的目錄結構。"
```

---

## 主要功能與指令速查

### `dsh-agent.exe` 常用指令
```powershell
# 直接派發本地任務（不需預先啟動 1145 伺服器）
dsh-agent.exe ask --workspace <DIR> --detail final --effort low "檢查 README 並整理常用腳本"

# 長提示透過 stdin 傳入（不怕引號、換行與中文跳脫問題）
Get-Content task.txt -Raw | dsh-agent.exe ask --workspace <DIR> --detail json

# 延續上一次的 Harness 工作階段
dsh-agent.exe ask --workspace <DIR> --session <SESSION_ID> "接著執行單元測試"

# 啟動相容 OpenAI 格式的 HTTP 與檔案傳輸伺服器（預設埠 1145）
dsh-agent.exe serve --host 127.0.0.1 --port 1145

# 原封不動透傳指令給已安裝的 DeepSeek Harness CLI
dsh-agent.exe harness -- --profile local-agent-cli --help
```

### `dsh-desktop-import.exe` 轉換工具參數
```powershell
dsh-desktop-import.exe [--harness PATH] [--profile NAME] [--dsh-home PATH] [--desktop-dir PATH]
                       [--provider NAME] [--model ID] [--effort LEVEL]
                       [--dry-run] [--json] [--update-config] [--no-v1-normalize]
```
* 依序從 `--desktop-dir`、`--dsh-home`、`%DSH_HOME%`、所設定 DeepSeek Harness 目錄底下的可攜路徑（`.dsh/profiles/desktop`、`dsh-home`、`data/.dsh` 等）以及 `%USERPROFILE%\.dsh\profiles\desktop` 自動搜尋桌面版配置。
* **完全不改動原本的 `desktop` 設定檔**；覆蓋既有目標 Profile 前會自動備份至 `profiles/.backups/`。
* 自動剔除 `ui-*`、`dsh-client-ui-*`、`dsh-web-app` 等介面層，保留模型、權限、`llm-pi-ai`、非 UI Bundles 與外掛相依性，並為無頭 CLI 重新啟用 `credentials`、`authorization` 與 `deepseek-account`。

### HTTP API（Port `1145`）
* `POST /v1/chat/completions`（亦保留 `/v1/completions`、`/v1/responses`）
* `PUT /api/files?name=input.bin` 與 `GET /api/files?path=...`（單檔上限 64 MiB）
* `GET /api/instructions`

更深入的技術細節可參閱 [README-harness.txt](README-harness.txt)。

---

## 自動化測試

所有測試皆在獨立暫存目錄與本地模擬樁中執行，不會呼叫真實 GPU 模型或改動你的本機設定：
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

---

## 專案結構

```text
.
├── dsh_agent.cpp                 # 主控程式（CLI、HTTP 伺服器、GUI、Kobold 管理）
├── dsh_desktop_import.cpp        # 獨立單檔案 Desktop 轉 CLI 設定工具
├── build.ps1                     # MinGW-w64 靜態編譯腳本
├── agent.config.example.json     # 設定檔範本（無個人路徑或金鑰）
├── disable-smartscreen.ps1       # 選用的 Windows SmartScreen 輔助腳本
├── README.md / README.zh-TW.md / README.ja.md
├── README-harness.txt            # Harness 橋接規格技術備忘
├── docs/
│   ├── QUICKSTART.en.md
│   ├── QUICKSTART.zh-TW.md
│   └── QUICKSTART.ja.md
├── integrations/
│   └── caller-skill/             # 給 Antigravity / Codex 用的 Skill 與 delegate.py
├── skills/ & plugins/            # Legacy 模式範例技能與外掛
├── tests/                        # 整合測試與回歸測試
└── LICENSE                       # GNU GPL v3.0 授權條款
```

---

## 授權條款（License）

本專案採用 **GNU General Public License v3.0（GPL-3.0）** 開源授權，詳見 [LICENSE](LICENSE)。
