#pragma once

// Windows Named Pipe マルチインスタンスサーバー:
// - 初回パイプ作成時に FILE_FLAG_FIRST_PIPE_INSTANCE を必須検証（パイプハイジャック防止）
// - 全インスタンスに PIPE_REJECT_REMOTE_CLIENTS / FILE_FLAG_OVERLAPPED / Protected DACL + Low IL SACL を適用
// - 初回 24 byte ヘッダ読取直後に ImpersonateNamedPipeClient + OpenThreadToken による二段認証を実行
// - 接続ごとのワーカースレッドで並列処理し、切断時に即座に onConnectionClosed を通知

#include "mokz/ipc/pipe_security.hpp"
#include "mokz/ipc/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)

namespace mokz::ipc {

// PipeServer と上位サーバーロジック（mokz_server）を疎結合にするハンドラ境界。
// mokz_ipc 自体は mokz_core に一切依存しない。
class IPipeRequestHandler {
public:
    virtual ~IPipeRequestHandler() = default;

    virtual void onConnectionOpened(std::uint64_t connectionId, const VerifiedClientInfo& client) {
        (void)connectionId;
        (void)client;
    }

    // パイプ切断・認証後の異常終了・サーバー停止時に必ず 1 回呼ばれる（セッション即時破棄トリガ）
    virtual void onConnectionClosed(std::uint64_t connectionId) = 0;

    // 1 フレームを処理し、返信フレームのバイナリ列を返す。
    // 空ベクタを返した場合は即座に接続を切断する。
    // outRequestShutdown を true にすると、応答送信後にサーバー停止コールバックを起動する。
    virtual std::vector<std::uint8_t> handleMessage(std::uint64_t connectionId,
                                                    const FrameHeader& header,
                                                    const std::vector<std::uint8_t>& payload,
                                                    bool& outRequestShutdown) = 0;
};

struct PipeServerConfig {
    std::uint32_t maxConnections       = 64;
    std::uint32_t initialAuthTimeoutMs = 5000;
    std::uint32_t frameTimeoutMs       = 2000;
    std::uint32_t pipeBufferSize       = 64u * 1024u;
    std::wstring  pipeNameOverride; // 空なら ProcessIdentity::pipeNameW() を使用

    std::function<void()> onShutdownRequested;
    // level: 0=DEBUG, 1=INFO, 2=WARN, 3=ERROR
    std::function<void(int level, std::string_view event, std::string_view detail)> logCallback;
};

class PipeServer {
public:
    explicit PipeServer(PipeServerConfig config = {});
    ~PipeServer() noexcept;

    PipeServer(const PipeServer&) = delete;
    PipeServer& operator=(const PipeServer&) = delete;

    // 認証コンテキスト取得 + SDDL 構築 + FILE_FLAG_FIRST_PIPE_INSTANCE 初回作成まで同期検証し、
    // 成功時に受付スレッドを起動する。呼び出し元はこの戻り値 true の直後に Ready Event を SetEvent できる。
    bool start(IPipeRequestHandler& handler, std::uint32_t* outWinError = nullptr);

    // 受付スレッドおよび全クライアントワーカースレッドを安全に停止・join する（冪等）
    void stop() noexcept;

    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    std::uint32_t activeConnections() const noexcept {
        return activeConnections_.load(std::memory_order_relaxed);
    }
    const ProcessIdentity& serverIdentity() const noexcept { return serverIdentity_; }
    const std::wstring& pipeName() const noexcept { return pipeNameW_; }

private:
    HANDLE createPipeInstance(bool isFirstInstance, DWORD* outWinError) noexcept;
    void   acceptLoop(HANDLE firstPipe);
    void   workerLoop(std::uint64_t connectionId, HANDLE pipeHandle);
    void   reapFinishedWorkers();
    void   log(int level, std::string_view event, std::string_view detail) const noexcept;

    PipeServerConfig       config_;
    IPipeRequestHandler*   handler_ = nullptr;
    ProcessIdentity        serverIdentity_;
    PipeSecurityAttributes pipeSecAttr_;
    std::wstring           pipeNameW_;

    HANDLE                 stopEvent_ = nullptr;
    std::atomic<bool>      running_{false};
    std::atomic<bool>      stopping_{false};
    std::atomic<std::uint32_t> activeConnections_{0};
    std::atomic<std::uint64_t> nextConnectionId_{1};

    std::thread acceptThread_;

    std::mutex                                     workersMutex_;
    std::unordered_map<std::uint64_t, std::thread> workers_;
    std::vector<std::uint64_t>                     finishedWorkerIds_;
};

} // namespace mokz::ipc

#endif // defined(_WIN32)
