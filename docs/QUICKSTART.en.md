# AgentsLocalOutsourcing — Quick Start & User Guide (English)

[README](../README.md) | **English** | [简体中文](QUICKSTART.zh-CN.md) | [繁體中文](QUICKSTART.zh-TW.md) | [日本語](QUICKSTART.ja.md)

> [!TIP]
> **For Humans — Quick Start (Before Everything Else):**
> Open your AI Agent (Codex, Antigravity, Claude Code, Cursor, etc.) and tell it:
>
> `"Install and deploy your outsourcing worker skill from https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing"`

This guide walks you through building or downloading **AgentsLocalOutsourcing** (`dsh-agent.exe` + `dsh-desktop-import.exe`), converting your DeepSeek Desktop configuration into a headless CLI profile, deploying across your LAN, and connecting any Skill-capable cloud AI client to cut cloud token usage by up to 95%.

---

## Step 0: Click Star on the GitHub Page ⭐

Before spinning up your local GPU workers, scroll up to the top-right corner of the [**AgentsLocalOutsourcing GitHub page**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) and click **⭐ Star**:
* Costs **0 cloud tokens** and **0 VRAM**
* Keeps the repo bookmarked for new releases (`dsh-agent.exe` & `dsh-desktop-import.exe` updates)
* Officially unlocks maximum good vibes before putting your local LLM to work!

---

## Step 1: Download Prebuilt Binaries or Build from Source

* **Option A (Fastest):** Download `AgentsLocalOutsourcing-v1.0.0-win-x64.zip` (or individual `.exe` files) from [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) and extract into a folder (e.g. `E:\Tools\AgentsLocalOutsourcing`).
* **Option B (Build yourself):** Make sure MinGW-w64 (`g++.exe`) is installed (`winget install BrechtSanders.WinLibs.POSIX.UCRT`), then run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

You will have two standalone binaries with zero external runtime DLLs:
* `dsh-agent.exe` — main CLI, OpenAI-compatible LAN HTTP server (`:1145`), Win32 GUI, and KoboldCpp supervisor
* `dsh-desktop-import.exe` — standalone DeepSeek Desktop → DeepSeek Harness CLI profile converter

---

## Step 2: Create `agent.config.json`

Copy the sanitized template:

```powershell
Copy-Item .\agent.config.example.json .\agent.config.json
```

Or double-click `dsh-agent.exe` (with no arguments) to open the configuration GUI:
1. **Harness tab**: Browse to your DeepSeek Harness installation folder, `DeepSeek Harness.exe`, or `resources\runtime\cli\bin\dsh.cmd`. Keep **Task profile** as `local-agent-cli` (or choose another custom name—never `desktop` or `headless`). Click **Save Harness**.
2. **Kobold tab** *(if running a local model)*: Set `Executable` (`koboldcpp.exe`), `Config (.kcpps)`, `Host` (`127.0.0.1`), and `Port` (`5001`), then click **Start Kobold**.
3. **General tab**: Set your default `Workspace` and `Detail` (`final` recommended). Click **Save config**.

> **Note:** Settings labeled **Legacy** (`Legacy upstream`, `Legacy model`, `Max steps`, `Legacy stream`) plus the `Skills` and `Plugins` GUI tabs apply **only** when `"backend": "legacy"` is manually set in `agent.config.json`. Under the default `"backend": "harness"`, DeepSeek Harness controls the tools, providers, and plugins.

---

## Step 3: Auto-Convert DeepSeek Desktop Config to CLI Profile

DeepSeek Harness refuses to boot the `desktop` profile from the CLI (`error: profile "desktop" is managed exclusively by the Electron application`). Use `dsh-desktop-import.exe` to automatically discover your Desktop config and convert it into a headless CLI profile.

### Preview First (`--dry-run`)
```powershell
.\dsh-desktop-import.exe --dry-run
```

### Convert and Validate
```powershell
# Uses harness.path & harness.profile from agent.config.json automatically:
.\dsh-desktop-import.exe

# Optional: switch the default CLI model to your local Kobold provider during import:
.\dsh-desktop-import.exe --provider kobold --model qwen4-35b-express --effort low --update-config
```

You can also click **Import Desktop** directly inside `dsh-agent.exe` → **Harness** tab.

---

## Step 4: Verify Local Delegation Directly

Run a quick read-only test:

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --detail final --effort low "List the top-level files and summarize what this repo builds."
```

For multi-line prompts or prompts containing quotes/Unicode, pipe via stdin:

```powershell
Get-Content .\task.txt -Raw -Encoding UTF8 | .\dsh-agent.exe ask --workspace "C:\path\to\project" --detail json
```

To continue a prior session (using the exact `session` ID returned by Harness):

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --session session-xxxx "Run the test script and report pass/fail."
```

