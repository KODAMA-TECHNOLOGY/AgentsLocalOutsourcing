"""Portable wrapper for AgentsLocalOutsourcing (local CLI or remote LAN :1145 HTTP)."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request


def resolve_exe(explicit: str | None) -> Path:
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    env_exe = os.environ.get("LOCAL_AGENT_EXE")
    if env_exe:
        candidates.append(Path(env_exe))
    which_exe = shutil.which("dsh-agent.exe") or shutil.which("dsh-agent")
    if which_exe:
        candidates.append(Path(which_exe))
    candidates.append(Path.cwd() / "dsh-agent.exe")
    for parent in Path(__file__).resolve().parents:
        cand = parent / "dsh-agent.exe"
        if cand.is_file():
            candidates.append(cand)
            break
    for cand in candidates:
        if cand.is_file():
            return cand.resolve()
    raise FileNotFoundError(
        "dsh-agent.exe not found. Pass --exe, set LOCAL_AGENT_EXE, add it to PATH, or pass --url for LAN HTTP mode."
    )


def http_headers(api_key: str | None, content_type: str | None = None) -> dict[str, str]:
    headers: dict[str, str] = {}
    if api_key:
        headers["Authorization"] = f"Bearer {api_key}"
    if content_type:
        headers["Content-Type"] = content_type
    return headers


def run_remote(args, task: str) -> dict:
    base = args.url.rstrip("/")
    api_key = args.api_key or os.environ.get("LOCAL_AGENT_API_KEY", "")
    uploaded_paths: list[str] = []

    for item in args.file:
        local_path = Path(item)
        if local_path.is_file():
            data = local_path.read_bytes()
            put_url = f"{base}/api/files?name={urllib.parse.quote(local_path.name)}"
            req = urllib.request.Request(
                put_url,
                data=data,
                method="PUT",
                headers=http_headers(api_key, "application/octet-stream"),
            )
            with urllib.request.urlopen(req, timeout=args.timeout) as resp:
                up_meta = json.loads(resp.read().decode("utf-8"))
            uploaded_paths.append(up_meta["path"])
        else:
            uploaded_paths.append(item)

    payload: dict = {
        "model": "local-agent",
        "messages": [{"role": "user", "content": task}],
        "reasoning_effort": args.effort,
        "detail": args.detail,
        "stream": False,
    }
    if args.session:
        payload["session_id"] = args.session
    if uploaded_paths:
        payload["files"] = uploaded_paths
    if args.output_file:
        payload["output_files"] = args.output_file
    if args.profile or args.harness_args:
        payload["harness"] = {
            **({"profile": args.profile} if args.profile else {}),
            **({"args": args.harness_args} if args.harness_args else {}),
        }

    req = urllib.request.Request(
        f"{base}/v1/chat/completions",
        data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        method="POST",
        headers=http_headers(api_key, "application/json"),
    )
    try:
        with urllib.request.urlopen(req, timeout=args.timeout) as resp:
            raw = json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        body = exc.read().decode("utf-8", errors="replace")
        raise RuntimeError(f"HTTP {exc.code}: {body[:2000]}") from exc

    agent = raw.get("agent", {})
    final = ""
    choices = raw.get("choices") or []
    if choices:
        final = choices[0].get("message", {}).get("content", "")
    result: dict = {
        "final": final,
        "session": agent.get("session", ""),
        "steps": agent.get("steps", 0),
        "files": agent.get("files", []),
    }
    if agent.get("error"):
        result["error"] = agent["error"]
    if args.detail in ("tools", "code") and "tool_calls" in agent:
        result["tool_calls"] = agent.get("tool_calls", [])
        result["tool_results"] = agent.get("tool_results", [])
    result["ok"] = not bool(result.get("error"))
    return result


def run_local(args, task: str) -> dict:
    if not args.workspace:
        raise ValueError("--workspace is required when running local CLI mode (without --url)")
    exe = resolve_exe(args.exe)
    workspace = Path(args.workspace).resolve(strict=True)
    if not workspace.is_dir():
        raise ValueError("workspace must be an existing directory")

    command = [
        str(exe),
        "ask",
        "--workspace",
        str(workspace),
        "--json",
        "--detail",
        args.detail,
        "--effort",
        args.effort,
    ]
    if args.session:
        command += ["--session", args.session]
    if args.profile:
        command += ["--profile", args.profile]
    if args.harness_args:
        command += ["--harness-args", args.harness_args]
    if args.file:
        command += ["--files-json", json.dumps(args.file, ensure_ascii=False)]
    if args.output_file:
        command += ["--outputs-json", json.dumps(args.output_file, ensure_ascii=False)]

    run = subprocess.run(
        command,
        input=task,
        encoding="utf-8",
        errors="replace",
        capture_output=True,
        timeout=args.timeout,
        cwd=workspace,
    )
    try:
        raw = json.loads(run.stdout)
    except json.JSONDecodeError as exc:
        stderr_tail = (run.stderr or "")[-2000:]
        raise RuntimeError(
            f"local-agent returned invalid JSON (exit {run.returncode}); stderr: {stderr_tail}"
        ) from exc

    result = {
        key: raw[key]
        for key in ("final", "session", "steps", "files", "error")
        if key in raw
    }
    if args.detail in ("tools", "code"):
        result["tools"] = raw.get("tools", [])
    result["ok"] = run.returncode == 0 and not raw.get("error")
    if not result["ok"] and not result.get("error"):
        result["error"] = f"local-agent exited {run.returncode}"
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", help="Path to dsh-agent.exe (local CLI mode)")
    parser.add_argument("--url", default=os.environ.get("LOCAL_AGENT_URL"),
                        help="Remote LAN server URL, e.g. http://192.168.1.50:1145")
    parser.add_argument("--api-key", help="Bearer/API key for LAN HTTP mode (or set LOCAL_AGENT_API_KEY)")
    parser.add_argument("--workspace", help="Target workspace directory (required in local CLI mode)")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--task")
    source.add_argument("--task-file")
    parser.add_argument("--file", action="append", default=[])
    parser.add_argument("--output-file", action="append", default=[])
    parser.add_argument("--session")
    parser.add_argument("--effort", default="low")
    parser.add_argument("--detail", choices=["final", "tools", "code"], default="final")
    parser.add_argument("--profile")
    parser.add_argument("--harness-args")
    parser.add_argument("--timeout", type=float, default=660)
    args = parser.parse_args()

    try:
        task = (
            Path(args.task_file).read_text(encoding="utf-8-sig")
            if args.task_file
            else args.task
        )
        if not task or not task.strip():
            raise ValueError("task must not be empty")

        result = run_remote(args, task) if args.url else run_local(args, task)
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0 if result["ok"] else 1
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired, urllib.error.URLError) as error:
        print(json.dumps({"ok": False, "error": str(error)}, ensure_ascii=False))
        return 1


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    raise SystemExit(main())
