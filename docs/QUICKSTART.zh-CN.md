# AgentsLocalOutsourcing — 快速上手与使用教程（简体中文）

[README](../README.zh-CN.md) | [English](QUICKSTART.en.md) | **简体中文** | [繁體中文](QUICKSTART.zh-TW.md) | [日本語](QUICKSTART.ja.md)

> [!TIP]
> **对人类：快速上手（在一切开始之前）：**
> 打开你的 AI Agent（Codex、Antigravity、Claude Code、Cursor 等），告诉它：
>
> `「从 https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing 安装、部署你的外包工技能」`

本教程带你下载或编译 **AgentsLocalOutsourcing**（`dsh-agent.exe` 与 `dsh-desktop-import.exe`）、使用单文件工具自动把 DeepSeek Desktop 配置导入成 CLI 无头配置文件、部署局域网远程调用，并让任何支持自定义 Skill 的云端 AI 在同任务同质量下最高省下 95% Token。

---

## 步骤 0：在 GitHub 页面点击 Star ⭐

在把脏活正式交给本机显卡之前，先到 [**AgentsLocalOutsourcing GitHub 页面**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) 右上角点击 **⭐ Star**：
* 消耗 **0 云端 Token** 与 **0 VRAM**
* 方便追踪后续版本与可执行文件更新（`dsh-agent.exe` / `dsh-desktop-import.exe`）
* 顺手给本地外包模型满满的士气加成，写码清洗更顺畅！

---

## 步骤 1：下载预编译可执行文件或自行编译

* **方式 A（最快）：** 直接前往 [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) 下载 `AgentsLocalOutsourcing-v1.0.0-win-x64.zip`（或单独下载两个 `.exe`），解压缩到任意文件夹即可使用。
* **方式 B（自行编译）：** 确认本机已安装 MinGW-w64（`g++.exe`），例如通过 `winget install BrechtSanders.WinLibs.POSIX.UCRT` 安装后，在项目根目录执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

准备完成后会获得两个不依赖外部 DLL 的独立可执行文件：
* `dsh-agent.exe`：主控制程序（CLI、Port `1145` 局域网 HTTP 服务器、Win32 设置界面、KoboldCpp 进程管理）
* `dsh-desktop-import.exe`：独立的 Desktop 转 CLI 配置转换器

---

## 步骤 2：建立与设置 `agent.config.json`

先复制模板建立配置文件：

```powershell
Copy-Item .\agent.config.example.json .\agent.config.json
```

或直接双击 `dsh-agent.exe` 打开图形界面进行设置：
1. **Harness 分页**：选择已安装的 DeepSeek Harness 目录、`DeepSeek Harness.exe` 或 `resources\runtime\cli\bin\dsh.cmd`。**Task profile** 建议维持 `local-agent-cli`（可自定义名称，但不可使用 `desktop` 或 `headless` 等保留名称），完成后点击 **Save Harness**。
2. **Kobold 分页** *（若要使用本机模型）*：填入 `Executable`（`koboldcpp.exe`）、`Config (.kcpps)`、`Host`（`127.0.0.1`）与 `Port`（`5001`），可点击 **Start Kobold** 测试启动。
3. **General 分页**：设置默认 `Workspace` 与 `Detail`（建议 `final`），点击 **Save config**。

> **观念厘清**：General 页上标示 **Legacy** 的字段（`Legacy upstream`、`Legacy model`、`Max steps`、`Legacy stream`）以及 `Skills`、`Plugins` 分页，**只在手动将 `"backend"` 改为 `"legacy"` 时才会生效**；在默认 `"backend": "harness"` 模式下，所有工具与模型连接皆由 DeepSeek Harness 统一接管。

---

## 步骤 3：自动将 DeepSeek Desktop 配置转为 CLI 配置

因为 `dsh` CLI 禁止直接以 `desktop` Profile 启动（会报错 `profile "desktop" is managed exclusively by the Electron application`），请使用 `dsh-desktop-import.exe` 自动搜索并转换桌面版配置。

### 先预览转换内容（不写入文件）
```powershell
.\dsh-desktop-import.exe --dry-run
```

### 正式转换并验证
```powershell
# 自动读取 agent.config.json 中的 harness.path 与 harness.profile 进行转换与验证：
.\dsh-desktop-import.exe

# 进阶：导入同时将 CLI 默认模型指定为本机 Kobold，并回写 agent.config.json：
.\dsh-desktop-import.exe --provider kobold --model qwen4-35b-express --effort low --update-config
```

你也可以直接在 `dsh-agent.exe` 界面的 **Harness** 分页点击 **Import Desktop** 按钮一键完成。

---

## 步骤 4：实测本机派发任务

先用一条只读任务测试端到端是否顺畅：

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --detail final --effort low "列出顶层目录文件，并用两句话总结这个项目的用途。"
```

若提示词较长、包含多行换行或特殊引号，建议通过 stdin 传入（不会变成 Shell 指令）：

```powershell
Get-Content .\task.txt -Raw -Encoding UTF8 | .\dsh-agent.exe ask --workspace "C:\path\to\project" --detail json
```

延续同一个工作阶段（须传入上次返回的精确 `session` ID 与相同 workspace）：

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --session session-xxxx "请执行测试脚本并回报通过与否。"
```

