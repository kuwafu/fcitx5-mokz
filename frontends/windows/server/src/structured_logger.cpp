#include "mokz/server/structured_logger.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace mokz::server {

namespace {

std::uint32_t currentProcessId() noexcept {
#if defined(_WIN32)
    return static_cast<std::uint32_t>(::GetCurrentProcessId());
#else
    return static_cast<std::uint32_t>(::getpid());
#endif
}

std::string formatUtcTimestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms  = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t tt = system_clock::to_time_t(now);

    std::tm utcTm{};
#if defined(_WIN32)
    ::gmtime_s(&utcTm, &tt);
#else
    ::gmtime_r(&tt, &utcTm);
#endif

    char buf[64];
    std::snprintf(
        buf, sizeof(buf),
        "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
        utcTm.tm_year + 1900,
        utcTm.tm_mon + 1,
        utcTm.tm_mday,
        utcTm.tm_hour,
        utcTm.tm_min,
        utcTm.tm_sec,
        static_cast<int>(ms.count() < 0 ? 0 : ms.count()));
    return std::string(buf);
}

} // namespace

std::string_view StructuredLogger::levelName(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info:  return "INFO";
    case LogLevel::Warn:  return "WARN";
    case LogLevel::Error: return "ERROR";
    }
    return "INFO";
}

std::string StructuredLogger::escapeJson(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char hex[8];
                std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(c));
                out += hex;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

bool StructuredLogger::init(const std::filesystem::path& filePath,
                            LogLevel minLevel,
                            std::uint64_t maxFileBytes) noexcept {
    std::lock_guard lock(mutex_);
    filePath_.clear();
    enabled_      = false;
    minLevel_     = minLevel;
    maxFileBytes_ = maxFileBytes > 0 ? maxFileBytes : kDefaultMaxFileBytes;
    pid_          = currentProcessId();

    if (filePath.empty()) return false;

    try {
        std::error_code ec;
        if (filePath.has_parent_path()) {
            std::filesystem::create_directories(filePath.parent_path(), ec);
        }
        std::ofstream test(filePath, std::ios::binary | std::ios::app);
        if (!test.is_open()) return false;
        filePath_ = filePath;
        enabled_  = true;
        return true;
    } catch (...) {
        return false;
    }
}

void StructuredLogger::setMinLevel(LogLevel level) noexcept {
    std::lock_guard lock(mutex_);
    minLevel_ = level;
}

void StructuredLogger::rotateIfNeededLocked() noexcept {
    try {
        std::error_code ec;
        const auto sz = std::filesystem::file_size(filePath_, ec);
        if (ec || sz < maxFileBytes_) return;

        std::filesystem::path backup = filePath_;
        backup += ".1";
        std::filesystem::remove(backup, ec);
        std::filesystem::rename(filePath_, backup, ec);
    } catch (...) {}
}

void StructuredLogger::log(LogLevel level,
                           std::string_view event,
                           std::initializer_list<LogField> fields) noexcept {
    try {
        std::lock_guard lock(mutex_);
        if (!enabled_ || static_cast<int>(level) < static_cast<int>(minLevel_)) return;

        rotateIfNeededLocked();

        std::string line;
        line.reserve(160);
        line += "{\"ts\":\"";
        line += formatUtcTimestamp();
        line += "\",\"level\":\"";
        line += levelName(level);
        line += "\",\"pid\":";
        line += std::to_string(pid_);
        line += ",\"event\":\"";
        line += escapeJson(event);
        line += "\"";

        for (const auto& f : fields) {
            line += ",\"";
            line += escapeJson(f.key);
            line += "\":\"";
            line += escapeJson(f.value);
            line += "\"";
        }
        line += "}\n";

        std::ofstream out(filePath_, std::ios::binary | std::ios::app);
        if (out.is_open()) {
            out.write(line.data(), static_cast<std::streamsize>(line.size()));
            out.flush();
        }
    } catch (...) {}
}

void StructuredLogger::logSimple(LogLevel level, std::string_view event, std::string_view detail) noexcept {
    log(level, event, {{"detail", std::string(detail)}});
}

} // namespace mokz::server
