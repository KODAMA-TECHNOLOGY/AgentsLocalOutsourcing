# Local Harness Bridge

**English** | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md)

> **Unofficial Community Project (GPL-3.0):** This is an independent, open-source bridge for **DeepSeek Harness** and **KoboldCpp**, not an official product of DeepSeek.

A lightweight Windows C++ control plane (`dsh-agent.exe`) and standalone Desktop-to-CLI profile converter (`dsh-desktop-import.exe`)—designed to let cloud coding agents (Antigravity, Codex, Claude Code, or any OpenAI-compatible client) offload bounded, token-heavy subtasks to a local LLM with full local tool execution.

---

## Why This Exists

Cloud frontier models excel at architecture, reasoning, and final review—but letting them read huge log files, grep across thousands of lines, or loop through routine builds/checks consumes massive cloud token quotas.

`local-agent` bridges a cloud agent to your installed **DeepSeek Harness CLI** (`dsh.cmd`) backed by a local model server (such as **KoboldCpp**). The local agent runs its own `read` / `write` / `edit` / `glob` / `grep` / `pwsh` tool loop on your machine and returns **only the concise final answer, session ID, and artifact metadata** back to the cloud model.

```text
Cloud Agent (Antigravity / Codex / LAN Client)
   │  (delegate.py / CLI / HTTP :1145)
   ▼
dsh-agent.exe  (C++ Bridge, Queueing, File Transfer, Win32 GUI, Kobold Supervisor)
   │  (dsh.cmd --profile <headless-profile> --json -)
   ▼
DeepSeek Harness CLI  (Local Tools: read, write, edit, glob, grep, pwsh)
   │  (OpenAI-compatible /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  Configured Provider
```

---

## Key Components

| Binary / File | Purpose |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | Single-file C++20 Win32 app: CLI (`ask`, `serve`, `harness`, `files`, `kobold`, `status`), OpenAI-compatible HTTP server (`:1145`, `/v1/chat/completions`, `/v1/responses`, `/api/files`), Win32 configuration GUI, KoboldCpp process supervisor, and TCP port mapper. |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | Extra standalone single-file C++20 converter: automatically searches your configured DeepSeek Harness directory & `$DSH_HOME` for the Electron **DeepSeek Desktop** profile, strips UI-only bundles/entries, normalizes OpenAI provider URLs, keeps credentials & non-UI bundles, initializes an official `headless` CLI profile, and validates it with `dsh --dump-config`. |
| **`integrations/caller-skill/`** | Portable Skill & Python wrapper (`delegate.py`) for Antigravity and Codex to keep raw Harness logs out of cloud context. |
| **`build.ps1`** | Zero-dependency MinGW-w64 static build script producing both standalone `.exe` binaries. |

---

## Quick Start

