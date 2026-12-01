#include "mokz/ipc/pipe_security.hpp"

#include <sddl.h>

#include <cstring>
#include <exception>
#include <utility>

namespace mokz::ipc {

// 設計仕様の権限マスク 0x0012019B が Win32 定数と完全一致し、
// FILE_CREATE_PIPE_INSTANCE (0x0004) が除外されていることをコンパイル時検証する。
static_assert(((FILE_GENERIC_READ | FILE_GENERIC_WRITE) & ~FILE_CREATE_PIPE_INSTANCE) ==
                  kPipeAppContainerAccessMask,
              "kPipeAppContainerAccessMask must equal (FILE_GENERIC_READ|FILE_GENERIC_WRITE) without FILE_CREATE_PIPE_INSTANCE");
static_assert((kPipeAppContainerAccessMask & FILE_CREATE_PIPE_INSTANCE) == 0,
              "FILE_CREATE_PIPE_INSTANCE must be excluded from AppContainer pipe mask");

namespace {

class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE h) noexcept : h_(h) {}
    ~UniqueHandle() noexcept { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    void reset(HANDLE h = nullptr) noexcept {
        if (h_ != nullptr && h_ != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h_);
        }
        h_ = h;
    }

    HANDLE get() const noexcept { return h_; }
    HANDLE* put() noexcept {
        reset();
        return &h_;
    }
    bool valid() const noexcept { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE h_ = nullptr;
};

class ImpersonationGuard {
public:
    explicit ImpersonationGuard(bool active) noexcept : active_(active) {}
    ~ImpersonationGuard() noexcept { revert(); }

    ImpersonationGuard(const ImpersonationGuard&) = delete;
    ImpersonationGuard& operator=(const ImpersonationGuard&) = delete;

    void revert() noexcept {
        if (active_) {
            active_ = false;
            // RevertToSelf 失敗はスレッドが別セキュリティコンテキストのまま実行を続ける致命状態のため即時停止
            if (!::RevertToSelf()) {
                std::terminate();
            }
        }
    }

private:
    bool active_ = false;
};

bool queryTokenBytes(HANDLE token, TOKEN_INFORMATION_CLASS infoClass,
                     std::vector<std::uint8_t>& outBuf, std::uint32_t* outWinError) {
    DWORD needed = 0;
    if (::GetTokenInformation(token, infoClass, nullptr, 0, &needed)) {
        outBuf.clear();
        return true;
    }
    const DWORD err = ::GetLastError();
    if (err != ERROR_INSUFFICIENT_BUFFER || needed == 0) {
        if (outWinError) *outWinError = err;
        return false;
    }
    outBuf.resize(needed);
    if (!::GetTokenInformation(token, infoClass, outBuf.data(), needed, &needed)) {
        if (outWinError) *outWinError = ::GetLastError();
        outBuf.clear();
        return false;
    }
    outBuf.resize(needed);
    return true;
}

bool queryTokenDword(HANDLE token, TOKEN_INFORMATION_CLASS infoClass,
                     DWORD& outVal, std::uint32_t* outWinError) {
    outVal = 0;
    DWORD returned = 0;
    if (!::GetTokenInformation(token, infoClass, &outVal, sizeof(outVal), &returned) ||
        returned != sizeof(outVal)) {
        if (outWinError) *outWinError = ::GetLastError();
        return false;
    }
    return true;
}

bool extractUserSid(HANDLE token, std::vector<std::uint8_t>& sidBytes,
                    std::string& sidString, std::uint32_t* outWinError) {
    sidBytes.clear();
    sidString.clear();

    std::vector<std::uint8_t> buf;
    if (!queryTokenBytes(token, TokenUser, buf, outWinError)) return false;
    if (buf.size() < sizeof(TOKEN_USER)) {
        if (outWinError) *outWinError = ERROR_INVALID_DATA;
        return false;
    }

    const auto* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
    if (tu->User.Sid == nullptr || !::IsValidSid(tu->User.Sid)) {
        if (outWinError) *outWinError = ERROR_INVALID_SID;
        return false;
    }

    const DWORD sidLen = ::GetLengthSid(tu->User.Sid);
    if (sidLen == 0) {
        if (outWinError) *outWinError = ERROR_INVALID_SID;
        return false;
    }

    sidBytes.resize(sidLen);
    if (!::CopySid(sidLen, sidBytes.data(), tu->User.Sid)) {
        if (outWinError) *outWinError = ::GetLastError();
        sidBytes.clear();
        return false;
    }

    LPSTR rawStr = nullptr;
    if (!::ConvertSidToStringSidA(tu->User.Sid, &rawStr) || rawStr == nullptr) {
        if (outWinError) *outWinError = ::GetLastError();
        sidBytes.clear();
        return false;
    }
    sidString.assign(rawStr);
    ::LocalFree(rawStr);

    if (!isValidSidString(sidString)) {
        if (outWinError) *outWinError = ERROR_INVALID_SID;
        sidBytes.clear();
        sidString.clear();
        return false;
    }
    return true;
}

std::uint32_t queryTokenIntegrityRid(HANDLE token) noexcept {
    std::vector<std::uint8_t> buf;
    if (!queryTokenBytes(token, TokenIntegrityLevel, buf, nullptr)) return 0;
    if (buf.size() < sizeof(TOKEN_MANDATORY_LABEL)) return 0;
    const auto* tml = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf.data());
    if (tml->Label.Sid == nullptr || !::IsValidSid(tml->Label.Sid)) return 0;
    const PUCHAR countPtr = ::GetSidSubAuthorityCount(tml->Label.Sid);
    if (countPtr == nullptr || *countPtr == 0) return 0;
    const PDWORD ridPtr = ::GetSidSubAuthority(tml->Label.Sid, static_cast<DWORD>(*countPtr - 1));
    return ridPtr != nullptr ? static_cast<std::uint32_t>(*ridPtr) : 0u;
}

