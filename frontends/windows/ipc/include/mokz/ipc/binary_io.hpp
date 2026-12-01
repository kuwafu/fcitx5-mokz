#pragma once

// 固定幅リトルエンディアンの明示的バイナリシリアライザ。
//
// x86 TSF DLL ↔ x64 mokz_server 間の ABI 差（size_t / ポインタ幅 / 構造体パディング /
// アラインメント）を完全に排除するため、生構造体の memcpy は一切行わず、
// すべてのフィールドを 1 バイトずつシフト演算で符号化・復号する（ホストのエンディアン非依存）。
//
// - BinaryWriter: 上限バイト数を超える書き込みは拒否し、以降は sticky な失敗状態になる。
// - BinaryReader: 読み取り境界・文字列長・配列長をすべて検証し、失敗時は sticky な失敗状態になる。
//   失敗後の読み取りはすべて false を返し、出力引数をゼロ値で埋める（未初期化値の伝播防止）。

#include "mokz/ipc/utf8.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mokz::ipc {

class BinaryWriter {
public:
    explicit BinaryWriter(std::size_t limitBytes) : limit_(limitBytes) {}

    BinaryWriter(const BinaryWriter&) = delete;
    BinaryWriter& operator=(const BinaryWriter&) = delete;
    BinaryWriter(BinaryWriter&&) noexcept = default;
    BinaryWriter& operator=(BinaryWriter&&) noexcept = default;

    void reserve(std::size_t n) { buf_.reserve(n < limit_ ? n : limit_); }

    void u8(std::uint8_t v) {
        if (!ensure(1)) return;
        buf_.push_back(v);
    }

    void u16(std::uint16_t v) {
        if (!ensure(2)) return;
        buf_.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        buf_.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    }

    void u32(std::uint32_t v) {
        if (!ensure(4)) return;
        for (int i = 0; i < 4; ++i) {
            buf_.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
        }
    }

    void u64(std::uint64_t v) {
        if (!ensure(8)) return;
        for (int i = 0; i < 8; ++i) {
            buf_.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
        }
    }

    void boolean(bool v) { u8(v ? 1u : 0u); }

    void bytes(const void* data, std::size_t n) {
        if (n == 0) return;
        if (data == nullptr) {
            ok_ = false;
            return;
        }
        if (!ensure(n)) return;
        const auto* p = static_cast<const std::uint8_t*>(data);
        buf_.insert(buf_.end(), p, p + n);
    }

    // u32 バイト長 + UTF-8 本体。maxBytes 超過・不正 UTF-8 は書き込み失敗とする。
    void string(std::string_view s, std::uint32_t maxBytes) {
        if (!ok_) return;
        if (s.size() > maxBytes || !isValidUtf8(s)) {
            ok_ = false;
            return;
        }
        if (!ensure(4 + s.size())) return;
        u32(static_cast<std::uint32_t>(s.size()));
        bytes(s.data(), s.size());
    }

    void fail() noexcept { ok_ = false; }

    bool ok() const noexcept { return ok_; }
    std::size_t size() const noexcept { return buf_.size(); }
    std::size_t limit() const noexcept { return limit_; }
    const std::vector<std::uint8_t>& data() const noexcept { return buf_; }
    std::vector<std::uint8_t> release() noexcept { return std::move(buf_); }

private:
    bool ensure(std::size_t n) {
        if (!ok_) return false;
        if (n > limit_ || buf_.size() > limit_ - n) {
            ok_ = false;
            return false;
        }
        return true;
    }

    std::vector<std::uint8_t> buf_;
    std::size_t               limit_;
    bool                      ok_ = true;
};

class BinaryReader {
public:
    BinaryReader(const std::uint8_t* data, std::size_t size) noexcept
        : data_(data), size_(data != nullptr ? size : 0) {}

    bool u8(std::uint8_t& out) noexcept {
        out = 0;
        if (!ensure(1)) return false;
        out = data_[pos_++];
        return true;
    }

    bool u16(std::uint16_t& out) noexcept {
        out = 0;
        if (!ensure(2)) return false;
        out = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(data_[pos_]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(data_[pos_ + 1]) << 8));
        pos_ += 2;
        return true;
    }

    bool u32(std::uint32_t& out) noexcept {
        out = 0;
        if (!ensure(4)) return false;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<std::uint32_t>(data_[pos_ + static_cast<std::size_t>(i)]) << (8 * i);
        }
        pos_ += 4;
        out = v;
        return true;
    }

    bool u64(std::uint64_t& out) noexcept {
        out = 0;
        if (!ensure(8)) return false;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<std::uint64_t>(data_[pos_ + static_cast<std::size_t>(i)]) << (8 * i);
        }
        pos_ += 8;
        out = v;
        return true;
    }

    // 0 / 1 以外の値は不正として拒否する（未定義 bool 値の伝播防止）
    bool boolean(bool& out) noexcept {
        out = false;
        std::uint8_t v = 0;
        if (!u8(v)) return false;
        if (v > 1) {
            ok_ = false;
            return false;
        }
        out = (v == 1);
        return true;
    }

    bool string(std::string& out, std::uint32_t maxBytes) {
        out.clear();
        std::uint32_t len = 0;
        if (!u32(len)) return false;
        if (len > maxBytes || len > remaining()) {
            ok_ = false;
            return false;
        }
        const auto* p = reinterpret_cast<const char*>(data_ + pos_);
        const std::string_view view(p, len);
        if (!isValidUtf8(view)) {
            ok_ = false;
            return false;
        }
        out.assign(view.data(), view.size());
        pos_ += len;
        return true;
    }

    // 配列要素数を読み取り、上限と「残りバイト数で最低限表現可能な要素数」の両方を検証する。
    // 巨大な要素数による事前 reserve / ループ DoS を防止する。
    bool arrayCount(std::uint32_t& out, std::uint32_t maxCount, std::size_t minElementBytes) noexcept {
        out = 0;
        std::uint32_t n = 0;
        if (!u32(n)) return false;
        if (n > maxCount) {
            ok_ = false;
            return false;
        }
        if (minElementBytes > 0 && static_cast<std::uint64_t>(n) * minElementBytes > remaining()) {
            ok_ = false;
            return false;
        }
        out = n;
        return true;
    }

    void fail() noexcept { ok_ = false; }

    bool ok() const noexcept { return ok_; }
    bool atEnd() const noexcept { return ok_ && pos_ == size_; }
    std::size_t position() const noexcept { return pos_; }
    std::size_t remaining() const noexcept { return size_ - pos_; }

private:
    bool ensure(std::size_t n) noexcept {
        if (!ok_) return false;
        if (n > size_ - pos_) {
            ok_ = false;
            return false;
        }
        return true;
    }

    const std::uint8_t* data_;
    std::size_t         size_;
    std::size_t         pos_ = 0;
    bool                ok_  = true;
};

} // namespace mokz::ipc
