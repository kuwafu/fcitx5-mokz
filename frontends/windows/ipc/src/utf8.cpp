#include "mokz/ipc/utf8.hpp"

#include <cstddef>
#include <cstdint>

namespace mokz::ipc {

bool isValidUtf8(std::string_view s) noexcept {
    const auto* p   = reinterpret_cast<const std::uint8_t*>(s.data());
    const std::size_t n = s.size();
    std::size_t i = 0;

    while (i < n) {
        const std::uint8_t c = p[i];
        if (c == 0x00) return false;
        if (c < 0x80) {
            ++i;
            continue;
        }

        std::size_t   len   = 0;
        std::uint32_t cp    = 0;
        std::uint32_t minCp = 0;
        if ((c & 0xE0u) == 0xC0u) {
            len   = 2;
            cp    = c & 0x1Fu;
            minCp = 0x80;
        } else if ((c & 0xF0u) == 0xE0u) {
            len   = 3;
            cp    = c & 0x0Fu;
            minCp = 0x800;
        } else if ((c & 0xF8u) == 0xF0u) {
            len   = 4;
            cp    = c & 0x07u;
            minCp = 0x10000;
        } else {
            return false; // 継続バイト単独 / 0xF8 以上
        }

        if (len > n - i) return false;
        for (std::size_t k = 1; k < len; ++k) {
            const std::uint8_t cc = p[i + k];
            if ((cc & 0xC0u) != 0x80u) return false;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if (cp < minCp) return false;                    // 過剰長表現
        if (cp > 0x10FFFFu) return false;                // Unicode 範囲外
        if (cp >= 0xD800u && cp <= 0xDFFFu) return false; // サロゲート
        i += len;
    }
    return true;
}

} // namespace mokz::ipc