bool queryTokenIsAppContainer(HANDLE token) noexcept {
    DWORD val = 0;
    if (!queryTokenDword(token, TokenIsAppContainer, val, nullptr)) {
        return false;
    }
    return val != 0;
}

} // namespace

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    const int written = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        wide.data(), needed);
    if (written != needed) return {};
    return wide;
}

std::string wideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int needed = ::WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    const int written = ::WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), static_cast<int>(wide.size()),
        utf8.data(), needed, nullptr, nullptr);
    if (written != needed) return {};
    return utf8;
}

std::wstring ProcessIdentity::pipeNameW() const {
    return utf8ToWide(formatPipeName(sessionId, userSidHash));
}

std::wstring ProcessIdentity::serverMutexNameW() const {
    return utf8ToWide(formatServerMutexName(userSidHash));
}

std::wstring ProcessIdentity::serverReadyEventNameW() const {
    return utf8ToWide(formatServerReadyEventName(userSidHash));
}

bool queryCurrentProcessIdentity(ProcessIdentity& out, std::uint32_t* outWinError) {
    out = ProcessIdentity{};
    if (outWinError) *outWinError = ERROR_SUCCESS;

    UniqueHandle token;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, token.put())) {
        if (outWinError) *outWinError = ::GetLastError();
        return false;
    }

    ProcessIdentity id;
    if (!extractUserSid(token.get(), id.userSidBytes, id.userSidString, outWinError)) {
        return false;
    }

    DWORD sessionId = 0;
    if (!queryTokenDword(token.get(), TokenSessionId, sessionId, outWinError)) {
        return false;
    }
    id.sessionId      = static_cast<std::uint32_t>(sessionId);
    id.userSidHash    = hashUserSid(id.userSidString);
    id.isAppContainer = queryTokenIsAppContainer(token.get());
    id.integrityRid   = queryTokenIntegrityRid(token.get());

    if (!isValidSidHash(id.userSidHash)) {
        if (outWinError) *outWinError = ERROR_INVALID_SID;
        return false;
    }

    out = std::move(id);
    return true;
}

PipeSecurityAttributes::~PipeSecurityAttributes() noexcept {
    reset();
}

PipeSecurityAttributes::PipeSecurityAttributes(PipeSecurityAttributes&& other) noexcept
    : sd_(std::exchange(other.sd_, nullptr)), sa_(other.sa_) {
    other.sa_ = SECURITY_ATTRIBUTES{};
    if (sd_ != nullptr) sa_.lpSecurityDescriptor = sd_;
}

PipeSecurityAttributes& PipeSecurityAttributes::operator=(PipeSecurityAttributes&& other) noexcept {
    if (this != &other) {
        reset();
        sd_       = std::exchange(other.sd_, nullptr);
        sa_       = other.sa_;
        other.sa_ = SECURITY_ATTRIBUTES{};
        if (sd_ != nullptr) sa_.lpSecurityDescriptor = sd_;
    }
    return *this;
}

void PipeSecurityAttributes::reset() noexcept {
    if (sd_ != nullptr) {
        ::LocalFree(sd_);
        sd_ = nullptr;
    }
    sa_ = SECURITY_ATTRIBUTES{};
}

