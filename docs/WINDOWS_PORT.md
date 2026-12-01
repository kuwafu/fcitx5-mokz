# Mokz Windows (TSF) 移植 設計仕様・引き継ぎドキュメント

本ドキュメントは、`fcitx5-mokz` を Linux (Fcitx5) のビルド・動作互換性を維持したまま Windows (TSF) へ移植するための確定設計方針、Phase 0 完了内容、Phase 1〜3 ロードマップ、および Windows (MSVC) 環境でのビルド・検証手順をまとめた引き継ぎ資料です。

---

## 1. 確定アーキテクチャ方針

「作りやすさよりもバグらない堅牢さ」を最優先とし、以下を確定方針とします。

### 1.1 モノレポ構成・Linux 互換維持
- 現行リポジトリ内で共通コア `mokz_core`、Linux フロントエンド `frontends/fcitx5`、Windows フロントエンド `frontends/windows` を分離管理する。
- 既存の Linux ビルド出力先（`build/libmokz.so`）、`libmarisa` 静的リンク、ローカルパス非混入（`-ffile-prefix-map`）、`.deb` / Arch 配布スクリプトの互換性を全フェーズ通じて維持する。

### 1.2 Out-of-Process サーバー型アーキテクチャ
- 最初から **薄い TSF TIP DLL（`mokz_tsf_x64.dll` / `mokz_tsf_x86.dll`）＋ 常駐変換サーバー（`mokz_server.exe`, x64 のみ）＋ Named Pipe IPC** を採用する。
- 採用理由：ホストアプリとのメモリ・クラッシュ隔離、Windows 11 AppContainer 対応、単一プロセスでの学習履歴排他・整合性保証、32bit アプリ仮想空間圧迫回避。
- **TSF DLL のビルド原則**:
  - `mokz_core`・`hp_ime_static`・`marisa_static` には**一切リンクしない**（`mokz_ipc` と OS 標準 DLL のみリンク）。
  - **静的 CRT (`/MT`) ＋ Control Flow Guard (`/guard:cf`)** を必須とし、ホストアプリとの `vcruntime` 競合や AppContainer での外部 DLL ロード失敗を防ぐ。
  - **Loader Lock 回避要件（厳守）**: `DllMain` では `g_hInst` 保存と `DisableThreadLibraryCalls` のみを行い、IPC 接続・COM 初期化・スレッド生成・ファイル I/O・Direct2D 初期化などの重たい処理を一切実行しない。すべて `ITfTextInputProcessorEx::ActivateEx` 以降へ遅延させる。

### 1.3 辞書・モデルバイナリ互換
- 既存バイナリ（`dict.bin` 61.3 MB / `kenlm.binary` 9.6 MB / `reranker.bin` 513 KB、計約 71.5 MB）は固定幅リトルエンディアン構造のため、再ビルド不要で Windows へそのまま流用する（`connection.bin` は実行時未使用）。

### 1.4 Named Pipe IPC バイナリ規約＆セキュリティ設計

#### パイプ命名・同期オブジェクト
- Named Pipe: `\\.\pipe\mokz-ipc-v1-<SessionId>-<UserSidHash>`
- サーバー単一インスタンス Mutex: `Local\mokz-server-mutex-v1-<UserSidHash>`
- サーバー起動完了通知 Event: `Local\mokz-server-ready-v1-<UserSidHash>`

