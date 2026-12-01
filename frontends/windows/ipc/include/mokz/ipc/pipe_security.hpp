#pragma once

// Windows Named Pipe セキュリティ層:
// - 実行プロセス自身の User SID / Session ID / AppContainer 判定 / Integrity Level 取得
// - Protected DACL (0x0012019B for AC + S-1-15-2-2) + Low IL SACL の SECURITY_ATTRIBUTES 生成
// - サーバー側二段認証: ImpersonateNamedPipeClient -> OpenThreadToken(OpenAsSelf=TRUE) -> RevertToSelf
//   により、接続クライアントの TokenUser (EqualSid) および TokenSessionId がサーバーと完全一致することを検証。

#include "mokz/ipc/pipe_names.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace mokz::ipc {

// 現在のプロセス（サーバーまたはクライアント）の認証コンテキスト
struct ProcessIdentity {
    std::string               userSidString; // 例: "S-1-5-21-..."
    std::string               userSidHash;   // SHA-256 先頭 16 桁 hex
    std::vector<std::uint8_t> userSidBytes;  // EqualSid 比較用の生 SID バイナリ
    std::uint32_t             sessionId      = 0;
    bool                      isAppContainer = false;
    std::uint32_t             integrityRid   = 0; // SECURITY_MANDATORY_*_RID

    // Medium IL ちょうどかつ AppContainer 外であるか（自動起動許可条件）
    bool isStrictMediumIL() const noexcept {
        return !isAppContainer && integrityRid == SECURITY_MANDATORY_MEDIUM_RID;
    }

    bool isMediumOrHigherNonAppContainer() const noexcept {
        return !isAppContainer && integrityRid >= SECURITY_MANDATORY_MEDIUM_RID;
    }

    std::wstring pipeNameW() const;
    std::wstring serverMutexNameW() const;
    std::wstring serverReadyEventNameW() const;
};

// UTF-8 <-> UTF-16 変換（厳格検証、失敗時は空文字列）
std::wstring utf8ToWide(std::string_view utf8);
std::string  wideToUtf8(std::wstring_view wide);

// 現プロセスのトークンから ProcessIdentity を取得する
bool queryCurrentProcessIdentity(ProcessIdentity& out, std::uint32_t* outWinError = nullptr);

// SDDL から生成した SECURITY_DESCRIPTOR を RAII 管理するラッパ
class PipeSecurityAttributes {
public:
    PipeSecurityAttributes() noexcept = default;
    ~PipeSecurityAttributes() noexcept;

    PipeSecurityAttributes(const PipeSecurityAttributes&) = delete;
    PipeSecurityAttributes& operator=(const PipeSecurityAttributes&) = delete;
    PipeSecurityAttributes(PipeSecurityAttributes&& other) noexcept;
    PipeSecurityAttributes& operator=(PipeSecurityAttributes&& other) noexcept;

    // 任意の SDDL 文字列から初期化
    bool initFromSddl(std::string_view sddl, std::uint32_t* outWinError = nullptr);

    // Named Pipe 用（Protected DACL + AC/LPAC 0x0012019B + Low IL SACL）
    bool initForPipe(const ProcessIdentity& serverId, std::uint32_t* outWinError = nullptr);

    // 単一インスタンス Mutex 用（同一ユーザーのみ GA）
    bool initForOwnerOnly(const ProcessIdentity& serverId, std::uint32_t* outWinError = nullptr);

    // 起動完了通知 Event 用（同一ユーザー GA + AC/LPAC SYNCHRONIZE + Low IL SACL）
    bool initForReadyEvent(const ProcessIdentity& serverId, std::uint32_t* outWinError = nullptr);

    void reset() noexcept;

    bool valid() const noexcept { return sd_ != nullptr; }
    SECURITY_ATTRIBUTES* get() noexcept { return sd_ != nullptr ? &sa_ : nullptr; }

private:
    PSECURITY_DESCRIPTOR sd_ = nullptr;
    SECURITY_ATTRIBUTES  sa_{};
};

// 二段認証を通過したクライアントのメタデータ（構造化ログ用）
struct VerifiedClientInfo {
    std::uint32_t clientPid      = 0;
    std::uint32_t sessionId      = 0;
    std::string   userSidString;
    bool          isAppContainer = false;
    std::uint32_t integrityRid   = 0;
};

// サーバー側二段認証:
//   ※ Win32 仕様上、ImpersonateNamedPipeClient はサーバー側で最低 1 回 ReadFile 完了後に呼び出す必要がある
//      （未読のまま呼ぶと ERROR_CANNOT_IMPERSONATE で失敗する）。
//   1. ImpersonateNamedPipeClient(pipeHandle)
//   2. OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE /*OpenAsSelf*/, &hClientToken)
//   3. 即座に RevertToSelf()（スコープガードで例外・早期リターン時も必ず復帰）
//   4. TokenUser を EqualSid で expectedServerId.userSidBytes と比較
//   5. TokenSessionId を expectedServerId.sessionId と比較
bool verifyConnectedPipeClient(HANDLE pipeHandle,
                               const ProcessIdentity& expectedServerId,
                               VerifiedClientInfo* outInfo = nullptr,
                               std::uint32_t* outWinError = nullptr);

} // namespace mokz::ipc

#endif // defined(_WIN32)
