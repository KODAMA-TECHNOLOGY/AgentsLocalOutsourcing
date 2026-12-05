"""Isolated tests for dsh-desktop-import.exe (uses temp Harness stub and temp DSH_HOME)."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
IMPORTER = ROOT / "dsh-desktop-import.exe"


def main():
    assert IMPORTER.is_file(), f"Missing {IMPORTER}; run build.ps1 first"
    with tempfile.TemporaryDirectory(prefix="dsh-desktop-import-test-") as temp:
        work = Path(temp)
        harness_root = work / "DeepSeek Harness"
        cli_bin = harness_root / "resources" / "runtime" / "cli" / "bin"
        cli_bin.mkdir(parents=True)

        fake_dsh_py = work / "fake_dsh.py"
        fake_dsh_py.write_text(
            """import json, os, pathlib, sys
dsh_home = pathlib.Path(os.environ["DSH_HOME"])
args = sys.argv[1:]
log_path = dsh_home / "fake_dsh_calls.log"
log_path.parent.mkdir(parents=True, exist_ok=True)
with log_path.open("a", encoding="utf-8") as fh:
    fh.write(json.dumps(args) + "\\n")

if "--from-default-profile" in args:
    profile = args[0]
    pdir = dsh_home / "profiles" / profile
    pdir.mkdir(parents=True, exist_ok=True)
    (pdir / "cordis.yml").write_text("[]\\n", encoding="utf-8")
    (pdir / "cordis.patch.yml").write_text("[]\\n", encoding="utf-8")
    (pdir / "pnpm-workspace.yaml").write_text("packages:\\n  - .\\n", encoding="utf-8")
    (pdir / "package.json").write_text(json.dumps({
        "name": f"dsh-profile-{profile}",
        "private": True,
        "dependencies": {},
        "dsh": {"profile": {"bundles": ["@deepseek-ai/dsh-base", "@deepseek-ai/dsh-headless"]}}
    }, indent=2), encoding="utf-8")
    sys.exit(0)

if args[:1] == ["plugin"] and "install" in args:
    profile = args[args.index("--profile") + 1]
    nm = dsh_home / "profiles" / profile / "node_modules" / "@local" / "demo"
    nm.mkdir(parents=True, exist_ok=True)
    (nm / "ok.txt").write_text("installed", encoding="utf-8")
    sys.exit(0)

if "--dump-config" in args:
    profile = args[args.index("--profile") + 1]
    patch = (dsh_home / "profiles" / profile / "cordis.patch.yml").read_text(encoding="utf-8")
    print(patch)
    sys.exit(0)

sys.exit(0)
""",
            encoding="utf-8",
        )
        dsh_cmd = cli_bin / "dsh.cmd"
        dsh_cmd.write_text(
            f'@echo off\r\n"{sys.executable}" "{fake_dsh_py}" %*\r\n',
            encoding="utf-8",
        )

        # Put portable .dsh directly inside harness_root to verify directory auto-discovery
        dsh_home = harness_root / ".dsh"
        desktop_dir = dsh_home / "profiles" / "desktop"
        desktop_dir.mkdir(parents=True)
        (desktop_dir / "package.json").write_text(
            json.dumps(
                {
                    "name": "dsh-profile-desktop",
                    "private": True,
                    "dependencies": {
                        "@local/demo": "link:../demo-plugin",
                        "@deepseek-ai/dsh-client-ui-extra": "^1.0.0",
                    },
                    "dsh": {
                        "profile": {
                            "bundles": [
                                "@deepseek-ai/dsh-base",
                                "@deepseek-ai/dsh-web-app",
                                "@deepseek-ai/dsh-experimental-auto-review",
                                "@deepseek-ai/dsh-experimental-schedule-bundle",
                            ]
                        }
                    },
                },
                indent=2,
            ),
            encoding="utf-8",
        )
        (desktop_dir / "cordis.patch.yml").write_text(
            """- id: agent-default-model
  name: "@deepseek-ai/dsh-agent-default-model"
  config:
    provider: kobold
    model: qwen4-35b-express
    reasoningEffort: high
