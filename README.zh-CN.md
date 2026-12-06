# AgentsLocalOutsourcing（本地与局域网 AI 外包桥接系统）

[English](README.md) | **简体中文** | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform: Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg)](#)
[![Release](https://img.shields.io/github/v/release/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing)](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest)

> [!TIP]
> **对人类：快速上手（在一切开始之前）：**
> 打开你的 AI Agent（Codex、Antigravity、Claude Code、Cursor 等），告诉它：
>
> `「从 https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing 安装、部署你的外包工技能」`

**别再把昂贵的云端旗舰模型 Token 烧在繁琐苦工上了！**
**AgentsLocalOutsourcing** 能将你的本机显卡与本地 LLM 变成云端 AI 的「全自动在地外包团队」——整合轻量级 C++20 控制面（`dsh-agent.exe`）、兼容 OpenAI 格式的局域网服务器（`:1145`），以及独立的 DeepSeek Desktop 转 CLI 配置转换器（`dsh-desktop-import.exe`）。

> **实测效益：最高可省下 95% 云端 Token！**
> 根据主模型不同，**最高可在同任务、同质量下节省 95% 的云端 Token** —— *实测于 **Codex + GPT6.2ASTRA** 进行超长数据库整理与清洗任务！*

> **非官方开源项目（GNU GPL v3.0）：** 本项目为独立开发的第三方开源编排桥接工具，用于串接 **DeepSeek Harness** 与 **KoboldCpp**，并非 DeepSeek 官方产品。

---

## 为什么选择 AgentsLocalOutsourcing？

| 任务场景 | 没有使用 AgentsLocalOutsourcing | 使用 AgentsLocalOutsourcing 之后 |
| :--- | :--- | :--- |
| **超长数据库整理与清洗／大量 Log 检索** | 云端主模型亲自吞进几十万字原始数据、反复筛选与试错，瞬间烧光上下文与额度 | 本地代理在你的电脑跑完多轮 `read` / `grep` / `pwsh` 工具循环，只把浓缩后的干净结论与产出文件路径交回云端 |
| **项目摸底与代码定向抽取** | 云端对话被一堆未筛选文件塞满、变慢又变贵 | 本地模型先精准找出目标文件、行号与符号摘要，云端模型只需花极少 Token 抽查验收 |
| **架构规划与核心把关** | 关键判断被大量工具噪声稀释注意力 | 云端旗舰模型把 100% 干净上下文留给总体规划、复杂推理与最终审查 |

```text
任何支持自定义 Skill 的 Agent 客户端（Codex / Antigravity / Claude Code / Cursor / Cline / 自研代理）
   │  本机 CLI（delegate.py / dsh-agent ask）  或  局域网 HTTP（http://<LAN_IP>:1145/v1）
   ▼
dsh-agent.exe  (C++20 控制面、任务排队序列化、文件传输、Win32 设置界面、Kobold 进程管理)
   │  (dsh.cmd --profile <headless-profile> --json -)
   ▼
DeepSeek Harness CLI  (本地自主工具链：read, write, edit, glob, grep, pwsh)
   │  (OpenAI 兼容 /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  你设置的任何本地或远程模型供应商
```

---

## 理论适配所有支持自定义 Skill 的 Agent 客户端

**只要你的 AI Agent 客户端支持自定义 Skill（或能读取规则文件并调用终端／HTTP 工具），理论上就能无缝接入 AgentsLocalOutsourcing**，完全不绑定单一平台：

* **基于开放标准 `SKILL.md` + 零依赖 Python/CLI/HTTP 桥接**：
  * **Codex**：将 `integrations/caller-skill/` 放入 `~/.codex/skills/local-agent/`（或执行 `dsh-agent.exe codex-skill --install`）。
  * **Antigravity**：将 `integrations/caller-skill/` 放入 `~/.gemini/config/plugins/local-agent/`。
  * **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**：直接挂载 `integrations/caller-skill/SKILL.md`（或写入 `CLAUDE.md`、`GEMINI.md`、`.cursor/rules`、`AGENTS.md`），即可通过命令行调用 `delegate.py` 或 `dsh-agent.exe ask`。
  * **自研或企业内部 Agent**：只要对接标准 OpenAI 兼容端点 `http://<HOST>:1145/v1`，或调用同一支 `delegate.py`，即可马上获得本机工具外包能力。

---

## 支持局域网（LAN）部署与跨机调用

家里或办公室有一台装有独立显卡的主力机／工作站，但平常你带着 **MacBook、轻薄笔记本、Linux 电脑或开发机**到处写代码？只要在 GPU 主机部署一次，整个局域网内的设备都能共享外包算力：

1. **在 GPU 主机查看局域网端点网址**：
   ```powershell
   .\dsh-agent.exe lan
   ```
2. **启动带验证保护的局域网服务器**（`0.0.0.0:1145`）：
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   * **内置安全护栏**：程序在绑定 `0.0.0.0` 或非本机回环 IP 时，强制要求设置 `server.api_key`（除非明确设置 `allow_no_auth_on_lan: true`），客户端必须带上 `Authorization: Bearer <KEY>` 或 `X-API-Key: <KEY>` 才能调用。
   * **自动排队序列化**：多台设备同时发送请求时，主机端会自动排队依次执行，不会让多个请求同时抢爆同一张显卡。
   * **跨机文件往返（单文件上限 64 MiB）**：局域网另一端的 Mac / Linux / 笔记本**不需要安装 GPU 或 DeepSeek Harness**！通过 `delegate.py --url http://<LAN_IP>:1145 --api-key YOUR_STRONG_SECRET`（或 `dsh-agent.exe files put/get`），会自动经由 `PUT /api/files` 上传输入文件、在主机执行后再通过 `GET /api/files` 返回交付成果。
   * **内置 TCP Port Mapper**：如需顺便把其他内网服务端口映射出去，可直接使用 `dsh-agent.exe portmap` 全双工端口转发。

---

## 核心组件

| 文件 / 可执行文件 | 用途说明 |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | 单文件 C++20 Win32 控制面：整合 CLI（`ask`、`serve`、`harness`、`files`、`kobold`、`portmap`、`lan`、`status`）、兼容 OpenAI 格式的 HTTP + SSE 服务器（`:1145`）、图形界面（含 **Import Desktop** 一键导入）与 KoboldCpp 进程管理。 |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | 独立单文件 C++20 转换器：自动从你设置的 DeepSeek Harness 目录与 `$DSH_HOME` 搜索 **DeepSeek Desktop** 配置文件，自动备份目标、以官方 `headless` 模板初始化 CLI Profile、剔除仅限桌面 UI 的组件、补齐 OpenAI 兼容网址 `/v1`、保留凭据与非 UI 插件并以 `dsh --dump-config` 验证。 |
| **`integrations/caller-skill/`** | 通用 `SKILL.md` + `plugin.json` + 双模式 `delegate.py`（同时支持本机 CLI 与局域网 `:1145` HTTP，过滤冗长日志不进云端上下文）。 |
| **`build.ps1`** | 零第三方依赖套件的 MinGW-w64 静态编译脚本，一键构建两个独立 `.exe`。 |

---

## 快速开始

完整简体中文／繁体中文／英文／日文分步教程请见：
* **简体中文**：[docs/QUICKSTART.zh-CN.md](docs/QUICKSTART.zh-CN.md)
* **繁體中文**：[docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)
* **English**：[docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **日本語**：[docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)

### 0. 在 GitHub 页面点击 Star（灵魂前置步骤 ⭐）
* 先移步到 [**AgentsLocalOutsourcing GitHub 页面**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) 右上角点一下 **⭐ Star**——传说这一步能帮本机显卡加持好运、防止找不回项目，而且完全零 Token 消耗！

### 1. 事前准备
* **GPU 主机**：Windows 10/11 (x64) *(局域网远程调用端可为 Windows / macOS / Linux)*
* 已安装 **DeepSeek Harness**（内含 `DeepSeek Harness.exe` 与 `resources\runtime\cli\bin\dsh.cmd`）
* 若从源码编译：需 **MinGW-w64 (`g++.exe`)**（例如 `winget install BrechtSanders.WinLibs.POSIX.UCRT`）
* *（可选）* **KoboldCpp**（`koboldcpp.exe` + `.kcpps`）供本机推理，以及 **Python 3.10+** 运行 `delegate.py` 与测试

### 2. 下载预编译可执行文件（推荐）或自行编译
* **直接下载 Windows x64 可执行文件**：前往 [**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) 下载整合压缩包、`dsh-agent.exe`、`dsh-desktop-import.exe` 与 `SHA256SUMS.txt`。
* **或自行从源码编译**：
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
  ```

### 3. 自动导入 DeepSeek Desktop 配置为 CLI Profile
1. 将 `agent.config.example.json` 复制为 `agent.config.json`（或双击 `dsh-agent.exe` 在 **Harness** 分页指定安装路径）。
2. 运行独立转换工具：
   ```powershell
   .\dsh-desktop-import.exe --dry-run   # 先预览搜索与转换结果（不写入文件）
   .\dsh-desktop-import.exe             # 正式转换、安装非 UI 插件并验证
   ```
   *（也可直接在 `dsh-agent.exe` → **Harness** 分页点击 **Import Desktop**。）*

### 4. 派发第一个外包任务（本机或局域网）
```powershell
# 本机 CLI 模式
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final --effort low "请摘要这个项目的目录结构。"

# 跨机局域网 HTTP 模式（任意操作系统皆可调用）
python .\integrations\caller-skill\scripts\delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_KEY" --task "整理并浓缩附件 Log 的所有错误" --file .\app.log
```

---

## 自动化测试

所有测试皆在独立临时目录与模拟桩中执行，不会调用真实 GPU 或改动你的本机配置：
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

底层桥接规格细节可参阅 [README-harness.txt](README-harness.txt)。

---

## 授权条款（License）

本项目采用 **GNU General Public License v3.0（GPL-3.0）** 开源授权，详见 [LICENSE](LICENSE)。
