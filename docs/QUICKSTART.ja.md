# AgentsLocalOutsourcing — クイックスタート＆チュートリアル（日本語）

[README](../README.ja.md) | [English](QUICKSTART.en.md) | [简体中文](QUICKSTART.zh-CN.md) | [繁體中文](QUICKSTART.zh-TW.md) | **日本語**

> [!TIP]
> **人間向け・クイックスタート（すべてを始める前に）：**
> お使いの AI エージェント（Codex、Antigravity、Claude Code、Cursor など）を開き、こう伝えてください：
>
> `「https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing からローカル外注ワーカースキルをインストールしてデプロイして」`

このガイドでは、**AgentsLocalOutsourcing**（`dsh-agent.exe` + `dsh-desktop-import.exe`）の入手・ビルドから、DeepSeek Desktop 設定の CLI 自動変換、LAN 内デプロイとリモート呼び出し、そしてカスタム Skill 対応のあらゆるエージェントクライアントから最大 95% のトークンを削減する運用方法までを解説します。

---

## ステップ 0：GitHub ページで Star をクリック ⭐

ローカル GPU ワーカーを起動する前に、[**AgentsLocalOutsourcing の GitHub ページ**](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing) 右上の **⭐ Star** をクリックしておきましょう：
* **クラウドトークン消費 0**・**VRAM 消費 0**
* 今後のアップデート（`dsh-agent.exe` / `dsh-desktop-import.exe` の新機能）を見逃さずブックマーク
* ローカル LLM のモチベーションを最大値まで引き上げてから作業スタート！

---

## ステップ 1：ビルド済みバイナリの入手またはソースビルド

