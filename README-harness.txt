Local Agent / installed DeepSeek Harness bridge

Main flow
  Codex skill -> CMD or 1145 HTTP -> this C++ application -> installed dsh CLI
  -> Harness profile -> Kobold 5001. The application does not listen on 5001.
  Each task boots the selected Harness headless-capable profile and exits after
  completion. It uses the installed Harness tools/providers/plugins, not the old
  C++ model/tool loop. backend=legacy explicitly selects the previous loop.

Configuration
  Open dsh-agent.exe (GUI), then Harness. Select dsh.cmd, dsh.exe, the installed
  DeepSeek Harness.exe, or its installation folder. Choose a headless-capable
  profile, launcher arguments, and a reasoning effort (inherit keeps Harness's
  setting). Save Harness. Configure Kobold on the existing Kobold tab.
  For this machine, local-agent-cli was created from the official headless
  template and the desktop user layer. UI-only rows are omitted. Kobold is the
  selected provider; the existing credential store and non-UI bundles are kept.
  The desktop profile is unchanged. Extra profiles can be selected per request.

Task CLI (the ask command directly runs the bridge, without requiring 1145)
  dsh-agent ask --detail final "Summarize the workspace"
  type task.txt | dsh-agent ask --detail json --effort low
  dsh-agent ask --session session-... "Continue the previous task"
  dsh-agent ask --files-json "[\"input.txt\"]" "Read the attached file"
  dsh-agent ask --outputs-json "[\"existing-result.txt\"]" "Update this file"
  --profile NAME overrides the task profile.
  --harness-args ARGS adds headless app arguments, e.g. permission policy.
  harness.args contains launcher arguments, e.g. --patch overlay.yml.
  Paths are interpreted on the agent machine, relative to its workspace.
  Resume requires the exact session ID returned by Harness, the same workspace,
  and a compatible profile. An unknown session fails rather than starting fresh.

Full installed CLI (interactive console, inherited stdin/stdout)
  dsh-agent harness -- --help
  dsh-agent harness -- --profile headless --help
  dsh-agent harness -- web
  dsh-agent harness -- plugin --profile local-agent-cli <pnpm arguments>
  Standard arguments are passed individually. Generated arguments reject CMD
  control/expansion characters. Task text itself is UTF-8 stdin and may contain
  quotes, newlines, Unicode and shell characters without becoming shell code.

HTTP tasks (default 1145)
  POST /v1/chat/completions
  {"messages":[{"role":"user","content":"Read the input and produce a report"}],
   "files":[".local-agent/uploads/<uploaded-name>"],
   "output_files":["existing-result.txt"],"reasoning_effort":"low",
   "harness":{"profile":"local-agent-cli","args":""},"stream":false}
  Existing /v1/completions and /v1/responses remain available.
  Session: X-Agent-Session or session_id/conversation_id/user.
  Output detail: X-Agent-Detail or detail.
  LAN requires the configured API key, via Bearer or X-API-Key.

File transfer (same 1145 port; 64 MiB maximum per file)
  PUT /api/files?name=report.bin with raw file bytes. Returns path/download_url.
  GET the returned download_url to retrieve exact bytes.
  dsh-agent files put <local-path> <remote-name> [--url http://HOST:1145]
  dsh-agent files get <remote-path> <local-destination> [--url http://HOST:1145]
  The configured server.api_key is used by these CLI commands.
  Input references go in files/--files-json. Harness is instructed to open the
  files with its own tools, including image tools for vision-capable routes.
  Inline Chat Completions image/file blocks are explicitly rejected; upload the
  bytes and pass their paths instead of silently losing their content.
  Deliverables are requested in workspace/.local-agent/outputs/<task-id>/.
  Files there plus explicit output_files/--outputs-json are returned as metadata.
  Files modified elsewhere require explicit output_files to be downloadable in
  the result manifest. File tools are constrained to workspace by default.
  Normal filesystem permissions still apply; this is not a sandbox for shell.

Output and errors
  final/thinking/tools/code/all/json retain the existing verbosity scheme.
  --stream emits thinking/tool progress while the process runs. HTTP SSE keeps
  agent-session, agent-files and agent-error comments. Final text is sent after
  completion, preserving the existing behavior.
  File metadata is always in HTTP agent.files / CLI JSON files, and stderr for
  plain CLI output. HTTP task errors are also in agent.error; callers must check
  it. CLI task failure/timeout returns nonzero. Each run checks process exit and
  final.reason.kind=completed. Old profiles without --json are reported clearly.
  Task timeout uses upstream.request_timeout_ms. Ctrl+C terminates the process
  tree. Local tasks are serialized so one model is not driven concurrently.

Prompts and reasoning
  Prompts tab / config / prompt commands retain the old fields and add
  caller_instructions, harness.prompt_prefix and harness.prompt_suffix.
  `instructions` and GET /api/instructions expose caller-facing tool guidance.
  Existing codex_skill remains editable/exportable, but no new Skill is installed.
  Caller guidance is not injected into Harness tasks. Internal task prompt order:
  Harness prefix, Kobold prefix, system/Kobold override, system append, caller
  system instructions, task and file paths, deliverable directory, Kobold suffix,
  Harness suffix. Harness itself retains its system prompt and tools.
  Effort priority: request -> application setting -> Harness (inherit).
  Effort uses a per-task --patch that preserves the full installed model-selection
  config and changes reasoningEffort. It never edits persistent Harness settings.
  Provider/model must support the effort ID; unsupported levels remain errors.
  Output detail and model reasoning effort are independent.

Build and checks
  powershell.exe -NoProfile -ExecutionPolicy Bypass -File build.ps1
  python tests/harness_bridge.py
  python tests/performance_regression.py
  Original source and configuration backups: *.pre-harness.*.bak

Legacy settings
  The original C++ Skills/Plugins pages and upstream/model/max-steps settings
  apply to backend=legacy. Installed Harness settings and plugins are managed
  through its selected profile and the full CLI passthrough.
