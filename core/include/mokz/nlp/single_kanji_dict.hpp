#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mokz {

// 組み込み単漢字変換辞書（Mozc single_kanji.tsv ベース、BSD 3-Clause License）。
// 外部辞書バイナリの有無に関わらず、音読み・訓読み・送り仮名除外語幹（例: "ちい"->"小", "うつく"->"美"）
// から単漢字候補を O(log N) 二分探索・ゼロヒープ確保で取得する。
class SingleKanjiDict {
public:
    // 完全一致する読みの単漢字列（UTF-8 で単漢字を連結した文字列）を返す。未登録時は空。
    static std::string_view lookupRaw(std::string_view yomi) noexcept;

    // 完全一致する読みの単漢字を先頭から最大 maxCount 件コールバックへ渡す。
    template <class Fn>
    static void forEachKanji(std::string_view yomi, size_t maxCount, Fn&& fn) {
        if (maxCount == 0 || yomi.empty()) return;
        const std::string_view raw = lookupRaw(yomi);
        if (raw.empty()) return;

        size_t emitted = 0;
        for (size_t i = 0; i < raw.size() && emitted < maxCount;) {
            const unsigned char c = static_cast<unsigned char>(raw[i]);
            size_t step = 1;
            if ((c & 0x80u) == 0u) step = 1;
            else if ((c & 0xE0u) == 0xC0u) step = 2;
            else if ((c & 0xF0u) == 0xE0u) step = 3;
            else if ((c & 0xF8u) == 0xF0u) step = 4;
            if (i + step > raw.size()) {
                step = raw.size() - i;
            }
            fn(raw.substr(i, step));
            i += step;
            ++emitted;
        }
    }

    static std::vector<std::string> lookup(std::string_view yomi, size_t maxCount = 200) {
        std::vector<std::string> out;
        forEachKanji(yomi, maxCount, [&](std::string_view k) {
            out.emplace_back(k);
        });
        return out;
    }

    static size_t readingCount() noexcept;
};

} // namespace mokz