* **方法 A（最短）：** [GitHub Releases](https://github.com/KODAMA-TECHNOLOGY/AgentsLocalOutsourcing/releases/latest) から `AgentsLocalOutsourcing-v1.0.0-win-x64.zip`（または各 `.exe` 単体）をダウンロードして任意のフォルダへ展開します。
* **方法 B（ソースからビルド）：** MinGW-w64（`g++.exe`）を用意した状態で（例：`winget install BrechtSanders.WinLibs.POSIX.UCRT`）、リポジトリルートで以下を実行します：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

外部 DLL に依存しない 2 つの単一ファイル実行バイナリが揃います：
* `dsh-agent.exe` — メイン制御アプリ（CLI、OpenAI 互換 LAN HTTP サーバー `:1145`、Win32 GUI、KoboldCpp 管理）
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

---

## ステップ 4：ローカルでの動作確認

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

## ステップ 5：カスタム Skill 対応のあらゆるエージェントクライアントと連携

`integrations/caller-skill/` は標準の `SKILL.md`＋ゼロ依存 Python ラッパー（`delegate.py`）で構成されているため、**理論上、カスタム Skill（またはカスタム指示＋シェル／HTTP ツール）に対応するすべての AI エージェントクライアントで利用できます**：

* **Codex**：`integrations/caller-skill/SKILL.md` と `scripts/` を `%USERPROFILE%\.codex\skills\local-agent\` にコピー（または簡易版として `.\dsh-agent.exe codex-skill --install`）。
* **Antigravity**：`integrations/caller-skill/` を `%USERPROFILE%\.gemini\config\plugins\local-agent\` に配置。
* **Claude Code / Gemini CLI / OpenCode / Roo Code / Cline / Cursor / Windsurf**：`integrations/caller-skill/SKILL.md` を Skill またはルールファイル（`CLAUDE.md` / `GEMINI.md` / `.cursor/rules` / `AGENTS.md`）として組み込み、`delegate.py` を呼び出せるようにします。
* **独自エージェント**：`delegate.py` をツールとして実行するか、`http://<HOST>:1145/v1/chat/completions` へ直接接続します。

*(ローカル CLI モード時は `dsh-agent.exe` のフォルダを `PATH` に追加するか、環境変数 `LOCAL_AGENT_EXE` を設定してください。)*

---

## ステップ 6：LAN 内デプロイとマルチマシンからのリモート呼び出し

GPU を搭載した Windows マシン 1 台に `AgentsLocalOutsourcing` を立て、同一 LAN 上の **MacBook、軽量ノート PC、Linux マシン、開発コンテナなど複数端末**からタスクを外注できます：

### Windows GPU ホスト側での操作
1. LAN IPv4 アドレス一覧を確認：
   ```powershell
   .\dsh-agent.exe lan
   ```
2. API キー認証付きの HTTP サーバーを起動（`0.0.0.0:1145`）：
   ```powershell
   .\dsh-agent.exe serve --host 0.0.0.0 --port 1145 --api-key YOUR_STRONG_SECRET
   ```
   *(`0.0.0.0` にバインドする際はセキュリティ保護のため `--api-key` または `server.api_key` が必須です。`allow_no_auth_on_lan: true` を明示した場合のみ無認証を許可します。Windows ファイアウォールでプライベートネットワーク上の TCP `1145` 受信を許可してください。)*
3. *（任意）* LAN 内で他のローカルポートを中継したい場合は `.\dsh-agent.exe portmap` を使用します。

### LAN 上の別クライアント（macOS / Linux / Windows）からの呼び出し
1. **`delegate.py` 経由でリモート委譲**（クライアント側に GPU や Harness は不要）：
   ```bash
   python delegate.py --url "http://192.168.1.50:1145" --api-key "YOUR_STRONG_SECRET" \
     --file ./huge_dataset.csv \
     --task "不正な行をカウントし、先頭 5 件の行番号を報告して cleaned.csv を生成してください"
   ```
   環境変数 `LOCAL_AGENT_URL` と `LOCAL_AGENT_API_KEY` を設定しておくことも可能です。
2. **または HTTP / ファイル転送 API を直接利用（1 ファイル最大 64 MiB）**：
   ```powershell
   .\dsh-agent.exe files put .\data.bin data.bin --url http://192.168.1.50:1145
   .\dsh-agent.exe files get ".local-agent/outputs/task-xxx/result.bin" .\result.bin --url http://192.168.1.50:1145
   ```
   ```json
   POST http://192.168.1.50:1145/v1/chat/completions
   Headers: Authorization: Bearer YOUR_STRONG_SECRET   (または X-API-Key: YOUR_STRONG_SECRET)
   {
     "model": "local-agent",
     "messages": [{"role": "user", "content": "アップロードしたファイルを解析して"}],
     "files": [".local-agent/uploads/data.bin"],
     "reasoning_effort": "low",
     "stream": false
   }
   ```

---

## 低ビット量子化ローカルモデルを使う際のコツ

* **手順と範囲を具体的に指定する**：対象ファイル、`grep` パターン、変更許可範囲、完了条件を明確に書きます。数千行のファイルに対して「〜などを含め網羅的に」といった曖昧な指示を出すと探索ループが膨らみタイムアウトの原因になります。
* **並列実行を避け直列化する**：ローカルの単一モデル／GPU を取り合わないよう、タスクは 1 つずつ順番に委譲します（`:1145` サーバー経由も自動で直列キュー処理されます）。
* **基本は `--effort low --detail final`**：失敗原因を調べたい時だけ `--detail tools` に上げます。
* **必ずクラウド側で抜き打ち検証する**：`ok`、`error`、終了コードだけでなく、報告された行番号・diff・テスト結果を少量だけ直接確認した上でユーザーに回答してください。

---

## トラブルシューティング

* **`profile "desktop" is managed exclusively by the Electron application` が出る**：`harness.profile` に `desktop` が指定されています。`dsh-desktop-import.exe` で `local-agent-cli` などを生成して指定してください。
* **`LAN bind requires server.api_key` が出る**：`serve --host 0.0.0.0` に API キーが指定されていません。`--api-key <SECRET>` を渡すか `agent.config.json` に `server.api_key` を設定してください。
* **タスクがタイムアウトする**：大きなファイルに対する指示が広すぎた可能性が高いです。検索対象や行範囲を具体的に絞って 1 回だけ再試行してください。
* **ポート `5001` と `1145` の違い**：`5001` は KoboldCpp 用、`1145` は `dsh-agent.exe serve` 用です。なおローカルの `dsh-agent.exe ask` は `1145` サーバーを起動していなくても単体で動作します。