#### AppContainer 対応 SDDL ACL ＋ 二段認証
- 初回パイプ作成時に **`FILE_FLAG_FIRST_PIPE_INSTANCE`**（パイプハイジャック防止）、全インスタンスに **`PIPE_REJECT_REMOTE_CLIENTS`**・**`FILE_FLAG_OVERLAPPED`** を必須指定。
- SDDL 文字列:
  ```text
  D:P(A;;GA;;;<ServerUserSID>)(A;;0x0012019B;;;AC)(A;;0x0012019B;;;S-1-15-2-2)S:(ML;;NW;;;LW)
  ```
  - `D:P`: Protected DACL（継承遮断）。
  - 権限マスク **`0x0012019B`**（`FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_EA | FILE_WRITE_EA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | READ_CONTROL | SYNCHRONIZE`）を `AC` (`ALL APPLICATION PACKAGES`, `S-1-15-2-1`) および `S-1-15-2-2` (`ALL RESTRICTED APPLICATION PACKAGES`, Win11 LPAC) へ付与。**`FILE_CREATE_PIPE_INSTANCE (0x0004)` を明示除外**し、AppContainer 側からのパイプインスタンス乗っ取りを防止。
  - `S:(ML;;NW;;;LW)`: オブジェクト整合性レベルを Low (`LW`) に設定し、Low IL / AppContainer からの書き込みを許可しつつ Untrusted IL を遮断。
- **サーバー側二段認証**: クライアントは `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` で接続し、サーバーは接続直後に `ImpersonateNamedPipeClient` → `OpenThreadToken` → `RevertToSelf` で `TokenUser`（User SID）と `TokenSessionId` がサーバー自身と完全一致することを検証する（High IL 昇格アプリに対しても `ACCESS_DENIED` なく本人確認可能）。

#### バイナリフレーミング＆フェイルセーフ
- x86 DLL ↔ x64 Server 間の ABI 差を吸収するため、生構造体の `memcpy` を禁止し、固定幅リトルエンディアンの明示的 `BinaryWriter` / `BinaryReader` を用いる。文字列は全フィールド UTF-8（TSF 境界でのみ UTF-8 ↔ UTF-16 変換）。
- **固定フレームヘッダ（24 bytes）**:
  - `magic (u32 = 0x5A4B4F4D 'MOKZ')` / `protocol_version (u16 = 1)` / `msg_type (u16)` / `flags (u32)` / `payload_size (u32, 上限 256 KiB)` / `request_id (u64)`
- **メッセージ種別**: `PING`/`PONG`, `CREATE_SESSION`, `DESTROY_SESSION`, `TEST_KEY_EVENT`, `KEY_EVENT`, `SELECT_CANDIDATE`, `COMMIT_ACTION`, `SESSION_STATE_RESP`, `SHUTDOWN_SERVER`。
- **応答形式**: 状態ズレ防止のため毎回 `SessionOutput` の完全スナップショットを返却。
- **TSF 2 段階キー通知最適化**: DLL 側に最小ミラーフラグ（`has_composition`, `mode`, `candidate_visible`, `ime_open`）をキャッシュし、非対象キーは `OnTestKeyDown` で IPC なし即通過（`pfEaten = FALSE`）、対象キーのみ `OnKeyDown` で 1 往復 RPC。
- **厳格タイムアウト＆サーキットブレーカー**: クライアントはすべて `FILE_FLAG_OVERLAPPED` + `WaitForSingleObject`（接続 100 ms / RPC 150 ms）。タイムアウト時は `CancelIoEx` + `GetOverlappedResult(..., TRUE)` で未完了 I/O を回収後に切断し、進行中 Composition を安全に閉じて `DISCONNECTED`（直接入力パススルー）へ遷移。ホストアプリ UI スレッドを絶対に凍結させない。
- **サーバー起動**: 標準運用はログオン時タスク（Medium IL）常駐。Medium IL アプリからのパイプ不在時のみ信頼済みレジストリ絶対パスから指数バックオフ付きで起動（AppContainer 内では `CreateProcessW` を行わず再接続のみ）。

---

## 2. Phase 0 完了内容と検証結果

### 2.1 ディレクトリ構成・CMake ターゲット

