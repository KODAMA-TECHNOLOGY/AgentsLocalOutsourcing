# Local Harness Bridge — クイックスタート＆チュートリアル（日本語）

[README](../README.ja.md) | [English](QUICKSTART.en.md) | [繁體中文](QUICKSTART.zh-TW.md) | **日本語**

このガイドでは、**Local Harness Bridge**（`dsh-agent.exe` + `dsh-desktop-import.exe`）のビルドから、DeepSeek Desktop 設定を CLI 用プロファイルへ自動変換する手順、KoboldCpp との連携、さらにクラウド AI（Antigravity / Codex）へ接続してトークンを節約するまでの流れを解説します。

---

## ステップ 1：ビルド済みバイナリの入手またはソースビルド

* **方法 A（最短）：** [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/local-harness-bridge/releases/latest) から `local-harness-bridge-v1.0.0-win-x64.zip`（または各 `.exe` 単体）をダウンロードして任意のフォルダへ展開します。
* **方法 B（ソースからビルド）：** MinGW-w64（`g++.exe`）を用意した状態で（例：`winget install BrechtSanders.WinLibs.POSIX.UCRT`）、リポジトリルートで以下を実行します：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

外部 DLL に依存しない 2 つの単一ファイル実行バイナリが揃います：
* `dsh-agent.exe` — メイン制御アプリ（CLI、OpenAI 互換 HTTP サーバー `:1145`、Win32 GUI、KoboldCpp 管理）
* `dsh-desktop-import.exe` — DeepSeek Desktop → CLI プロファイル自動変換ツール

---

## ステップ 2：`agent.config.json` の準備

テンプレートから設定ファイルを作成します：

```powershell
Copy-Item .\agent.config.example.json .\agent.config.json
```

または `dsh-agent.exe` を引数なしで起動し、GUI で設定します：
1. **Harness タブ**：インストール済みの DeepSeek Harness フォルダ、`DeepSeek Harness.exe`、または `resources\runtime\cli\bin\dsh.cmd` を指定します。**Task profile** は `local-agent-cli` のまま（または `desktop` / `headless` 以外の任意名）にして **Save Harness** を押します。
2. **Kobold タブ** *（ローカルモデルを使う場合）*：`Executable`（`koboldcpp.exe`）、`Config (.kcpps)`、`Host`（`127.0.0.1`）、`Port`（`5001`）を設定し、**Start Kobold** で起動確認します。
3. **General タブ**：デフォルトの `Workspace` と `Detail`（`final` 推奨）を設定して **Save config** を押します。

> **補足**：General タブの **Legacy** 表記項目（`Legacy upstream`、`Legacy model`、`Max steps`、`Legacy stream`）および `Skills` / `Plugins` タブは、`agent.config.json` で `"backend": "legacy"` を明示的に選んだ場合のみ有効です。既定の `"backend": "harness"` では DeepSeek Harness がツールとプロバイダーを管理します。

---

## ステップ 3：DeepSeek Desktop 設定を CLI 用へ自動変換

`dsh` CLI は `desktop` プロファイルの直接起動を禁止しています（`error: profile "desktop" is managed exclusively by the Electron application`）。そこで `dsh-desktop-import.exe` を使って自動変換を行います。

### 事前プレビュー（変更なし）
```powershell
.\dsh-desktop-import.exe --dry-run
```

### 変換・インポートと検証を実行
```powershell
# agent.config.json の harness.path と harness.profile を自動で読み取って実行：
.\dsh-desktop-import.exe

# 任意：インポート時に CLI の既定モデルをローカル Kobold へ切り替え、設定も更新：
.\dsh-desktop-import.exe --provider kobold --model qwen4-35b-express --effort low --update-config
```

`dsh-agent.exe` GUI の **Harness** タブにある **Import Desktop** ボタンからもワンクリックで実行できます。

### `dsh-desktop-import.exe` の内部処理
1. **設定の自動検索**：`--desktop-dir`、`--dsh-home`、`%DSH_HOME%`、設定された DeepSeek Harness ディレクトリ配下・近傍のポータブルパス（`.dsh/profiles/desktop`、`dsh-home`、`data/.dsh` 等）、および `%USERPROFILE%\.dsh\profiles\desktop` を順に探索します。
2. **元データの保護とバックアップ**：元の `desktop` プロファイルは一切変更しません。変換先に既存ファイルがある場合は `profiles/.backups/<profile>-<timestamp>/` へ退避します。
3. **公式ヘッドレス雛形の適用**：`dsh <profile> --from-default-profile headless --help` を実行し、現在の Harness バージョンに適合したプロファイルを初期化します。
4. **UI 要素の除外と機能引き継ぎ**：`@deepseek-ai/dsh-web-app` や `ui-*` / `dsh-client-ui-*` を除外し、`agent-default-model`・`permission`・`llm-pi-ai`・非 UI バンドルおよびプラグイン `dependencies`（必要に応じて `dsh plugin --profile <profile> install` を実行）を保持します。
5. **URL 正規化と認証の再有効化**：`openai-completions` プロバイダーのパス無し URL（例：`http://127.0.0.1:5001`）へ自動的に `/v1` を補完し（`--no-v1-normalize` で無効化可）、ヘッドレス環境向けに `credentials` / `authorization` / `deepseek-account` を再有効化します。
6. **最終検証**：`dsh --profile <profile> --dump-config` を実行し、CLI 側で正常に読み込めることを確認します。

