#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace hp_ime {

class MappedFile {
public:
    MappedFile() noexcept = default;
    ~MappedFile() noexcept { close(); }

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    bool open(const std::filesystem::path& path, bool prefetch = false) noexcept;
    bool openUtf8(std::string_view utf8_path, bool prefetch = false) noexcept;
    void close() noexcept;

    const void* data() const noexcept { return data_; }
    size_t size() const noexcept { return size_; }
    bool isOpen() const noexcept { return data_ != nullptr && size_ > 0; }

private:
#if defined(_WIN32)
    void* file_handle_    = nullptr;
    void* mapping_handle_ = nullptr;
#else
    int fd_ = -1;
#endif
    void*  data_ = nullptr;
    size_t size_ = 0;
};

} // namespace hp_ime