---

## 步骤 5：接入任何支持自定义 Skill 的 Agent 客户端

因为 `integrations/caller-skill/` 采用通用 `SKILL.md` ＋零依赖 Python 包装器（`delegate.py`），**理论上所有支持自定义 Skill 或自定义 Shell／HTTP 工具的 Agent 客户端皆可适配**：

* **Codex**：将 `integrations/caller-skill/SKILL.md` 与 `scripts/` 复制到 `%USERPROFILE%\.codex\skills\local-agent\`（或执行 `.\dsh-agent.exe codex-skill --install`）。
* **Antigravity**：将 `integrations/caller-skill/` 放入 `%USERPROFILE%\.gemini\config\plugins\local-agent\`。
* **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**：直接挂载 `integrations/caller-skill/SKILL.md`（或将内容纳入 `CLAUDE.md`、`GEMINI.md`、`.cursor/rules`、`AGENTS.md`），并确保 `delegate.py` 可被调用即可。
* **自研或企业内部代理**：可直接让代理调用 `delegate.py`，或对接 `http://<HOST>:1145/v1/chat/completions`。

*(在本机 CLI 模式下使用时，请将 `dsh-agent.exe` 所在文件夹加入 `PATH`，或设置环境变量 `LOCAL_AGENT_EXE`。)*

---

## 步骤 6：局域网（LAN）部署与跨机远程调用

你可以在一台拥有独立显卡的 Windows 主机部署 `AgentsLocalOutsourcing`，让同一局域网内的 **MacBook、轻薄笔记本、Linux 电脑或多台开发机** 远程委派任务：

### 在 Windows GPU 主机端
1. 查看可用的局域网端点网址：
   ```powershell
   .\dsh-agent.exe lan
   ```
2. 启动带密钥验证的 LAN HTTP 服务器（`0.0.0.0:1145`）：
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   *(为确保内网安全，绑定 `0.0.0.0` 时默认必须提供 `--api-key` 或在 `agent.config.json` 设置 `server.api_key`，除非显式开启 `allow_no_auth_on_lan: true`。同时请确认 Windows 防火墙在“专用网络”允许 TCP `1145` 连入。)*
3. *（可选）* 若需将主机其他内部端口转发给局域网设备，可使用内置的 `.\dsh-agent.exe portmap`。

### 在局域网内的任一远程设备（macOS / Linux / Windows）
1. **通过 `delegate.py` 一键跨机调用**（远程机器不需安装 GPU 或 Harness）：
   ```bash
   python delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_STRONG_SECRET" \
     --file ./huge_dataset.csv \
     --task "统计格式错误的行数、列出前 5 笔错误行号，并输出整理后的 cleaned.csv"
   ```
   亦可直接设置环境变量 `LOCAL_AGENT_URL` 与 `LOCAL_AGENT_API_KEY`。
2. **或直接调用 HTTP 与文件传输 API（单文件上限 64 MiB）**：
   ```powershell
   .\dsh-agent.exe files put .\data.bin data.bin --url http://192.168.1.50:1145
   .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://192.168.1.50:1145
   ```
   ```json
   POST http://192.168.1.50:1145/v1/chat/completions
   Headers: Authorization: Bearer YOUR_STRONG_SECRET   （或 X-API-Key: YOUR_STRONG_SECRET）
   {
     "model": "local-agent",
     "messages": [{"role": "user", "content": "检查刚上传的文件并产出报告"}],
     "files": [".local-agent/uploads/data.bin"],
     "reasoning_effort": "low",
     "stream": false
   }
   ```

---

## 给本地低量化模型派工的实战诀窍

* **把技术路径切细锁死**：明确写出目标文件、`grep` 关键字、允许修改的范围与验收格式；**避免对几千行大文件下“包含但不限于……”这类开放式指令**，否则本地模型会过度探索导致耗时过长甚至超时。
* **单机序列化执行**：本地只有一张显卡／一个模型实例，一次只派发一个委派任务（`:1145` 端也会自动排队序列化）。
* **默认用 `--effort low --detail final`**：只有需要排查失败原因时才调高为 `--detail tools`。
* **主模型必须抽查验收**：确认 JSON 的 `ok`、`error` 与退出码后，抽查本地模型回报的行号、diff 或测试输出，不可直接盲信。

---

## 常见问题排解

* **出现 `profile "desktop" is managed exclusively by the Electron application`**：代表 `harness.profile` 误填了 `desktop`。请执行 `dsh-desktop-import.exe` 生成 `local-agent-cli` 并改用该名称。
* **出现 `LAN bind requires server.api_key`**：代表以 `serve --host 0.0.0.0` 启动但未设置密钥。请加上 `--api-key <SECRET>` 或于 `agent.config.json` 设置 `server.api_key`。
* **任务执行超时**：通常是提示范围过大造成本地模型在大型文件里来回搜索太多次。请缩小指定行数或拆分成具体小步骤后重试一次。
* **Port `5001` 与 `1145` 混淆**：`5001` 是 KoboldCpp 推理端口；`1145` 是 `dsh-agent.exe serve` 对外提供的端口；本机直接跑 `dsh-agent.exe ask` 时**不须**先开 `1145`。
