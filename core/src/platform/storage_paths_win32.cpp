#include "mokz/platform/storage_paths.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <string>

namespace mokz::platform {

namespace {

int& lockDepth() noexcept {
    static thread_local int depth = 0;
    return depth;
}

} // namespace

std::filesystem::path pathFromUtf8(std::string_view utf8Path) {
    if (utf8Path.empty()) return {};
    const int wideLen = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8Path.data(), static_cast<int>(utf8Path.size()),
        nullptr, 0);
    if (wideLen <= 0) return {};
    std::wstring wide(static_cast<size_t>(wideLen), L'\0');
    const int written = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8Path.data(), static_cast<int>(utf8Path.size()),
        wide.data(), wideLen);
    if (written != wideLen) return {};
    return std::filesystem::path(std::move(wide));
}

std::filesystem::path defaultUserDataDir() {
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) &&
        localAppData != nullptr) {
        std::filesystem::path result(localAppData);
        ::CoTaskMemFree(localAppData);
        return result / L"Mokz";
    }
    return {};
}

std::filesystem::path defaultSystemDataDir() {
    std::wstring buf(32768, L'\0');
    const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) {
        return {};
    }
    buf.resize(len);
    std::filesystem::path exePath(std::move(buf));
    return exePath.parent_path() / L"data";
}

bool atomicReplaceFile(const std::filesystem::path& srcTemp,
                       const std::filesystem::path& dstTarget) noexcept {
    return ::MoveFileExW(
        srcTemp.c_str(),
        dstTarget.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

ScopedFileLock::ScopedFileLock(const std::filesystem::path& lockPath)
    : handle_(nullptr), acquired_(false), counted_(false) {
    if (lockPath.empty()) return;

    std::error_code ec;
    if (lockPath.has_parent_path()) {
        std::filesystem::create_directories(lockPath.parent_path(), ec);
    }

    int& depth = lockDepth();
    if (depth == 0) {
        HANDLE h = ::CreateFileW(
            lockPath.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            if (::LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, MAXDWORD, MAXDWORD, &ov) != 0) {
                handle_   = h;
                acquired_ = true;
            } else {
                ::CloseHandle(h);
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
        if (acquired_ && depth == 0 && handle_ != nullptr) {
            OVERLAPPED ov{};
            ::UnlockFileEx(static_cast<HANDLE>(handle_), 0, MAXDWORD, MAXDWORD, &ov);
            ::CloseHandle(static_cast<HANDLE>(handle_));
            handle_ = nullptr;
        }
    }
}

} // namespace mokz::platform
