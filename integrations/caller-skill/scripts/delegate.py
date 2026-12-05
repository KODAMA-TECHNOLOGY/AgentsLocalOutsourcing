"""Portable wrapper for dsh-agent.exe that keeps raw Harness logs out of cloud context."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys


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
        "dsh-agent.exe not found. Pass --exe, set LOCAL_AGENT_EXE, or add dsh-agent.exe to PATH."
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", help="Path to dsh-agent.exe")
    parser.add_argument("--workspace", required=True)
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
        exe = resolve_exe(args.exe)
        workspace = Path(args.workspace).resolve(strict=True)
        if not workspace.is_dir():
            raise ValueError("workspace must be an existing directory")

        task = (
            Path(args.task_file).read_text(encoding="utf-8-sig")
            if args.task_file
            else args.task
        )
        if not task or not task.strip():
            raise ValueError("task must not be empty")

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

        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0 if result["ok"] else 1
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(json.dumps({"ok": False, "error": str(error)}, ensure_ascii=False))
        return 1


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    raise SystemExit(main())