```text
fcitx5-mokz/
├── CMakeLists.txt                       # ルート: OS/x64/x86 自動分岐
├── CMakePresets.json                    # linux-fcitx5-release / linux-asan / win-x64-release / win-x86-tsf-release
├── core/                                # 共通コア (mokz_core) — 純粋 C++20・Fcitx5/Win32 UI非依存
│   ├── CMakeLists.txt
│   ├── include/mokz/
│   │   ├── platform/                    # mapped_file.hpp, storage_paths.hpp
│   │   ├── input/                       # key_event.hpp, kana_utils.hpp, romaji_converter.hpp
│   │   ├── nlp/                         # pos_matrix.hpp, engine_workspace.hpp, viterbi.hpp
│   │   ├── storage/                     # decay_history.hpp, history_manager.hpp
│   │   ├── session/                     # candidate_builder.hpp, session_types.hpp, mokz_session.hpp
│   │   └── engine_runtime.hpp
│   └── src/
│       ├── platform/                    # storage_paths_posix.cpp / storage_paths_win32.cpp
│       ├── session/mokz_session.cpp
│       └── engine_runtime.cpp
├── frontends/
│   └── fcitx5/                          # Linux Fcitx5 薄いアダプタ (build/libmokz.so)
├── tests/                               # CTest 統合の単体・並列テスト (外部依存ゼロ)
├── third_party/
│   ├── marisa/                          # marisa_static (MSVC は局所 /W0)
│   └── hp-ime/                          # hp_ime_static (SIMD カーネル TU 分離 + ヒープ Workspace)
│       ├── CMakeLists.txt
│       ├── include/                     # dict_format.hpp, kenlm4_format.hpp, mapped_file.hpp, stage1_engine.hpp, reranker_engine.hpp 等
│       └── src/                         # mapped_file.cpp, reranker_engine.cpp, reranker_kernel_{scalar,avx2,avx512}.cpp
└── .github/workflows/ci.yml             # Linux 4 ディストロ + Windows MSVC x64 CI
```

### 2.2 完了した技術改修
1. **MSVC ビルド阻害要因の解消 (`third_party/hp-ime`)**:
   - `kenlm4_format.hpp` のゼロ長配列 `char padding[0]`（C2466）を削除し、`static_assert(sizeof(QuantCodebook) == 7168)` でバイナリ互換を固定。
   - `reranker_engine.cpp` の `__attribute__((target))` / `__builtin_cpu_supports()` を廃止し、`reranker_kernel_scalar.cpp` / `reranker_kernel_avx2.cpp` / `reranker_kernel_avx512.cpp` へ TU 分離（MSVC `/arch:AVX2`・`/arch:AVX512`、GCC/Clang `-mavx2 -mfma` 等をソース単位指定）。
   - CPU 機能検出を `__cpuidex` + `_xgetbv(0)`（OSXSAVE + XCR0 ビット検証込み）のクロスコンパイラ実装へ置換。
2. **スタックオーバーフロー対策＆スレッド安全化**:
   - `stage1_engine.hpp` の `buckets[121][96]`（約 363 KiB）・`arena_[8192]`（256 KiB）および `reranker_engine.cpp` の `p_cache[384][64]`（96 KiB）・`trie_arena_[384]`（約 418 KiB）をヒープ確保の `Stage1Workspace` / `RerankerWorkspace`（`EngineWorkspace`）へ分離。
   - 変換エンジン本体を完全 `const` 化＋バイナリロード時境界チェックを追加。
   - `HistoryManager` を `std::shared_mutex` 保護し、複数セッションからの同時読み書きに対応。
3. **OS 抽象化層 (`core/include/mokz/platform/`, `third_party/hp-ime/include/mapped_file.hpp`)**:
   - `MappedFile`: POSIX `mmap` / Win32 `CreateFileW` + `CreateFileMappingW` + `MapViewOfFile`（UTF-8→UTF-16 変換込み）。
   - `storage_paths`: Linux `$HOME/.local/share/fcitx5/mokz` / Windows `SHGetKnownFolderPath(FOLDERID_LocalAppData)` + UTF-16 `std::wstring`、アトミック置換（`rename` / `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`）、排他ファイルロック（`flock` / `LockFileEx`）。
