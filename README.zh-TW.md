# AgentsLocalOutsourcing（本地與區域網路 AI 外包橋接系統）

[English](README.md) | [简体中文](README.zh-CN.md) | **繁體中文** | [日本語](README.ja.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform: Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg)](#)
[![Release](https://img.shields.io/github/v/release/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing)](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest)

> [!TIP]
> **對人類：快速上手（在一切開始之前）：**
> 打開你的 AI Agent（Codex、Antigravity、Claude Code、Cursor 等），告訴它：
>
> `「從 https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing 安裝、部署你的外包工技能」`

**別再把昂貴的雲端旗艦模型 Token 燒在繁瑣苦工上了！**
**AgentsLocalOutsourcing** 能將你的本機顯示卡與本地 LLM 變成雲端 AI 的「全自動在地外包團隊」——整合輕量級 C++20 控制面（`dsh-agent.exe`）、相容 OpenAI 格式的區域網路伺服器（`:1145`），以及獨立的 DeepSeek Desktop 轉 CLI 設定轉換器（`dsh-desktop-import.exe`）。

> **實測效益：最高可省下 95% 雲端 Token！**
> 根據主模型不同，**最高可在同任務、同質量下節省 95% 的雲端 Token** —— *實測於 **Codex + GPT6.2ASTRA** 進行超長數據庫整理與清洗任務！*

> **非官方開源專案（GNU GPL v3.0）：** 本專案為獨立開發的第三方開源編排橋接工具，用於串接 **DeepSeek Harness** 與 **KoboldCpp**，並非 DeepSeek 官方產品。

---

## 為什麼選擇 AgentsLocalOutsourcing？

| 任務場景 | 沒有使用 AgentsLocalOutsourcing | 使用 AgentsLocalOutsourcing 之後 |
| :--- | :--- | :--- |
| **超長數據庫整理與清洗／大量 Log 檢索** | 雲端主模型親自吞進幾十萬字原始資料、反覆篩選與試錯，瞬間燒光上下文與額度 | 本地代理在你的電腦跑完多輪 `read` / `grep` / `pwsh` 工具迴圈，只把濃縮後的乾淨結論與產出檔路徑交回雲端 |
| **專案摸底與程式碼定向抽取** | 雲端對話被一堆未篩選檔案塞滿、變慢又變貴 | 本地模型先精準找出目標檔案、行號與符號摘要，雲端模型只需花極少 Token 抽查驗收 |
| **架構規劃與核心把關** | 關鍵判斷被大量工具雜訊稀釋注意力 | 雲端旗艦模型把 100% 乾淨上下文留給總體規劃、複雜推理與最終審查 |

```text
任何支援自定義 Skill 的 Agent 客戶端（Codex / Antigravity / Claude Code / Cursor / Cline / 自研代理）
   │  本機 CLI（delegate.py / dsh-agent ask）  或  區域網路 HTTP（http://<LAN_IP>:1145/v1）
   ▼
dsh-agent.exe  (C++20 控制面、任務排隊序列化、檔案傳輸、Win32 設定介面、Kobold 行程管理)
   │  (dsh.cmd --profile <headless-profile> --json -)
   ▼
DeepSeek Harness CLI  (本地自主工具鏈：read, write, edit, glob, grep, pwsh)
   │  (OpenAI 相容 /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  你設定的任何本地或遠端模型供應商
```

---

## 理論適配所有支援自定義 Skill 的 Agent 客戶端

**只要你的 AI Agent 客戶端支援自定義 Skill（或能讀取規則檔並呼叫終端機／HTTP 工具），理論上就能無縫接入 AgentsLocalOutsourcing**，完全不綁定單一平台：

* **基於開放標準 `SKILL.md` + 零依賴 Python/CLI/HTTP 橋接**：
  * **Codex**：將 `integrations/caller-skill/` 放入 `~/.codex/skills/local-agent/`（或執行 `dsh-agent.exe codex-skill --install`）。
  * **Antigravity**：將 `integrations/caller-skill/` 放入 `~/.gemini/config/plugins/local-agent/`。
  * **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**：直接掛載 `integrations/caller-skill/SKILL.md`（或寫入 `CLAUDE.md`、`GEMINI.md`、`.cursor/rules`、`AGENTS.md`），即可透過命令列呼叫 `delegate.py` 或 `dsh-agent.exe ask`。
  * **自研或企業內部 Agent**：只要對接標準 OpenAI 相容端點 `http://<HOST>:1145/v1`，或呼叫同一支 `delegate.py`，即可馬上獲得本機工具外包能力。

---

## 支援區域網路（LAN）部署與跨機調用

家裡或辦公室有一台裝有獨立顯示卡的主力機／工作站，但平常你帶著 **MacBook、輕薄筆電、Linux 電腦或開發機**到處寫程式？只要在 GPU 主機部署一次，整個區域網路內的裝置都能共享外包算力：

1. **在 GPU 主機查看區域網路端點網址**：
   ```powershell
   .\dsh-agent.exe lan
   ```
2. **啟動帶驗證保護的區域網路伺服器**（`0.0.0.0:1145`）：
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   * **內建安全護欄**：程式在綁定 `0.0.0.0` 或非本機迴環 IP 時，強制要求設定 `server.api_key`（除非明確設定 `allow_no_auth_on_lan: true`），用戶端必須帶上 `Authorization: Bearer <KEY>` 或 `X-API-Key: <KEY>` 才能呼叫。
   * **自動排隊序列化**：多台設備同時發送請求時，主機端會自動排隊依序執行，不會讓多個請求同時搶爆同一張顯卡。
   * **跨機檔案往返（單檔上限 64 MiB）**：區網另一端的 Mac / Linux / 筆電**不需要安裝 GPU 或 DeepSeek Harness**！透過 `delegate.py --url http://<LAN_IP>:1145 --api-key YOUR_STRONG_SECRET`（或 `dsh-agent.exe files put/get`），會自動經由 `PUT /api/files` 上傳輸入檔、在主機執行後再透過 `GET /api/files` 回傳交付成果。
   * **內建 TCP Port Mapper**：如需順便把其他內網服務埠映射出去，可直接使用 `dsh-agent.exe portmap` 全雙工連接埠轉發。

---

## 核心元件

| 檔案 / 執行檔 | 用途說明 |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | 單檔案 C++20 Win32 控制面：整合 CLI（`ask`、`serve`、`harness`、`files`、`kobold`、`portmap`、`lan`、`status`）、相容 OpenAI 格式的 HTTP + SSE 伺服器（`:1145`）、圖形介面（含 **Import Desktop** 一鍵匯入）與 KoboldCpp 行程管理。 |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | 獨立單檔案 C++20 轉換器：自動從你設定的 DeepSeek Harness 目錄與 `$DSH_HOME` 搜尋 **DeepSeek Desktop** 設定檔，自動備份目標、以官方 `headless` 範本初始化 CLI Profile、剔除僅限桌面 UI 的元件、補齊 OpenAI 相容網址 `/v1`、保留憑證與非 UI 外掛並以 `dsh --dump-config` 驗證。 |
| **`integrations/caller-skill/`** | 通用 `SKILL.md` + `plugin.json` + 雙模式 `delegate.py`（同時支援本機 CLI 與區網 `:1145` HTTP，過濾冗長日誌不進雲端上下文）。 |
| **`build.ps1`** | 零第三方相依套件的 MinGW-w64 靜態編譯腳本，一鍵建置兩個獨立 `.exe`。 |

---

## 快速開始

完整繁體中文／簡體中文／英文／日文逐步教學請見：
* **繁體中文**：[docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)
* **简体中文**：[docs/QUICKSTART.zh-CN.md](docs/QUICKSTART.zh-CN.md)
* **English**：[docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **日本語**：[docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)

### 0. 在 GitHub 頁面點擊 Star（靈魂前置步驟 ⭐）
* 先移步到 [**AgentsLocalOutsourcing GitHub 頁面**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) 右上角點一下 **⭐ Star**——傳說這一步能幫本機顯示卡加持好運、防止找不回專案，而且完全零 Token 消耗！

### 1. 事前準備
* **GPU 主機**：Windows 10/11 (x64) *(區域網路遠端呼叫端可為 Windows / macOS / Linux)*
* 已安裝 **DeepSeek Harness**（內含 `DeepSeek Harness.exe` 與 `resources\runtime\cli\bin\dsh.cmd`）
* 若從原始碼編譯：需 **MinGW-w64 (`g++.exe`)**（例如 `winget install BrechtSanders.WinLibs.POSIX.UCRT`）
* *（選用）* **KoboldCpp**（`koboldcpp.exe` + `.kcpps`）供本機推理，以及 **Python 3.10+** 執行 `delegate.py` 與測試

### 2. 下載預編譯執行檔（推薦）或自行編譯
* **直接下載 Windows x64 執行檔**：前往 [**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) 下載整合壓縮包、`dsh-agent.exe`、`dsh-desktop-import.exe` 與 `SHA256SUMS.txt`。
* **或自行從原始碼編譯**：
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
  ```

### 3. 自動導入 DeepSeek Desktop 配置為 CLI Profile
1. 將 `agent.config.example.json` 複製為 `agent.config.json`（或雙擊 `dsh-agent.exe` 在 **Harness** 分頁指定安裝路徑）。
2. 執行獨立轉換工具：
   ```powershell
   .\dsh-desktop-import.exe --dry-run   # 先預覽搜尋與轉換結果（不寫入檔案）
   .\dsh-desktop-import.exe             # 正式轉換、安裝非 UI 外掛並驗證
   ```
   *（也可直接在 `dsh-agent.exe` → **Harness** 分頁點擊 **Import Desktop**。）*

### 4. 派發第一個外包任務（本機或區網）
```powershell
# 本機 CLI 模式
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final --effort low "請摘要這個專案的目錄結構。"

# 跨機區域網路 HTTP 模式（任意作業系統皆可呼叫）
python .\integrations\caller-skill\scripts\delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_KEY" --task "整理並濃縮附件 Log 的所有錯誤" --file .\app.log
```

---

## 自動化測試

所有測試皆在獨立暫存目錄與模擬樁中執行，不會呼叫真實 GPU 或改動你的本機配置：
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

底層橋接規格細節可參閱 [README-harness.txt](README-harness.txt)。

---

## 授權條款（License）

本專案採用 **GNU General Public License v3.0（GPL-3.0）** 開源授權，詳見 [LICENSE](LICENSE)。
