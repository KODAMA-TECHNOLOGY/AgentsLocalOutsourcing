---
name: local-agent
description: >-
  Proactively delegate simple, routine, non-core, repetitive, or token-heavy subtasks
  to the local AI in DeepSeek Harness via dsh-agent.exe. Use during coding, large file
  inspection, log extraction, summarization, boilerplate formatting, targeted small edits,
  and routine checks whenever a bounded local task can save cloud-model tokens.
---

# Local Agent Offload

Delegate bounded, routine, or token-heavy subtasks to your local DeepSeek Harness agent (`dsh-agent.exe`) to save cloud-model tokens and context. Skip delegation only when a single small read/edit is faster directly or when the user explicitly prohibits delegation.

## Division of Labor

* **Delegate locally**: directory/codebase scouting, targeted search and summarization of large files (ask for exact paths, line numbers, and short evidence), log triage, boilerplate/formatting, tightly scoped edits, and running predefined checks/tests.
* **Keep on cloud model**: architecture, ambiguous planning, cross-module debugging, security/permission decisions, conflict resolution, and final verification.
* **Prompting tip for quantized local models**: Be explicit and concrete—specify the exact goal, target file paths, search patterns, allowed modifications, and acceptance criteria. Avoid open-ended `"including but not limited to"` scopes.

## Running the Wrapper Script

Use the bundled wrapper so raw Harness logs and reasoning tokens stay out of the cloud context:

```powershell
python "<SKILL_DIR>/scripts/delegate.py" --workspace "<WORKSPACE_PATH>" --task-file "<TASK_FILE_PATH>"
```

* Set `LOCAL_AGENT_EXE` (or pass `--exe`) if `dsh-agent.exe` is not on `PATH`.
* Pass `--workspace` explicitly to avoid falling back to the global default workspace.
* Useful options: `--effort low|medium|high|inherit` (default `low`), `--detail final|tools|code` (default `final`), `--session ID`, `--file PATH`, `--output-file PATH`, `--profile NAME`.
* **Serialize tasks**: Run one local delegation at a time so requests do not contend for the local GPU/model.

## Verification

* Always check `ok`, `error`, `session`, `files`, and exit status.
* Spot-check reported line numbers, symbols, diffs, or test outputs before presenting results to the user.
* On failure or timeout, retry at most once with a narrower, more concrete prompt; otherwise handle directly or report the limitation.
