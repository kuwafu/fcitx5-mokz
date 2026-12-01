#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace mokz::platform {

// UTF-8 文字列からネイティブ filesystem::path を安全に構築する
// (Windows では UTF-8 -> UTF-16 変換を行い、ANSI コードページ依存の文字化けを防ぐ)
std::filesystem::path pathFromUtf8(std::string_view utf8Path);

// ユーザー学習データ保存先ディレクトリ
// Linux: $HOME/.local/share/fcitx5/mokz
// Windows: %LOCALAPPDATA%\Mokz
std::filesystem::path defaultUserDataDir();

// 既定のシステム辞書ディレクトリ
// Linux: /usr/share/fcitx5/mokz
// Windows: 実行ファイル隣接の data ディレクトリ
std::filesystem::path defaultSystemDataDir();

// 一時ファイルをターゲットへアトミック置換する
// Linux: rename(2) / Windows: MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
bool atomicReplaceFile(const std::filesystem::path& srcTemp,
                       const std::filesystem::path& dstTarget) noexcept;

// プロセス間・スレッド再入対応の排他ファイルロック
class ScopedFileLock {
public:
    explicit ScopedFileLock(const std::filesystem::path& lockPath);
    ~ScopedFileLock();

    ScopedFileLock(const ScopedFileLock&) = delete;
    ScopedFileLock& operator=(const ScopedFileLock&) = delete;

    bool isLocked() const noexcept { return counted_; }

private:
#if defined(_WIN32)
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
    bool acquired_ = false;
    bool counted_  = false;
};

} // namespace mokz::platform