4. **Fcitx5 依存分離・`MokzSession` 抽出**:
   - `kana_utils.hpp`, `candidate_builder.hpp` から `FcitxKey_*` を除去し `mokz::KeyCode` / `mokz::FnKey` へ置換。
   - `viterbi.hpp` の固定パス `/usr/share/fcitx5/mokz/` を `EngineRuntime` による引数注入へ変更し、未使用レガシー 5 ファイルを含む旧 `src/` を整理。
   - 全状態機械を `mokz::MokzSession` へ抽出し、`frontends/fcitx5/mokz_addon.cpp` を薄いアダプタ化。

### 2.3 Linux 検証結果（Phase 0 完了時点）

| 検証項目 | 結果 |
|---|---|
| GCC 16.2.1 Release (`libmokz.so` + `mokz_core` + CTest) | **警告 0 件・4/4 テスト全パス** |
| `libmokz.so` バイナリ検査 (`ldd` / `strings`) | `libmarisa` 静的リンク確認・ローカルパス非混入（`NO_PATH_LEAK`） |
| GCC `-Wstack-usage=8192`（`hp_ime_static` / `mokz_core`） | **警告 0 件**（全関数のスタックフレームが 8 KiB 未満） |
| Clang 22.1.8 + ASan + UBSan | **警告 0 件・4/4 テスト全パス**（メモリエラー・UB・リークなし） |
| Clang 22.1.8 + ThreadSanitizer (TSan) | **警告 0 件・4/4 テスト全パス**（16 スレッド並列変換＆履歴並列読み書きでデータ競合 0 件） |

---

## 3. Windows 環境（MSVC）での Phase 0 ビルド・テスト手順

Visual Studio 2022（C++ デスクトップ開発ワークロード + CMake）をインストールした Windows 10/11 (x64) 環境で以下を実行します。

### プリセットを使用する場合（Visual Studio 2022）
```powershell
git clone https://github.com/kuwafu/fcitx5-mokz.git
cd fcitx5-mokz
git checkout feat/windows-tsf-port

cmake --preset win-x64-release
cmake --build --preset win-x64-release
ctest --preset win-x64-release -V
```

### ジェネレータ自動選択でビルドする場合（VS バージョン非依存）
```powershell
cmake -B build-win64 -A x64 -DMOKZ_BUILD_CORE=ON -DMOKZ_BUILD_FCITX5=OFF -DMOKZ_BUILD_TESTS=ON
cmake --build build-win64 --config Release --parallel
ctest --test-dir build-win64 -C Release --output-on-failure -V
```

### 確認ポイント
- `marisa_static`, `hp_ime_static`, `mokz_core`, および以下 4 テストが警告ゼロでビルド＆全パスすること：
  1. `test_format_layout`: 構造体レイアウト互換、`MappedFile`、Scalar vs AVX2/AVX-512 数値一致
  2. `test_romaji_kana`: ローマ字・かな・F6〜F10・履歴永続化＆8 スレッド並列読み書き
  3. `test_mokz_session`: `MokzSession` 全状態遷移
  4. `test_viterbi_mt`: 合成 MARISA 辞書＋モデルによる 16 スレッド並列変換＆連文節操作

---

## 4. Phase 1 〜 Phase 3 詳細ロードマップ

### Phase 1: `mokz_server.exe` ＋ Named Pipe IPC ＋ CLI テストクライアント結合確認

