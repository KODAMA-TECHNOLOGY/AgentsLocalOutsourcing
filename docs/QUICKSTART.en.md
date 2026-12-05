# Local Harness Bridge — Quick Start & User Guide (English)

[README](../README.md) | **English** | [繁體中文](QUICKSTART.zh-TW.md) | [日本語](QUICKSTART.ja.md)

This guide walks you through building **Local Harness Bridge** (`dsh-agent.exe` + `dsh-desktop-import.exe`), automatically converting your DeepSeek Desktop configuration into a headless CLI profile, wiring up KoboldCpp, and connecting cloud coding agents (Antigravity / Codex) to offload routine tasks.

---

## Step 1: Download Prebuilt Binaries or Build from Source

* **Option A (Fastest):** Download `local-harness-bridge-v1.0.0-win-x64.zip` (or individual `.exe` files) from [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/local-harness-bridge/releases/latest) and extract into a folder (e.g. `E:\Tools\local-harness-bridge`).
* **Option B (Build yourself):** Make sure MinGW-w64 (`g++.exe`) is installed (`winget install BrechtSanders.WinLibs.POSIX.UCRT`), then run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

You will have two standalone binaries with zero external runtime DLLs:
* `dsh-agent.exe` — main CLI, OpenAI-compatible HTTP server (`:1145`), Win32 GUI, and KoboldCpp supervisor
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

### What `dsh-desktop-import.exe` Does
1. Searches for your Desktop profile (`profiles/desktop/cordis.patch.yml` & `package.json`) across `--desktop-dir`, `--dsh-home`, `%DSH_HOME%`, portable `.dsh` / `dsh-home` / `data/.dsh` directories inside or beside your configured DeepSeek Harness folder, and `%USERPROFILE%\.dsh\profiles\desktop`.
2. Backs up any existing target profile to `profiles/.backups/<profile>-<timestamp>/` without touching the original `desktop` profile.
3. Initializes the target profile from the official `headless` template (`dsh <profile> --from-default-profile headless --help`).
4. Strips UI-only bundles (`@deepseek-ai/dsh-web-app`, etc.) and UI entries (`ui-*`, `@deepseek-ai/dsh-client-ui-*`) while keeping `agent-default-model`, `permission`, `llm-pi-ai`, non-UI bundles, and plugin `dependencies` (running `dsh plugin --profile <profile> install` when needed).
5. Normalizes bare `http(s)://host:port` `openai-completions` `baseURL` entries to end in `/v1` (disable with `--no-v1-normalize`) and re-enables `credentials`, `authorization`, and `deepseek-account` for CLI execution.
6. Validates the final composed config using `dsh --profile <profile> --dump-config`.

---

## Step 4: Verify CLI Delegation Directly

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

## Step 5: Connect Cloud Agents (Antigravity & Codex)

Use the portable caller skill inside `integrations/caller-skill/` so your cloud agent invokes `delegate.py` instead of leaking raw Harness event streams into cloud context.

### For Antigravity
1. Copy `integrations/caller-skill/` into `%USERPROFILE%\.gemini\config\plugins\local-agent\`:
   ```text
   %USERPROFILE%\.gemini\config\plugins\local-agent\
   ├── plugin.json
   └── skills\local-agent\
       ├── SKILL.md
       └── scripts\delegate.py
   ```
2. Add the folder containing `dsh-agent.exe` to your Windows `PATH` (or set the `LOCAL_AGENT_EXE` environment variable to the full path of `dsh-agent.exe`).

### For Codex
Copy `integrations/caller-skill/SKILL.md` and `integrations/caller-skill/scripts/` into `%USERPROFILE%\.codex\skills\local-agent\` (or run `.\dsh-agent.exe codex-skill --install` for the built-in template).

---

## Best Practices for Quantized Local Models

* **Keep tasks narrow and explicit**: Specify exact target files, `grep` patterns, allowed edits, and acceptance checks. Avoid open-ended instructions like `"including but not limited to..."` on large files—narrow instructions finish fast and stay well under timeout.
* **Serialize calls**: One local GPU runs one model instance; dispatch one delegated task at a time.
* **Default to `--effort low --detail final`**: Increase to `--detail tools` only when diagnosing a failure.
* **Verify before trusting**: Check `ok`, `error`, exit status, and spot-check reported line numbers, diffs, or test outputs on the cloud agent side.

---

## LAN / HTTP API Quick Reference (Port `1145`)

Start the server (`dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_SECRET`):
* **Upload an input file (max 64 MiB):**
  ```powershell
  .\dsh-agent.exe files put .\data.bin data.bin --url http://127.0.0.1:1145
  ```
* **Run a task over HTTP:**
  ```json
  POST http://127.0.0.1:1145/v1/chat/completions
  {
    "messages": [{"role": "user", "content": "Inspect the uploaded file"}],
    "files": [".local-agent/uploads/data.bin"],
    "reasoning_effort": "low",
    "stream": false
  }
  ```
* **Download a generated deliverable:**
  ```powershell
  .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://127.0.0.1:1145
  ```

---

## Troubleshooting

* **`profile "desktop" is managed exclusively by the Electron application`**: You passed `desktop` as `harness.profile`. Run `dsh-desktop-import.exe` to generate `local-agent-cli` and use that profile instead.
* **Task timed out**: The prompt was likely too broad for a large file. Narrow the search pattern, line range, or file list and retry once.
* **Port `5001` vs `1145`**: Port `5001` belongs to KoboldCpp; port `1145` belongs to `dsh-agent.exe serve`. Note that `dsh-agent.exe ask` works directly without running `serve`.
