# AgentsLocalOutsourcing

[English](README.md) | [简体中文](README.zh-CN.md) | [繁體中文](README.zh-TW.md) | **日本語**

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform: Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg)](#)
[![Release](https://img.shields.io/github/v/release/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing)](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest)

> [!TIP]
> **人間向け・クイックスタート（すべてを始める前に）：**
> お使いの AI エージェント（Codex、Antigravity、Claude Code、Cursor など）を開き、こう伝えてください：
>
> `「https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing からローカル外注ワーカースキルをインストールしてデプロイして」`

**高価なクラウド最先端モデルのトークンを、定型的な下働きで浪費しないために。**
**AgentsLocalOutsourcing** は、手元のローカル GPU とローカル LLM をクラウド AI エージェント向けの自律型サブワーカー基盤に変える軽量 C++20 コントロールプレーン（`dsh-agent.exe`）、OpenAI 互換 LAN サーバー（`:1145`）、およびスタンドアロン DeepSeek Desktop→CLI プロファイル変換ツール（`dsh-desktop-import.exe`）の統合プロジェクトです。

> **実測ハイライト：最大 95% のクラウドトークン削減**
> メインとなるクラウドモデルに応じて、**同一タスク・同一出力品質のまま最大 95% のトークンを節約可能** —— ***Codex + GPT-6.2 ASTRA** による超長大データベースの整理・クレンジングタスクでの実測値！*

> **非公式オープンソースプロジェクト（GNU GPL v3.0）：** 本プロジェクトは **DeepSeek Harness** および **KoboldCpp** 向けの独立したサードパーティ製オーケストレーション・ブリッジであり、DeepSeek 公式製品ではありません。

---

## なぜ AgentsLocalOutsourcing なのか？

| 作業内容 | 従来のクラウド単独処理 | AgentsLocalOutsourcing 導入後 |
| :--- | :--- | :--- |
| **超長大 DB 整理・クレンジング / 大規模ログ調査** | クラウドモデルが数 MB の生データをすべて読み込み、試行錯誤だけで数万トークンを消費 | ローカル側で `read` / `grep` / `pwsh` の複数ステップを完結させ、凝縮された結論と成果物パスのみを返却 |
| **コードベースの下調べ・箇所特定** | クラウド側のコンテキストが大量のファイル全文で圧迫される | ローカル側が正確なファイルパス・行番号・シンボルを抽出し、クラウド側は最小限の抜き打ち検証のみ実施 |
| **設計判断・最終品質保証** | 膨大なツールログでコンテキストが汚れる | クラウドの最上位モデルは設計・意思決定・最終レビューのみに集中可能 |

```text
カスタム Skill 対応のあらゆる AI エージェント（Codex / Antigravity / Claude Code / Cursor / Cline / 独自エージェント）
   │  ローカル CLI（delegate.py / dsh-agent ask） または  LAN HTTP（http://<LAN_IP>:1145/v1）
   ▼
dsh-agent.exe  (C++20 制御プレーン、直列キュー実行、ファイル転送、Win32 GUI、Kobold 管理)
   │  (dsh.cmd --profile <headless-profile> --json -)
   ▼
DeepSeek Harness CLI  (ローカル自律ツール群: read, write, edit, glob, grep, pwsh)
   │  (OpenAI 互換 /v1)
   ▼
KoboldCpp (127.0.0.1:5001)  /  設定済みの任意のローカル・リモートプロバイダー
```

---

## カスタム Skill に対応するすべてのエージェントクライアントへ理論上対応

**オープンな `SKILL.md`＋ゼロ依存 Python / CLI / HTTP ブリッジ構成を採用しているため、カスタム Skill（またはカスタム指示＋シェル／HTTP ツール）をサポートするあらゆる AI エージェントクライアントに理論上そのまま組み込めます。**

* **主な対応クライアント例**：
  * **Codex**：`integrations/caller-skill/` を `~/.codex/skills/local-agent/` に配置（または `dsh-agent.exe codex-skill --install`）。
  * **Antigravity**：`integrations/caller-skill/` を `~/.gemini/config/plugins/local-agent/` に配置。
  * **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**：`integrations/caller-skill/SKILL.md` を Skill またはプロジェクトルール（`CLAUDE.md` / `GEMINI.md` / `.cursor/rules` / `AGENTS.md`）として読み込み、`delegate.py` または `dsh-agent.exe ask` を呼び出すだけ。
  * **独自開発・社内 AI エージェント**：OpenAI 互換エンドポイント `http://<HOST>:1145/v1` に接続するか、`delegate.py` をツールとして呼び出せば即座に利用可能です。

---

## LAN（ローカルネットワーク）内でのデプロイとリモート呼び出し

高性能 GPU を積んだデスクトップ／ワークステーションを 1 台ホストにし、手元の **MacBook、軽量ノート PC、Linux マシン、CI 環境など LAN 内の別端末**からリモートでタスクを委譲できます：

1. **GPU ホスト上で LAN 用 URL を確認**：
   ```powershell
   .\dsh-agent.exe lan
   ```
2. **認証付き LAN サーバーを起動**（`0.0.0.0:1145`）：
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   * **組み込み LAN セキュリティ保護**：`0.0.0.0` やループバック以外のアドレスにバインドする場合、`server.api_key` の設定を強制します（`allow_no_auth_on_lan: true` を明示した場合を除く）。クライアントは `Authorization: Bearer <KEY>` または `X-API-Key: <KEY>` で認証します。
   * **自動直列化キュー**：複数端末から同時にリクエストが届いても、ホスト側で 1 件ずつ順番に処理するため単一 GPU の競合が起きません。
   * **端末間のファイル送受信（1 ファイル最大 64 MiB）**：LAN 側の macOS / Linux / ノート PC には GPU も DeepSeek Harness も不要です。`delegate.py --url http://<LAN_IP>:1145 --api-key YOUR_STRONG_SECRET`（または `dsh-agent.exe files put/get`）により、`PUT /api/files` で自動アップロードして実行結果と成果物を返します。
   * **TCP ポートマッパー内蔵**：LAN 内で他のローカルポートを公開・中継したい場合は `dsh-agent.exe portmap` も利用可能です。

---

## 主なコンポーネント

| コンポーネント | 役割 |
| :--- | :--- |
| **`dsh_agent.cpp` → `dsh-agent.exe`** | 単一ファイル C++20 Win32 コントロールプレーン：CLI（`ask`, `serve`, `harness`, `files`, `kobold`, `portmap`, `lan`, `status`）、OpenAI 互換 HTTP＋SSE サーバー（`:1145`）、Win32 設定 GUI（**Import Desktop** ボタン付き）、KoboldCpp プロセス管理を搭載。 |
| **`dsh_desktop_import.cpp` → `dsh-desktop-import.exe`** | 独立した単一ファイル C++20 変換ツール：設定された DeepSeek Harness ディレクトリと `$DSH_HOME` から **DeepSeek Desktop** 設定を自動検索し、既存プロファイルをバックアップした上で公式 `headless` 雛形を初期化。UI 専用要素を除去し、OpenAI 互換 URL に `/v1` を補完、認証情報と非 UI プラグインを保持して `dsh --dump-config` で検証します。 |
| **`integrations/caller-skill/`** | 汎用 `SKILL.md` + `plugin.json` + ローカル CLI／LAN HTTP 両対応の `delegate.py`（生ログをクラウド側のコンテキストに流さないフィルタ機能付き）。 |
| **`build.ps1`** | サードパーティ依存ゼロの MinGW-w64 静的ビルドスクリプト（両方の `.exe` を生成）。 |

---

## クイックスタート

詳細な導入・チュートリアル（4 言語対応）：
* **日本語**：[docs/QUICKSTART.ja.md](docs/QUICKSTART.ja.md)
* **English**：[docs/QUICKSTART.en.md](docs/QUICKSTART.en.md)
* **简体中文**：[docs/QUICKSTART.zh-CN.md](docs/QUICKSTART.zh-CN.md)
* **繁體中文**：[docs/QUICKSTART.zh-TW.md](docs/QUICKSTART.zh-TW.md)

### 0. GitHub ページで Star をクリック（大事な儀式 ⭐）
* まずは [**AgentsLocalOutsourcing の GitHub ページ**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) 右上の **⭐ Star** をポチッと——ローカル GPU のご機嫌が良くなり、リポジトリを見失わなくなるゼロコストのおまじないです！

### 1. 動作要件
* **GPU ホスト側**：Windows 10/11 (x64) *(LAN 経由の呼び出し元クライアントは Windows / macOS / Linux いずれでも可)*
* **DeepSeek Harness** インストール済み（`DeepSeek Harness.exe` と `resources\runtime\cli\bin\dsh.cmd`）
* ソースからビルドする場合は **MinGW-w64 (`g++.exe`)**（例：`winget install BrechtSanders.WinLibs.POSIX.UCRT`）
* *（任意）* ローカル推論用の **KoboldCpp**（`koboldcpp.exe` + `.kcpps`）、および `delegate.py`／テスト用の **Python 3.10+**

### 2. ビルド済みバイナリのダウンロード（推奨）またはソースビルド
* [**GitHub Releases**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) から Windows x64 バイナリ（ZIP パッケージ、`dsh-agent.exe`、`dsh-desktop-import.exe`、`SHA256SUMS.txt`）をそのままダウンロードできます。
* **ソースコードからビルドする場合**：
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
  ```

### 3. DeepSeek Desktop 設定の CLI 自動変換
1. `agent.config.example.json` を `agent.config.json` にコピーします（または `.\dsh-agent.exe` GUI の **Harness** タブでインストール先を設定）。
2. スタンドアロン変換ツールを実行します：
   ```powershell
   .\dsh-desktop-import.exe --dry-run   # 変更せずに検出と変換内容をプレビュー
   .\dsh-desktop-import.exe             # 変換・非 UI 依存パッケージ導入・検証を実行
   ```
   *（`dsh-agent.exe` GUI → **Harness** タブの **Import Desktop** からも実行できます。）*

### 4. 最初のタスクを委譲する（ローカル / LAN）
```powershell
# ローカル CLI モード
.\dsh-agent.exe ask --workspace "C:\path\to\repo" --detail final --effort low "ディレクトリ構成を要約してください。"

# LAN 経由の汎用 Skill ラッパー（OS 不問）
python .\integrations\caller-skill\scripts\delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_KEY" --task "添付ログのエラーを整理して要約してください" --file .\app.log
```

---

## テスト

すべてのテストは一時ディレクトリとスタブで完結し、実 GPU や既存設定を変更しません：
```powershell
python tests/harness_bridge.py
python tests/desktop_import.py
python tests/performance_regression.py
```

詳細なブリッジ技術仕様は [README-harness.txt](README-harness.txt) を参照してください。

---

## ライセンス（License）

本プロジェクトは **GNU General Public License v3.0（GPL-3.0）** の下で提供されています。詳細は [LICENSE](LICENSE) をご覧ください。
