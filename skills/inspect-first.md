---
name: inspect-first
description: Inspect the workspace before editing; prefer small, verified changes.
---

# Inspect first

1. Use `list_dir`, `glob`, or `grep` to find the relevant file.
2. Use `read_file` to inspect exact content.
3. Use `edit_file` for a targeted change; use `write_file` only for a new file.
4. Run the smallest relevant build or test with `shell`.
5. Report exact paths and commands. Do not claim success without checking.