---

## ステップ 4：CLI 経由での動作確認

まずは読み取り専用の簡単なタスクで疎通を確認します：

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --detail final --effort low "トップレベルのファイル一覧とプロジェクトの概要を 2 文でまとめてください。"
```

長文や引用符・改行を含むプロンプトは標準入力（stdin）から渡すと安全です：

```powershell
Get-Content .\task.txt -Raw -Encoding UTF8 | .\dsh-agent.exe ask --workspace "C:\path\to\project" --detail json
```

前回のセッションを引き継ぐ場合（返却された正確な `session` ID と同じ workspace を指定）：

```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\project" --session session-xxxx "テストスクリプトを実行して合否を報告してください。"
```

---

## ステップ 5：クラウド AI（Antigravity / Codex）との連携

`integrations/caller-skill/` を導入すると、`delegate.py` が生の Harness イベントや思考ログを除外し、クラウド側のコンテキストを消費せずに結果だけを受け取れます。

### Antigravity へ導入する場合
1. `%USERPROFILE%\.gemini\config\plugins\local-agent\` へ以下の構成でコピーします：
   ```text
   %USERPROFILE%\.gemini\config\plugins\local-agent\
   ├── plugin.json                      # integrations/caller-skill/plugin.json
   └── skills\local-agent\
       ├── SKILL.md                     # integrations/caller-skill/SKILL.md
       └── scripts\delegate.py          # integrations/caller-skill/scripts/delegate.py
   ```
2. `dsh-agent.exe` があるフォルダを Windows の `PATH` に追加するか、環境変数 `LOCAL_AGENT_EXE` に `dsh-agent.exe` のフルパスを設定します。

### Codex へ導入する場合
`integrations/caller-skill/SKILL.md` と `integrations/caller-skill/scripts/` を `%USERPROFILE%\.codex\skills\local-agent\` にコピーします（または簡易版として `.\dsh-agent.exe codex-skill --install` を実行します）。

---

## 低ビット量子化ローカルモデルを使う際のコツ

* **手順と範囲を具体的に指定する**：対象ファイル、`grep` パターン、変更許可範囲、完了条件を明確に書きます。数千行のファイルに対して「〜などを含め網羅的に」といった曖昧な指示を出すと探索ループが膨らみタイムアウトの原因になります。
* **並列実行を避け直列化する**：ローカルの単一モデル／GPU を取り合わないよう、タスクは 1 つずつ順番に委譲します。
* **基本は `--effort low --detail final`**：失敗原因を調べたい時だけ `--detail tools` に上げます。
* **必ずクラウド側で抜き打ち検証する**：`ok`、`error`、終了コードだけでなく、報告された行番号・diff・テスト結果を少量だけ直接確認した上でユーザーに回答してください。

---

## LAN / HTTP API クイックリファレンス（ポート `1145`）

サーバー起動例：`dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_SECRET`
* **入力ファイルのアップロード（最大 64 MiB）**：
  ```powershell
  .\dsh-agent.exe files put .\data.bin data.bin --url http://127.0.0.1:1145
  ```
* **HTTP 経由でタスクを依頼**：
  ```json
  POST http://127.0.0.1:1145/v1/chat/completions
  {
    "messages": [{"role": "user", "content": "アップロードしたファイルを解析して"}],
    "files": [".local-agent/uploads/data.bin"],
    "reasoning_effort": "low",
    "stream": false
  }
  ```
* **成果物のダウンロード**：
  ```powershell
  .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://127.0.0.1:1145
  ```

---

## トラブルシューティング

* **`profile "desktop" is managed exclusively by the Electron application` が出る**：`harness.profile` に `desktop` が指定されています。`dsh-desktop-import.exe` で `local-agent-cli` などを生成して指定してください。
* **タスクがタイムアウトする**：大きなファイルに対する指示が広すぎた可能性が高いです。検索対象や行範囲を具体的に絞って 1 回だけ再試行してください。
* **ポート `5001` と `1145` の違い**：`5001` は KoboldCpp 用、`1145` は `dsh-agent.exe serve` 用です。なお `dsh-agent.exe ask` は `1145` サーバーを起動していなくても単体で動作します。
