# Local Harness Bridge

[English](README.md) | [繁體中文](README.zh-TW.md) | **日本語**

> **非公式オープンソースプロジェクト（GPL-3.0）：** 本リポジトリは **DeepSeek Harness** および **KoboldCpp** 向けの独立したサードパーティ製ブリッジ／補助ツールであり、DeepSeek 公式製品ではありません。

軽量な Windows C++ コントロールプレーン（`dsh-agent.exe`）とスタンドアロンの Desktop→CLI プロファイル変換ツール（`dsh-desktop-import.exe`）です。クラウド側の AI エージェント（Antigravity、Codex、Claude Code、または OpenAI 互換クライアント）が、定型的・トークン消費の大きいサブタスクをローカル LLM に委譲できるように設計されています。

---

## 目的と仕組み

クラウドの高性能モデルは設計・推論・最終レビューに優れていますが、巨大なログの精査や大規模ファイルの検索、定型的な修正・テストのループまでクラウド側で行うとコンテキストとコストが急増します。

`local-agent` はクラウドエージェントとローカルの **DeepSeek Harness CLI**（`dsh.cmd`）およびローカル推論サーバー（**KoboldCpp** など）を橋渡しします。`read` / `write` / `edit` / `glob` / `grep` / `pwsh` の実行ループはすべてローカル側で完結し、**要約された最終結果・セッション ID・成果物メタデータのみ**をクラウド側へ返します。

```text
クラウド AI（Antigravity / Codex / LAN クライアント）
   │  (delegate.py / CLI / HTTP :1145)
   ▼
dsh-agent.exe  (C++ ブリッジ、直列実行制御、ファイル転送、Win32 GUI、Kobold 管理)
   │  (dsh.cmd --profile <headless-profile> --json -)
   ▼
DeepSeek Harness CLI  (ローカルツール: read, write, edit, glob, grep, pwsh)
   │  (OpenAI 互換 /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  設定済みプロバイダー
```

---

## 主なコンポーネント

| ファイル / バイナリ | 役割 |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | 単一ファイル C++20 Win32 アプリ：CLI（`ask`, `serve`, `harness`, `files`, `kobold`, `status`）、OpenAI 互換 HTTP サーバー（`:1145`）、Win32 設定 GUI、KoboldCpp プロセス管理、TCP ポートフォワーダーを搭載。 |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | 追加の単一ファイル C++20 変換ツール：設定された DeepSeek Harness ディレクトリおよび `$DSH_HOME` から **DeepSeek Desktop** プロファイルを自動検出し、UI 専用バンドル／設定項目を除外、OpenAI 互換 URL を正規化し、認証情報と非 UI プラグインを保持したまま公式 `headless` テンプレートから CLI プロファイルを生成・検証（`dsh --dump-config`）します。 |
| **`integrations/caller-skill/`** | Antigravity / Codex から生の Harness ログを漏らさず呼び出すためのポータブル Skill と Python ラッパー（`delegate.py`）。 |
| **`build.ps1`** | サードパーティ依存ゼロの MinGW-w64 静的ビルドスクリプト（2 つの `.exe` を一括生成）。 |

---

## クイックスタート