Need full step-by-step walkthroughs? See the Quick-Start Guides:
* **English**: [docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **繁體中文**: [docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)
* **日本語**: [docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)

### 1. Prerequisites
* **Windows 10/11 (x64)**
* **DeepSeek Harness** installed (e.g. `DeepSeek Harness.exe` + `resources\runtime\cli\bin\dsh.cmd`)
* **MinGW-w64 (`g++.exe`)** to compile from source (e.g. `winget install BrechtSanders.WinLibs.POSIX.UCRT`)
* *(Optional)* **KoboldCpp** (`koboldcpp.exe` + `.kcpps`) for local inference, and **Python 3.10+** for wrapper scripts and tests

### 2. Download Prebuilt Binaries (Recommended) or Build from Source

* **Download prebuilt Windows x64 binaries** directly from [**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/local-harness-bridge/releases/latest) (`dsh-agent.exe`, `dsh-desktop-import.exe`, or the all-in-one `.zip` bundle with `SHA256SUMS.txt`).
* **Or compile both single-file executables yourself**:
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```
This compiles:
* `dsh-agent.exe`
* `dsh-desktop-import.exe`

*(You can also pass `-Target agent` or `-Target import`.)*

### 3. Configure & Import Your DeepSeek Desktop Profile
1. Copy `agent.config.example.json` to `agent.config.json` (or launch `.\dsh-agent.exe` GUI and set your Harness path under the **Harness** tab).
2. Run the standalone Desktop-to-CLI converter:
   ```powershell
   # Preview what will be discovered and converted without modifying anything:
   .\dsh-desktop-import.exe --dry-run

   # Convert and import into your CLI profile (defaults to harness.profile or local-agent-cli):
   .\dsh-desktop-import.exe
   ```
   Or click **Import Desktop** directly inside `dsh-agent.exe` → **Harness** tab.

### 4. Run Your First Local Task
```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final "Summarize the top-level directory structure."
```

---

## Usage Overview

### CLI Commands (`dsh-agent.exe`)
```powershell
# Ask a question / delegate a task (no :1145 server required)
dsh-agent.exe ask --workspace <DIR> --detail final --effort low "Inspect README and report key scripts"

# Long prompts via stdin (safe for quotes, newlines, and Unicode)
Get-Content task.txt -Raw | dsh-agent.exe ask --workspace <DIR> --detail json

# Resume a previous Harness session
dsh-agent.exe ask --workspace <DIR> --session <SESSION_ID> "Now run the unit tests"

# Start the OpenAI-compatible HTTP & file transfer server on port 1145
dsh-agent.exe serve --host 127.0.0.1 --port 1145

# Pass commands directly to the installed DeepSeek Harness CLI
dsh-agent.exe harness -- --profile local-agent-cli --help
```

### Desktop-to-CLI Importer (`dsh-desktop-import.exe`)
```powershell
dsh-desktop-import.exe [--harness PATH] [--profile NAME] [--dsh-home PATH] [--desktop-dir PATH]
                       [--provider NAME] [--model ID] [--effort LEVEL]
                       [--dry-run] [--json] [--update-config] [--no-v1-normalize]
```
* Searches `--desktop-dir`, `--dsh-home`, `%DSH_HOME%`, portable `.dsh` / `profiles/desktop` inside/beside the configured Harness directory, and `%USERPROFILE%\.dsh\profiles\desktop`.
* Leaves the original Electron Desktop profile untouched and backs up any overwritten target profile under `profiles/.backups/`.
* Strips `ui-*` / `dsh-client-ui-*` / `dsh-web-app` layers, keeps `agent-default-model`, `permission`, `llm-pi-ai`, non-UI bundles/dependencies, and re-enables `credentials`, `authorization`, and `deepseek-account` for CLI use.

### HTTP API (Port `1145`)
* `POST /v1/chat/completions` (plus `/v1/completions`, `/v1/responses`)
* `PUT /api/files?name=input.bin` & `GET /api/files?path=...` (up to 64 MiB per file)
* `GET /api/instructions`

For detailed low-level Harness bridge notes, see [README-harness.txt](README-harness.txt).

---

## Testing

All tests run against isolated temporary directories and local stubs (no real GPU/model calls required):
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

---

## Repository Structure

```text
.
├── dsh_agent.cpp                 # Main control plane (CLI, HTTP server, GUI, Kobold supervisor)
├── dsh_desktop_import.cpp        # Standalone Desktop-to-CLI config converter
├── build.ps1                     # Static MinGW-w64 build script
├── agent.config.example.json     # Sanitized configuration template
├── disable-smartscreen.ps1       # Optional Windows SmartScreen helper
├── README.md / README.zh-TW.md / README.ja.md
├── README-harness.txt            # Detailed Harness bridge technical reference
├── docs/
│   ├── QUICKSTART.en.md
│   ├── QUICKSTART.zh-TW.md
│   └── QUICKSTART.ja.md
├── integrations/
│   └── caller-skill/             # Portable Skill + delegate.py wrapper for Antigravity / Codex
├── skills/ & plugins/            # Sample legacy local-agent skills/plugins
├── tests/                        # Automated integration & regression tests
└── LICENSE                       # GNU GPL v3.0
```

---

## License

This project is licensed under the **GNU General Public License v3.0** — see [LICENSE](LICENSE) for details.
