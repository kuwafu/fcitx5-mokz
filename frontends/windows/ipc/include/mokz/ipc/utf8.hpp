#pragma once

#include <string_view>

namespace mokz::ipc {

// 厳格な UTF-8 検証（RFC 3629）。
// 過剰長表現・サロゲート (U+D800..U+DFFF)・U+10FFFF 超・途中切れシーケンスを拒否する。
// TSF 境界で UTF-16 へ変換する前段の防御として、IPC 上のすべての文字列に適用する。
// NUL (U+0000) は C 文字列 API との混用事故を避けるため拒否する。
bool isValidUtf8(std::string_view s) noexcept;

} // namespace mokz::ipc