詳しい導入手順とチュートリアルは各言語版ガイドをご覧ください：
* **日本語**：[docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)
* **English**：[docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **繁體中文**：[docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)

### 1. 動作要件
* **Windows 10/11 (x64)**
* **DeepSeek Harness** インストール済み（`DeepSeek Harness.exe` と `resources\runtime\cli\bin\dsh.cmd`）
* ソースからビルドする場合は **MinGW-w64 (`g++.exe`)**（例: `winget install BrechtSanders.WinLibs.POSIX.UCRT`）
* *（任意）* ローカル推論用の **KoboldCpp**（`koboldcpp.exe` + `.kcpps`）、およびラッパー／テスト実行用の **Python 3.10+**

### 2. ビルド済みバイナリのダウンロード（推奨）またはソースからビルド

* **Windows x64 バイナリをそのままダウンロード**：[**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/local-harness-bridge/releases/latest) から `dsh-agent.exe`、`dsh-desktop-import.exe`、または同梱 ZIP（`SHA256SUMS.txt` 付き）を取得できます。
* **またはソースから両方の単一ファイルバイナリをビルド**：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```
ビルド後にルートディレクトリへ以下が生成されます：
* `dsh-agent.exe`
* `dsh-desktop-import.exe`

*（`-Target agent` または `-Target import` で個別ビルドも可能です。）*

### 3. 設定と DeepSeek Desktop プロファイルの自動インポート
1. `agent.config.example.json` を `agent.config.json` にコピーします（または `dsh-agent.exe` GUI の **Harness** タブからインストール先を指定して保存します）。
2. スタンドアロン変換ツールを実行します：
   ```powershell
   # ファイルを変更せずに検出結果と変換内容をプレビュー：
   .\dsh-desktop-import.exe --dry-run

   # CLI プロファイルへ変換・インポート（既定では harness.profile または local-agent-cli）：
   .\dsh-desktop-import.exe
   ```
   `dsh-agent.exe` GUI の **Harness** タブにある **Import Desktop** ボタンからもワンクリックで実行できます。

### 4. 最初のローカルタスクを実行
```powershell
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final "ディレクトリ構成を要約してください。"
```

---

## 主な使い方

### CLI コマンド（`dsh-agent.exe`）
```powershell
# タスクをローカルエージェントへ委譲（1145 サーバーの事前起動は不要）
dsh-agent.exe ask --workspace <DIR> --detail final --effort low "README を確認し主要スクリプトを一覧化"

# 長文・複数行プロンプトは標準入力（stdin）経由で安全に送信
Get-Content task.txt -Raw | dsh-agent.exe ask --workspace <DIR> --detail json

# 前回の Harness セッションを引き継ぐ
dsh-agent.exe ask --workspace <DIR> --session <SESSION_ID> "続いてユニットテストを実行して"

# OpenAI 互換 HTTP・ファイル転送サーバーをポート 1145 で起動
dsh-agent.exe serve --host 127.0.0.1 --port 1145

# インストール済み DeepSeek Harness CLI へ引数をそのまま渡す
dsh-agent.exe harness -- --profile local-agent-cli --help
```

### Desktop→CLI 変換ツール（`dsh-desktop-import.exe`）
```powershell
dsh-desktop-import.exe [--harness PATH] [--profile NAME] [--dsh-home PATH] [--desktop-dir PATH]
                       [--provider NAME] [--model ID] [--effort LEVEL]
                       [--dry-run] [--json] [--update-config] [--no-v1-normalize]
```
* `--desktop-dir`、`--dsh-home`、`%DSH_HOME%`、設定された DeepSeek Harness ディレクトリ配下／周辺のポータブル `.dsh` パス、および `%USERPROFILE%\.dsh\profiles\desktop` から自動検索します。
* **元の `desktop` プロファイルは一切変更しません**。既存ターゲットを上書きする場合は `profiles/.backups/` に自動バックアップを作成します。
* `ui-*` / `dsh-client-ui-*` / `dsh-web-app` を除外し、`agent-default-model`・`permission`・`llm-pi-ai`・非 UI バンドル／依存関係を保持し、CLI 用に `credentials` / `authorization` / `deepseek-account` を再有効化します。

### HTTP API（ポート `1145`）
* `POST /v1/chat/completions`（`/v1/completions`, `/v1/responses` も利用可能）
* `PUT /api/files?name=input.bin` / `GET /api/files?path=...`（1 ファイル最大 64 MiB）
* `GET /api/instructions`

より詳細な技術仕様は [README-harness.txt](README-harness.txt) を参照してください。

---

## テスト

すべてのテストは一時ディレクトリとローカルスタブを用いて実行され、実モデルの GPU 呼び出しや既存設定の変更は行いません：
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

---

## リポジトリ構成

```text
.
├── dsh_agent.cpp                 # メイン制御アプリ（CLI・HTTP・GUI・Kobold 管理）
├── dsh_desktop_import.cpp        # スタンドアロン Desktop→CLI 変換ツール
├── build.ps1                     # MinGW-w64 静的ビルドスクリプト
├── agent.config.example.json     # 設定テンプレート（個人情報・秘密鍵なし）
├── disable-smartscreen.ps1       # 任意の Windows SmartScreen 無効化補助スクリプト
├── README.md / README.zh-TW.md / README.ja.md
├── README-harness.txt            # Harness ブリッジ技術仕様メモ
├── docs/
│   ├── QUICKSTART.en.md
│   ├── QUICKSTART.zh-TW.md
│   └── QUICKSTART.ja.md
├── integrations/
│   └── caller-skill/             # Antigravity / Codex 用ポータブル Skill & delegate.py
├── skills/ & plugins/            # Legacy モード用のサンプル Skill / Plugin
├── tests/                        # 統合テスト・回帰テスト
└── LICENSE                       # GNU GPL v3.0 ライセンス
```

---

## ライセンス（License）

本プロジェクトは **GNU General Public License v3.0（GPL-3.0）** の下で公開されています。詳細は [LICENSE](LICENSE) を参照してください。
