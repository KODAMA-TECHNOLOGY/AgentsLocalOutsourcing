---
name: local-agent
description: >-
  AgentsLocalOutsourcing skill: proactively delegate simple, routine, non-core,
  repetitive, or token-heavy subtasks (large database cleaning, log triage, file
  scouting, formatting, targeted edits, routine checks) to a local or LAN DeepSeek
  Harness agent via dsh-agent.exe or :1145 HTTP API to save up to 95% cloud tokens.
---

# AgentsLocalOutsourcing — Local & LAN Subtask Delegation

Delegate bounded, routine, or token-heavy subtasks to your local (or LAN-hosted) DeepSeek Harness worker (`dsh-agent.exe` / `:1145` HTTP) to save cloud tokens and context. Skip delegation only when a single tiny read/edit is faster directly or when the user explicitly prohibits delegation.

## Division of Labor

* **Delegate locally / over LAN**: ultra-long database organization and cleaning, large file scouting and targeted extraction (require exact paths, line numbers, and short evidence), log triage, boilerplate/formatting, tightly scoped edits, and running predefined checks/tests.
* **Keep on cloud model**: architecture, ambiguous planning, cross-module debugging, security/permission decisions, conflict resolution, and final verification.
* **Prompting tip for quantized local models**: Be explicit and concrete—specify the exact goal, target file paths, search patterns, allowed modifications, and acceptance criteria. Avoid open-ended `"including but not limited to"` scopes.

## Running the Wrapper Script (Local or LAN)

Use the bundled wrapper so raw Harness logs and reasoning tokens stay out of the cloud context:

### Local Mode (Same Machine)
```powershell
python "<SKILL_DIR>/scripts/delegate.py" --workspace "<WORKSPACE_PATH>" --task-file "<TASK_FILE_PATH>"
```
* Set `LOCAL_AGENT_EXE` (or pass `--exe`) if `dsh-agent.exe` is not on `PATH`.
* Pass `--workspace` explicitly to avoid falling back to the global default workspace.

### LAN Mode (Remote GPU Host on Same Network)
```powershell
python "<SKILL_DIR>/scripts/delegate.py" --url "http://<LAN_IP>:1145" --api-key "<API_KEY>" --task-file "<TASK_FILE_PATH>"
```
* Or set `LOCAL_AGENT_URL` and `LOCAL_AGENT_API_KEY` environment variables.
* Any local `--file PATH` passed in LAN mode is automatically uploaded to `/api/files` before task execution.

### Common Flags
* `--effort low|medium|high|inherit` (default `low`)
* `--detail final|tools|code` (default `final`)
* `--session ID`, `--file PATH`, `--output-file PATH`, `--profile NAME`
* **Serialize tasks**: Run one delegated task at a time so requests do not contend for the single local GPU/model.

## Verification

* Always check `ok`, `error`, `session`, `files`, and exit status.
* Spot-check reported line numbers, symbols, diffs, or test outputs before presenting results to the user.
* On failure or timeout, retry at most once with a narrower, more concrete prompt; otherwise handle directly or report the limitation.
