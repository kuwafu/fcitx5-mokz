#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mokz {

// 数詞・助数詞および複数桁漢数字の解析・候補生成エンジン（Issue #10）。
// 外部辞書バイナリに依存せず、非数詞入力に対しては O(1) で早期リターンする。
class NumberConverter {
public:
    struct ParsedNumber {
        uint64_t value            = 0;
        bool     isArabicInput    = false; // 算用数字（半角・全角）由来か
        bool     hasLeadingZero   = false; // "007" のような先頭ゼロ付き数字列か
        int      digitCount       = 0;     // 算用数字入力時の桁数
        int      componentCount   = 0;     // かな数詞構成要素数（例: "いちまんごせんななひゃく" -> 4）
        int      unitCount        = 0;     // 十・百・千・万・億・兆 の出現数
        bool     explicitIchiSen  = false; // "いっせん" 明示入力か
    };

    struct ParsedNumeralWithCounter {
        ParsedNumber     number;
        std::string_view counterReading;
        bool             isWagoSpecial = false; // "ひとつ"〜"ここのつ", "ひとり", "ふたり" 等
    };

    // 純粋な数詞（算用数字列 または ひらがな数詞列）を解析する。
    // allowSingleShort=false の場合、単体の曖昧な1語数詞（"に","し","ご","く" 等）を抑制する。
    static bool parsePureNumber(std::string_view yomi, ParsedNumber& out, bool allowSingleShort = true) noexcept;

    // 複数桁の複合漢数字（例: "いちまんごせんななひゃく", "さんびゃくろくじゅうご", "にせんにじゅうろく"）かを判定する。
    // 文節統合（Viterbi 断片化防止）で使用し、通常語（"せん" 等）の誤統合を避ける。
    static bool parseMultiDigitKanjiCompound(std::string_view yomi, ParsedNumber& out) noexcept;

    // 数詞＋助数詞（例: "いちわ", "にわ", "さんわ", "1わ", "2わ", "3わ", "いちまんごせんななひゃくえん"）を解析する。
    static bool parseNumeralWithCounter(std::string_view yomi, ParsedNumeralWithCounter& out) noexcept;

    // 既知の助数詞読み（例: "わ", "ほん", "ひき", "えん" 等）かを O(log N) 判定する。
    static bool isKnownCounter(std::string_view counterYomi) noexcept;

    // 表層文字列が純粋な数詞表現（算用数字・全角数字・漢数字）かを判定する（文節結合判定用）。
    static bool isNumericSurface(std::string_view surface) noexcept;

    // 数値フォーマット関数群
    static std::string formatKanjiPositional(uint64_t value, bool explicitIchiSen = false);
    static std::string formatKanjiDigits(uint64_t value, int minDigits = 0);
    static std::string formatArabic(uint64_t value);
    static std::string formatArabicComma(uint64_t value);
    static std::string formatArabicWithLargeUnit(uint64_t value);
    static std::string formatFullWidthArabic(std::string_view asciiDigits);

    // 読みに対して数詞・数詞＋助数詞の変換候補を生成する（重複なし・優先順）。
    // 該当しない場合は outCandidates を空のまま false を返す。
    static bool generateCandidates(std::string_view yomi,
                                   std::vector<std::string>& outCandidates,
                                   bool& outIsPureMultiDigit,
                                   size_t maxCount = 12);

    // 文節の既定表記として採用すべき代表候補（複数桁漢数字・複合数詞＋助数詞など）を返す。
    // 通常の単語・単一桁では空文字列を返し、Viterbi の既定表記を尊重する。
    static std::string primarySurfaceForSegment(std::string_view yomi);
};

} // namespace mokz