- **詳細タスク**
  1. **`frontends/windows/ipc/` (`mokz_ipc`, x64 / x86 両対応・`mokz_core` 非依存)**:
     - 固定幅リトルエンディアン `BinaryWriter` / `BinaryReader`、24 byte フレームヘッダ、全メッセージ型、`SessionOutput` 完全スナップショットのシリアライズ。
     - `pipe_security`: SDDL 生成（Protected DACL、実行ユーザー SID + `AC` + `S-1-15-2-2`、権限マスク `0x0012019B` で `FILE_CREATE_PIPE_INSTANCE` 除外、Low IL SACL `S:(ML;;NW;;;LW)`）、サーバー側 `ImpersonateNamedPipeClient` + `OpenThreadToken` による `TokenUser` / `TokenSessionId` 一致検証。
     - `pipe_client`: `FILE_FLAG_OVERLAPPED` + `WaitForSingleObject` 厳格タイムアウト、`CancelIoEx` + `GetOverlappedResult(..., TRUE)` 安全回収、サーキットブレーカー、Medium IL 限定自動起動＆指数バックオフ。
     - `pipe_server`: `FILE_FLAG_FIRST_PIPE_INSTANCE` 初回検証、`PIPE_REJECT_REMOTE_CLIENTS`、マルチインスタンス接続受付。
  2. **`frontends/windows/server/` (`mokz_server.exe`, x64 ONLY, `/SUBSYSTEM:WINDOWS`)**:
     - Named Mutex 単一インスタンス保証＋Named Event 起動完了通知。
     - 辞書・モデル探索（実行ファイル隣接 `data/` 等）とロード、構造化エラーログ（`%LOCALAPPDATA%\Mokz\logs\`）。
     - `SessionManager`（64bit 乱数 `session_id` 発行、パイプ切断時即時破棄、アイドル TTL 回収、接続あたり上限）。
     - 共有 `HistoryManager`（`std::shared_mutex` 保護＋デバウンス自動保存＋`WM_ENDSESSION` / `SHUTDOWN_SERVER` 時フラッシュ）。
  3. **`frontends/windows/cli/` (`mokz_ipc_cli.exe`, x64 & x86 両ビルド)**:
     - 対話テストモード、x86 CLI → x64 Server 異ビット結合テスト、サーバー強制終了復旧テスト、破損フレーム耐性テスト、10 並列負荷テスト。

- **完了条件（DoD）**
  - x64 `mokz_server.exe` に対し、x64 版・x86 版双方の `mokz_ipc_cli.exe` から接続し、ローマ字入力→予測/連文節変換→文節伸縮→候補選択→確定→学習反映まで一貫動作する。
  - サーバーを `taskkill /F` で強制終了した際、クライアントが 200 ms 以内に切断を検知してハングせずフェイルセーフ遷移し、サーバー再起動後に自動復帰する。
  - 破損・過大サイズ・バージョン不一致フレーム送信でサーバーがクラッシュ・メモリリークしない。
  - 10 並列クライアント × 1,000 キーイベント連続送信でデッドロック・ハンドルリーク・履歴ファイル破損が発生しない。
  - 別ユーザーアカウントからのパイプ接続が ACL / トークン検証で確実に拒否される。

### Phase 2: TSF TIP DLL 最小実装 ＋ 基本候補ウィンドウでの実用入力確認

- **詳細タスク**
  1. **`frontends/windows/tsf/` (`mokz_tsf_x64.dll`, 静的 CRT `/MT`, `/guard:cf`)**:
     - **Loader Lock 厳守**: `DllMain` では `g_hInst` 保存と `DisableThreadLibraryCalls` のみ行い、IPC 接続・COM/D2D 初期化等はすべて `ITfTextInputProcessorEx::ActivateEx` 以降へ遅延。
     - 固有 GUID 群定義（CLSID / Profile GUID / DisplayAttribute GUID × 3）、`DllGetClassObject` / `DllCanUnloadNow` / `DllRegisterServer` / `DllUnregisterServer`（`ITfInputProcessorProfileMgr`, `ITfCategoryMgr` へのキーボード・ImmersiveSupport・DisplayAttributeProvider 登録）。
     - 全 COM エントリポイントに C++ 例外ファイアウォール設置。
  2. **`CTextService` & `ITfEditSession`**:
     - `ITfTextInputProcessorEx`, `ITfThreadMgrEventSink`, `ITfKeyEventSink`（ローカルキャッシュ最適化付き `OnTestKeyDown` + `OnKeyDown`）, `ITfCompositionSink`, `ITfDisplayAttributeProvider`, `ITfCompartmentEventSink`。
     - Win32 `VK_*` + `GetKeyboardState` / `ToUnicodeEx` → `mokz::ipc::KeyEvent`（JIS/US 配列・Shift+大文字対応）、半角/全角キーによる ON/OFF 切替と `GUID_COMPARTMENT_KEYBOARD_OPENCLOSE` 連動。
     - Composition の開始・更新・確定と DisplayAttribute（入力下線・フォーカス文節太線・非フォーカス文節細線）。
  3. **最小候補ウィンドウ**:
     - `WS_POPUP | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW`、`ITfContextView::GetTextExt()` キャレット追従＋境界クランプ、1〜9 キー・マウスクリック選択。

- **完了条件（DoD）**
  - `regsvr32 mokz_tsf_x64.dll` で登録でき、Windows 言語バーに Mokz が表示され、ON/OFF 切替できる。
  - `DllMain` 実行中に IPC や外部 DLL ロードを行わず、ホストプロセス起動時デッドロックが発生しない。
  - 64bit デスクトップアプリ（メモ帳・Chrome/Edge・VS Code・PowerShell）で全変換操作（ローマ字・Tab 予測・Space 連文節・Shift+左右文節伸縮・F6〜F10・数字/マウス選択・Enter・Esc・Backspace）が破綻なく動作する。
  - Alt+Tab やマウスクリックによるフォーカス移動時に未確定文字が適切に処理される。
  - 入力中に `mokz_server.exe` を強制終了してもホストアプリがクラッシュ・フリーズせず直接入力へフォールバックし、サーバー再起動後に復帰できる。

### Phase 3: x86 DLL 対応・AppContainer 検証・Direct2D UI 仕上げ・インストーラー整備

- **詳細タスク**
  1. **x86 TSF DLL 対応 (`mokz_tsf_x86.dll`)**: `win-x86-tsf-release` プリセットで `/MT` ビルドし `SysWOW64\regsvr32.exe` で Wow64 登録。32bit アプリ → x64 サーバー実機検証。
  2. **AppContainer / 昇格アプリ実機検証**: Win11 標準メモ帳（MSIX）・検索ボックス・設定（UWP）・Edge（LPAC）・管理者権限 PowerShell での入力・パイプ接続・候補ウィンドウ Z オーダー検証。ログオン時自動起動タスク整備。
  3. **Direct2D / DirectWrite UI 仕上げ**: Per-Monitor DPI v2 対応、ライト／ダークテーマ追従（`AppsUseLightTheme`）、Win11 角丸（`DWMWA_WINDOW_CORNER_PREFERENCE`）、ページインジケータ、ホバーハイライト、`D2DERR_RECREATE_TARGET` 復旧。
  4. **インストーラー＆CI 整備**: WiX Toolset v4 (`.msi`) による辞書（約 71.5 MB）＋ x64/x86 DLL ＋ サーバー一括導入・`SHUTDOWN_SERVER` 事前停止による安全アップグレード・クリーンアンインストール。Linux + Windows (x64/x86) CI 完成。

- **完了条件（DoD）**
  - 64bit Win32 / 32bit Win32 / Win11 AppContainer（新メモ帳・設定・検索・Edge）/ 管理者権限アプリの 4 カテゴリすべてで日本語入力・候補表示・確定・学習保存が安定動作する。
  - 異 DPI（例: 100% + 175%）混在マルチモニタ環境で候補ウィンドウの位置ズレ・ぼやけ・見切れが発生しない。
  - `.msi` での新規インストール → 利用 → 上書きアップグレード → アンインストール（残骸なし）が一貫して成功する。
  - 最終時点で Linux (Fcitx5) のビルド・全テストがグリーンを維持している。