---

## Step 5: Connect ANY Skill-Capable Agent Client

Because `integrations/caller-skill/` is built on standard `SKILL.md` + zero-dependency Python (`delegate.py`), **in theory it works with any agent client that supports custom Skills or custom shell/HTTP tools**:

* **Codex**: Copy `integrations/caller-skill/SKILL.md` + `scripts/` to `%USERPROFILE%\.codex\skills\local-agent\` (or run `.\dsh-agent.exe codex-skill --install`).
* **Antigravity**: Copy `integrations/caller-skill/` to `%USERPROFILE%\.gemini\config\plugins\local-agent\`.
* **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**: Load `integrations/caller-skill/SKILL.md` as a custom Skill or paste it into your project rules (`CLAUDE.md`, `GEMINI.md`, `.cursor/rules`, `AGENTS.md`), making sure `delegate.py` is reachable.
* **Custom Agents**: Either shell out to `delegate.py` or call `http://<HOST>:1145/v1/chat/completions` directly.

*(For local CLI mode, add `dsh-agent.exe`'s folder to `PATH` or set `LOCAL_AGENT_EXE`.)*

---

## Step 6: LAN Deployment & Remote Multi-Machine Calling

Run `AgentsLocalOutsourcing` on one GPU workstation and call it from MacBooks, laptops, Linux machines, or CI nodes across your local network:

### On the Windows GPU Host
1. List your LAN IPv4 addresses:
   ```powershell
   .\dsh-agent.exe lan
   ```
2. Start the authenticated HTTP server on all interfaces (`0.0.0.0:1145`):
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   *(Binding to `0.0.0.0` requires `--api-key` or `server.api_key` unless `allow_no_auth_on_lan: true` is set in `agent.config.json`. Ensure Windows Firewall permits inbound TCP port `1145` on your Private/LAN profile.)*
3. *(Optional)* Forward additional internal TCP services across the LAN using `.\dsh-agent.exe portmap`.

### On Any Remote LAN Client (macOS / Linux / Windows)
1. **Call via the Skill wrapper (`delegate.py`)**—no local GPU or Harness needed:
   ```bash
   python delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_STRONG_SECRET" \
     --file ./huge_dataset.csv \
     --task "Count malformed rows, list top 5 errors with line numbers, and write cleaned.csv"
   ```
   Or set environment variables `LOCAL_AGENT_URL` and `LOCAL_AGENT_API_KEY`.
2. **Or call the HTTP / File Transfer API directly (up to 64 MiB per file)**:
   ```powershell
   .\dsh-agent.exe files put .\data.bin data.bin --url http://192.168.1.50:1145
   .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://192.168.1.50:1145
   ```
   ```json
   POST http://192.168.1.50:1145/v1/chat/completions
   Headers: Authorization: Bearer YOUR_STRONG_SECRET   (or X-API-Key: YOUR_STRONG_SECRET)
   {
     "model": "local-agent",
     "messages": [{"role": "user", "content": "Inspect the uploaded file"}],
     "files": [".local-agent/uploads/data.bin"],
     "reasoning_effort": "low",
     "stream": false
   }
   ```

---

## Best Practices for Quantized Local Models

* **Keep tasks narrow and explicit**: Specify exact target files, `grep` patterns, allowed edits, and acceptance checks. Avoid open-ended instructions like `"including but not limited to..."` on large files—narrow instructions finish fast and stay well under timeout.
* **Serialize calls**: One local GPU runs one model instance; dispatch one delegated task at a time (incoming `:1145` requests are queued automatically).
* **Default to `--effort low --detail final`**: Increase to `--detail tools` only when diagnosing a failure.
* **Verify before trusting**: Check `ok`, `error`, exit status, and spot-check reported line numbers, diffs, or test outputs on the cloud agent side.

---

## Troubleshooting

* **`profile "desktop" is managed exclusively by the Electron application`**: You passed `desktop` as `harness.profile`. Run `dsh-desktop-import.exe` to generate `local-agent-cli` and use that profile instead.
* **`LAN bind requires server.api_key`**: You started `serve --host 0.0.0.0` without an API key. Pass `--api-key <SECRET>` or configure `server.api_key` in `agent.config.json`.
* **Task timed out**: The prompt was likely too broad for a large file. Narrow the search pattern, line range, or file list and retry once.
* **Port `5001` vs `1145`**: Port `5001` belongs to KoboldCpp; port `1145` belongs to `dsh-agent.exe serve`. Note that local `dsh-agent.exe ask` works directly without running `serve`.