bool PipeSecurityAttributes::initFromSddl(std::string_view sddl, std::uint32_t* outWinError) {
    reset();
    if (outWinError) *outWinError = ERROR_SUCCESS;
    if (sddl.empty()) {
        if (outWinError) *outWinError = ERROR_INVALID_PARAMETER;
        return false;
    }

    const std::wstring sddlW = utf8ToWide(sddl);
    if (sddlW.empty()) {
        if (outWinError) *outWinError = ERROR_INVALID_PARAMETER;
        return false;
    }

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddlW.c_str(), SDDL_REVISION_1, &sd, nullptr) || sd == nullptr) {
        if (outWinError) *outWinError = ::GetLastError();
        return false;
    }

    sd_                       = sd;
    sa_.nLength               = sizeof(SECURITY_ATTRIBUTES);
    sa_.lpSecurityDescriptor  = sd_;
    sa_.bInheritHandle        = FALSE;
    return true;
}

bool PipeSecurityAttributes::initForPipe(const ProcessIdentity& serverId, std::uint32_t* outWinError) {
    return initFromSddl(buildPipeSddl(serverId.userSidString), outWinError);
}

bool PipeSecurityAttributes::initForOwnerOnly(const ProcessIdentity& serverId, std::uint32_t* outWinError) {
    return initFromSddl(buildOwnerOnlySddl(serverId.userSidString), outWinError);
}

bool PipeSecurityAttributes::initForReadyEvent(const ProcessIdentity& serverId, std::uint32_t* outWinError) {
    return initFromSddl(buildReadyEventSddl(serverId.userSidString), outWinError);
}

bool verifyConnectedPipeClient(HANDLE pipeHandle,
                               const ProcessIdentity& expectedServerId,
                               VerifiedClientInfo* outInfo,
                               std::uint32_t* outWinError) {
    if (outInfo) *outInfo = VerifiedClientInfo{};
    if (outWinError) *outWinError = ERROR_SUCCESS;

    if (pipeHandle == nullptr || pipeHandle == INVALID_HANDLE_VALUE ||
        expectedServerId.userSidBytes.empty() ||
        !::IsValidSid(const_cast<std::uint8_t*>(expectedServerId.userSidBytes.data()))) {
        if (outWinError) *outWinError = ERROR_INVALID_PARAMETER;
        return false;
    }

    if (!::ImpersonateNamedPipeClient(pipeHandle)) {
        if (outWinError) *outWinError = ::GetLastError();
        return false;
    }

    UniqueHandle clientToken;
    DWORD openErr = ERROR_SUCCESS;
    {
        // 例外・早期リターン時でも必ず RevertToSelf されることを保証する
        ImpersonationGuard guard(true);
        // OpenAsSelf = TRUE: サーバー自身のトークンコンテキストでスレッドの
        // Identification トークンを開く（High IL / AppContainer 双方で ACCESS_DENIED を回避）
        if (!::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, clientToken.put())) {
            openErr = ::GetLastError();
        }
        guard.revert();
    }

    if (!clientToken.valid()) {
        if (outWinError) *outWinError = openErr != ERROR_SUCCESS ? openErr : ERROR_ACCESS_DENIED;
        return false;
    }

    std::vector<std::uint8_t> clientSidBytes;
    std::string               clientSidString;
    if (!extractUserSid(clientToken.get(), clientSidBytes, clientSidString, outWinError)) {
        return false;
    }

    if (!::EqualSid(clientSidBytes.data(),
                    const_cast<std::uint8_t*>(expectedServerId.userSidBytes.data()))) {
        if (outWinError) *outWinError = ERROR_ACCESS_DENIED;
        return false;
    }

    DWORD clientSessionId = 0;
    if (!queryTokenDword(clientToken.get(), TokenSessionId, clientSessionId, outWinError)) {
        return false;
    }
    if (static_cast<std::uint32_t>(clientSessionId) != expectedServerId.sessionId) {
        if (outWinError) *outWinError = ERROR_ACCESS_DENIED;
        return false;
    }

    if (outInfo) {
        ULONG pid = 0;
        if (::GetNamedPipeClientProcessId(pipeHandle, &pid)) {
            outInfo->clientPid = static_cast<std::uint32_t>(pid);
        }
        outInfo->sessionId      = static_cast<std::uint32_t>(clientSessionId);
        outInfo->userSidString  = std::move(clientSidString);
        outInfo->isAppContainer = queryTokenIsAppContainer(clientToken.get());
        outInfo->integrityRid   = queryTokenIntegrityRid(clientToken.get());
    }

    return true;
}

} // namespace mokz::ipc
