#pragma once

// スレッド安全な構造化ログ出力（JSON Lines 形式 + サイズベースローテーション）。
// Windows では %LOCALAPPDATA%\Mokz\logs\mokz_server.log へ出力する。

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace mokz::server {

enum class LogLevel : int {
    Debug = 0,
    Info  = 1,
    Warn  = 2,
    Error = 3,
};

struct LogField {
    std::string_view key;
    std::string      value;
};

class StructuredLogger {
public:
    static constexpr std::uint64_t kDefaultMaxFileBytes = 4u * 1024u * 1024u; // 4 MiB

    StructuredLogger() = default;
    ~StructuredLogger() = default;

    StructuredLogger(const StructuredLogger&) = delete;
    StructuredLogger& operator=(const StructuredLogger&) = delete;

    // 出力ファイルパスを指定して初期化（親ディレクトリは自動作成）。空パスで無効化。
    bool init(const std::filesystem::path& filePath,
              LogLevel minLevel = LogLevel::Info,
              std::uint64_t maxFileBytes = kDefaultMaxFileBytes) noexcept;

    void setMinLevel(LogLevel level) noexcept;

    void log(LogLevel level,
             std::string_view event,
             std::initializer_list<LogField> fields = {}) noexcept;

    void logSimple(LogLevel level, std::string_view event, std::string_view detail) noexcept;

    static std::string escapeJson(std::string_view s);
    static std::string_view levelName(LogLevel level) noexcept;

private:
    void rotateIfNeededLocked() noexcept;

    std::mutex            mutex_;
    std::filesystem::path filePath_;
    LogLevel              minLevel_     = LogLevel::Info;
    std::uint64_t         maxFileBytes_ = kDefaultMaxFileBytes;
    std::uint32_t         pid_          = 0;
    bool                  enabled_      = false;
};

} // namespace mokz::server
