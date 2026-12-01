#include "mokz/platform/storage_paths.hpp"

#include <cstdlib>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace mokz::platform {

namespace {

int& lockDepth() noexcept {
    static thread_local int depth = 0;
    return depth;
}

} // namespace

std::filesystem::path pathFromUtf8(std::string_view utf8Path) {
    return std::filesystem::path(std::string(utf8Path));
}

std::filesystem::path defaultUserDataDir() {
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    return std::filesystem::path(home) / ".local" / "share" / "fcitx5" / "mokz";
}

std::filesystem::path defaultSystemDataDir() {
    return std::filesystem::path("/usr/share/fcitx5/mokz");
}

bool atomicReplaceFile(const std::filesystem::path& srcTemp,
                       const std::filesystem::path& dstTarget) noexcept {
    std::error_code ec;
    std::filesystem::rename(srcTemp, dstTarget, ec);
    return !ec;
}

ScopedFileLock::ScopedFileLock(const std::filesystem::path& lockPath)
    : fd_(-1), acquired_(false), counted_(false) {
    if (lockPath.empty()) return;

    std::error_code ec;
    if (lockPath.has_parent_path()) {
        std::filesystem::create_directories(lockPath.parent_path(), ec);
    }

    int& depth = lockDepth();
    if (depth == 0) {
        fd_ = ::open(lockPath.c_str(), O_CREAT | O_RDWR, 0644);
        if (fd_ >= 0) {
            if (::flock(fd_, LOCK_EX) == 0) {
                acquired_ = true;
            } else {
                ::close(fd_);
                fd_ = -1;
            }
        }
    }

    if (acquired_ || depth > 0) {
        counted_ = true;
        ++depth;
    }
}

ScopedFileLock::~ScopedFileLock() {
    if (counted_) {
        int& depth = lockDepth();
        if (depth > 0) --depth;
        if (acquired_ && depth == 0 && fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }
}

} // namespace mokz::platform
