# AgentsLocalOutsourcing

**English** | [简体中文](README.zh-CN.md) | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform: Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg)](#)
[![Release](https://img.shields.io/github/v/release/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing)](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest)

> [!TIP]
> **For Humans — Quick Start (Before Everything Else):**
> Open your AI Agent (Codex, Antigravity, Claude Code, Cursor, etc.) and tell it:
>
> `"Install and deploy your outsourcing worker skill from https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing"`

**Stop burning expensive cloud frontier tokens on grunt work.**
**AgentsLocalOutsourcing** turns your local GPU & local LLM into an autonomous subcontracting worker pool for cloud coding agents—combining a lightweight C++20 control plane (`dsh-agent.exe`), an OpenAI-compatible LAN server (`:1145`), and a standalone DeepSeek Desktop-to-CLI profile converter (`dsh-desktop-import.exe`).

> **Headline Benchmark — Up to 95% Cloud Token Savings**
> Depending on the primary cloud model, **up to 95% of cloud tokens can be saved on the same task with the same final quality** — *measured using **Codex + GPT-6.2 ASTRA** on ultra-long database organization and cleaning workloads.*

> **Unofficial Community Project (GNU GPL v3.0):** An independent third-party orchestration bridge for **DeepSeek Harness** and **KoboldCpp**, unaffiliated with DeepSeek.

---

## Why AgentsLocalOutsourcing?

| Task Type | Without AgentsLocalOutsourcing | With AgentsLocalOutsourcing |
| :--- | :--- | :--- |
| **Ultra-long database / log cleaning** | Cloud model reads megabytes of raw records, retries filters, and burns tens of thousands of tokens | Local agent runs the multi-step `read` / `grep` / `pwsh` loop locally and returns only a concise summary + deliverable files |
| **Codebase scouting & extraction** | Cloud context fills up with full source files | Local worker pinpoints exact paths, line ranges, and symbols; cloud model only spot-checks |
| **Architecture & final review** | Crowded out by noisy tool logs | Cloud frontier model keeps clean context strictly for planning, trade-offs, and final verification |

```text
Any Skill-Capable Cloud Agent (Codex / Antigravity / Claude Code / Cursor / Cline / Custom)
   │  Local CLI (`delegate.py` / `dsh-agent ask`)  OR  LAN HTTP (`http://<LAN_IP>:1145/v1`)
   ▼
dsh-agent.exe  (C++20 Control Plane, Serialized Queue, File Transfer, Win32 GUI, Kobold Supervisor)
   │  (`dsh.cmd --profile <headless-profile> --json -`)
   ▼
DeepSeek Harness CLI  (Autonomous Local Tools: read, write, edit, glob, grep, pwsh)
   │  (OpenAI-compatible /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  Any Configured Local or Remote Provider
```

---

## Universal Agent Compatibility (Any Client with Custom Skills)

**In theory, AgentsLocalOutsourcing works with EVERY AI Agent client that supports custom Skills** (or custom instructions + Shell/HTTP tools)—no vendor lock-in:

* **Built on standard `SKILL.md` + zero-dependency Python/CLI/HTTP**:
  * **Codex**: Drop `integrations/caller-skill/` into `~/.codex/skills/local-agent/` (or run `dsh-agent.exe codex-skill --install`).
  * **Antigravity**: Drop `integrations/caller-skill/` into `~/.gemini/config/plugins/local-agent/`.
  * **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**: Load `integrations/caller-skill/SKILL.md` (or merge it into `CLAUDE.md`, `GEMINI.md`, `.cursor/rules`, or `AGENTS.md`) and invoke `delegate.py` or `dsh-agent.exe ask`.
  * **Any Custom or Enterprise Agent**: Simply attach the OpenAI-compatible HTTP endpoint (`http://<HOST>:1145/v1`) or let your agent shell out to `delegate.py`.

---

## LAN Deployment & Multi-Machine Remote Calling

Have one desktop or workstation with a strong GPU, while your team or you code from a **MacBook, thin laptop, Linux box, or CI container**? Deploy once on the Windows GPU host and share it across your entire LAN:

1. **Discover your LAN URLs on the GPU host**:
   ```powershell
   .\dsh-agent.exe lan
   ```
2. **Start the authenticated LAN server** (`0.0.0.0:1145`):
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   * **Built-in LAN Safety Guard**: `dsh-agent.exe` refuses to bind to `0.0.0.0` or any non-loopback LAN address without `server.api_key` (unless `allow_no_auth_on_lan: true` is explicitly configured). Requests authenticate via `Authorization: Bearer <KEY>` or `X-API-Key: <KEY>`.
   * **Serialized Execution**: Incoming LAN tasks are automatically queued so concurrent callers never fight over a single local GPU.
   * **Cross-Machine File Transfer (up to 64 MiB/file)**: Remote clients on macOS/Linux/Windows don't need local GPUs or Harness installed—`delegate.py --url http://<LAN_IP>:1145 --api-key YOUR_STRONG_SECRET` (or `dsh-agent.exe files put/get`) automatically uploads input files via `PUT /api/files`, runs the task on the host workspace, and returns downloadable artifact metadata.
   * **TCP Port Mapper**: Need to expose another local service safely on the LAN? `dsh-agent.exe portmap` includes a built-in full-duplex TCP port mapper.

---

## Key Components

| Component | Purpose |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | Single-file C++20 Win32 control plane: CLI (`ask`, `serve`, `harness`, `files`, `kobold`, `portmap`, `lan`, `status`), OpenAI-compatible HTTP + SSE server (`:1145`), Win32 configuration GUI (including **Import Desktop**), and KoboldCpp process supervisor. |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | Standalone single-file C++20 converter: automatically searches your configured DeepSeek Harness directory & `$DSH_HOME` for the Electron **DeepSeek Desktop** profile, backs up existing targets, initializes an official `headless` CLI profile, strips UI-only layers, normalizes OpenAI provider `/v1` URLs, preserves credentials & non-UI plugins, and validates with `dsh --dump-config`. |
| **`integrations/caller-skill/`** | Universal `SKILL.md` + `plugin.json` + dual-mode `delegate.py` (supports both local CLI and remote LAN `:1145` HTTP, keeping raw Harness logs out of cloud context). |
| **`build.ps1`** | Zero-dependency MinGW-w64 static build script compiling both standalone `.exe` files. |

---

## Quick Start

Full step-by-step tutorials in four languages:
* **English**: [docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **简体中文**: [docs/QUICKSTART.zh-CN.md](docs/QUICKSTART.zh-CN.md)
* **繁體中文**: [docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)
* **日本語**: [docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)

### 0. Click Star on GitHub (Crucial Step ⭐)
* Head to the top-right corner of the [**AgentsLocalOutsourcing GitHub page**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) and click **⭐ Star**—legend has it this gives your local GPU a morale buff and keeps you from losing the repo!

### 1. Prerequisites
* **Windows 10/11 (x64)** on the GPU host *(remote LAN callers can be Windows, macOS, or Linux)*
* **DeepSeek Harness** installed (`DeepSeek Harness.exe` + `resources\runtime\cli\bin\dsh.cmd`)
* **MinGW-w64 (`g++.exe`)** if building from source (`winget install BrechtSanders.WinLibs.POSIX.UCRT`)
* *(Optional)* **KoboldCpp** (`koboldcpp.exe` + `.kcpps`) for local inference, and **Python 3.10+** for `delegate.py` & tests

### 2. Download Prebuilt Binaries (Recommended) or Build from Source
* **Download Windows x64 binaries** from [**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) (`AgentsLocalOutsourcing` bundle `.zip`, `dsh-agent.exe`, `dsh-desktop-import.exe`, and `SHA256SUMS.txt`).
* **Or build both single-file executables yourself**:
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
  ```

### 3. Auto-Convert DeepSeek Desktop Config → CLI Profile
1. Copy `agent.config.example.json` to `agent.config.json` (or open `.\dsh-agent.exe` GUI → **Harness** tab to set your Harness path).
2. Run the standalone converter:
   ```powershell
   .\dsh-desktop-import.exe --dry-run   # Preview discovery & conversion safely
   .\dsh-desktop-import.exe             # Convert, install non-UI deps, and validate
   ```
   *(Or click **Import Desktop** directly inside `dsh-agent.exe` → **Harness** tab.)*

### 4. Delegate Your First Task (Local or LAN)
```powershell
# Local CLI mode
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final --effort low "Summarize the directory layout."

# Universal Skill wrapper over LAN (from any OS)
python .\integrations\caller-skill\scripts\delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_KEY" --task "Clean and summarize errors in the attached log" --file .\app.log
```

---

## Testing

All tests run in isolated temporary directories with local stubs (zero GPU or user-config side effects):
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

For low-level Harness bridge notes, see [README-harness.txt](README-harness.txt).

---

## License

Licensed under the **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE).