- id: ui-settings
  name: "@deepseek-ai/dsh-client-ui-settings"
  config:
    enabled: true
- id: ui-theme
  name: "@deepseek-ai/dsh-client-ui-theme"
  config:
    fontSize: 18
- id: llm-pi-ai
  name: "@deepseek-ai/dsh-llm-pi-ai"
  config:
    providers:
      kobold:
        api: openai-completions
        baseURL: http://127.0.0.1:5001
        models:
          - id: qwen4-35b-express
- id: session-log-deepseek
  name: "@deepseek-ai/dsh-session-log-deepseek"
  config:
    enabled: false
""",
            encoding="utf-8",
        )

        cfg_path = work / "agent.config.json"
        cfg_path.write_text(
            json.dumps(
                {
                    "harness": {
                        "path": str(harness_root),
                        "profile": "converted-cli",
                    }
                }
            ),
            encoding="utf-8",
        )

        # Isolate environment without DSH_HOME so harness_root/.dsh discovery is exercised
        env = {k: v for k, v in os.environ.items() if k.upper() != "DSH_HOME"}

        # 1. Dry run
        dry = subprocess.run(
            [str(IMPORTER), "--config", str(cfg_path), "--dry-run", "--json"],
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=True,
        )
        dry_json = json.loads(dry.stdout)
        assert dry_json["ok"] and dry_json["dry_run"]
        assert dry_json["target_profile"] == "converted-cli"
        assert set(dry_json["stripped_ui_entries"]) == {"ui-settings", "ui-theme"}
        assert "http://127.0.0.1:5001/v1" in dry_json["cordis_patch_yml"]
        assert not (dsh_home / "profiles" / "converted-cli").exists()

        # 2. Real import + install + validate
        real = subprocess.run(
            [str(IMPORTER), "--config", str(cfg_path), "--json"],
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=True,
        )
        real_json = json.loads(real.stdout)
        assert real_json["ok"] and real_json["validated"]
        target_dir = dsh_home / "profiles" / "converted-cli"
        pkg = json.loads((target_dir / "package.json").read_text(encoding="utf-8"))
        bundles = pkg["dsh"]["profile"]["bundles"]
        assert "@deepseek-ai/dsh-headless" in bundles
        assert "@deepseek-ai/dsh-experimental-auto-review" in bundles
        assert "@deepseek-ai/dsh-web-app" not in bundles
        assert "@deepseek-ai/dsh-experimental-schedule-bundle" not in bundles
        assert "@local/demo" in pkg["dependencies"]
        assert "@deepseek-ai/dsh-client-ui-extra" not in pkg["dependencies"]
        assert (target_dir / "node_modules" / "@local" / "demo" / "ok.txt").is_file()

        patch_text = (target_dir / "cordis.patch.yml").read_text(encoding="utf-8")
        assert "ui-settings" not in patch_text
        assert "ui-theme" not in patch_text
        assert "baseURL: http://127.0.0.1:5001/v1" in patch_text
        assert "- id: credentials\n  disabled: false" in patch_text
        assert "- id: authorization\n  disabled: false" in patch_text
        assert "- id: deepseek-account\n  disabled: false" in patch_text

        # 3. Second import creates backup and rejects reserved names
        second = subprocess.run(
            [str(IMPORTER), "--config", str(cfg_path), "--effort", "low", "--json"],
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=True,
        )
        second_json = json.loads(second.stdout)
        assert second_json["ok"] and Path(second_json["backup_dir"]).is_dir()
        assert "reasoningEffort: low" in (target_dir / "cordis.patch.yml").read_text(encoding="utf-8")

        reserved = subprocess.run(
            [str(IMPORTER), "--config", str(cfg_path), "--profile", "desktop", "--json"],
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        assert reserved.returncode == 1 and "reserved" in json.loads(reserved.stdout)["error"].lower()

    print("PASS: discovery from harness dir, UI stripping, /v1 URL normalization, bundles/deps, backup, reserved guard")


if __name__ == "__main__":
    main()
