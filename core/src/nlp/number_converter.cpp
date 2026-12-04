#include "mokz/nlp/number_converter.hpp"

#include <algorithm>
#include <array>
#include <unordered_set>

namespace mokz {

namespace {

struct CounterDef {
    std::string_view reading;
    std::array<std::string_view, 4> surfaces;
    uint8_t count;
    bool    allowSokuon; // いっ / ろっ / はっ / じゅっ / ひゃっ 接続を許容するか
    bool    allowYo;     // "よ" (=4) 接続を許容するか（よにん, よじ, よねん 等）
    bool    allowShi;    // "し" (=4) 接続を許容するか（しがつ 等）
    bool    allowKu;     // "く" (=9) 接続を許容するか（くがつ, くじ 等）
    bool    arabicOnly;  // 算用数字のみ接続を許容（例: "1つ", "2つ"）
};

constexpr std::array<CounterDef, 49> makeSortedCounters() {
    std::array<CounterDef, 49> arr = {{
        {"わ",       {"羽", "話", "輪", "把"}, 4, false, false, false, false, false},
        {"ば",       {"羽", "把", "場", ""},   3, false, false, false, false, false},
        {"ぱ",       {"羽", "把", "",   ""},   2, true,  false, false, false, false},
        {"ほん",     {"本", "",   "",   ""},   1, false, false, false, false, false},
        {"ぼん",     {"本", "",   "",   ""},   1, false, false, false, false, false},
        {"ぽん",     {"本", "",   "",   ""},   1, true,  false, false, false, false},
        {"ひき",     {"匹", "",   "",   ""},   1, false, false, false, false, false},
        {"びき",     {"匹", "",   "",   ""},   1, false, false, false, false, false},
        {"ぴき",     {"匹", "",   "",   ""},   1, true,  false, false, false, false},
        {"とう",     {"頭", "棟", "等", ""},   3, true,  false, false, false, false},
        {"まい",     {"枚", "",   "",   ""},   1, false, false, false, false, false},
        {"こ",       {"個", "戸", "",   ""},   2, true,  false, false, false, false},
        {"さつ",     {"冊", "",   "",   ""},   1, true,  false, false, false, false},
        {"だい",     {"台", "代", "題", ""},   3, false, false, false, false, false},
        {"かい",     {"回", "階", "",   ""},   2, true,  false, false, false, false},
        {"がい",     {"階", "",   "",   ""},   1, false, false, false, false, false},
        {"にん",     {"人", "",   "",   ""},   1, false, true,  false, true,  false},
        {"めい",     {"名", "",   "",   ""},   1, false, false, false, false, false},
        {"えん",     {"円", "",   "",   ""},   1, false, true,  false, false, false},
        {"ねん",     {"年", "",   "",   ""},   1, false, true,  false, true,  false},
        {"がつ",     {"月", "",   "",   ""},   1, false, false, true,  true,  false},
        {"かげつ",   {"ヶ月", "か月", "カ月", "箇月"}, 4, true, false, false, false, false},
        {"にち",     {"日", "",   "",   ""},   1, false, false, false, false, false},
        {"じ",       {"時", "字", "次", ""},   3, false, true,  false, true,  false},
        {"じかん",   {"時間", "", "",   ""},   1, false, true,  false, true,  false},
        {"ふん",     {"分", "",   "",   ""},   1, false, false, false, false, false},
        {"ぷん",     {"分", "",   "",   ""},   1, true,  false, false, false, false},
        {"びょう",   {"秒", "",   "",   ""},   1, false, false, false, false, false},
        {"しゅうかん",{"週間","", "",   ""},   1, true,  false, false, false, false},
        {"さい",     {"歳", "才", "",   ""},   2, true,  false, false, false, false},
        {"はい",     {"杯", "",   "",   ""},   1, false, false, false, false, false},
        {"ばい",     {"倍", "杯", "",   ""},   2, false, false, false, false, false},
        {"ぱい",     {"杯", "",   "",   ""},   1, true,  false, false, false, false},
        {"そく",     {"足", "",   "",   ""},   1, true,  false, false, false, false},
        {"ぞく",     {"足", "",   "",   ""},   1, false, false, false, false, false},
        {"ちゃく",   {"着", "",   "",   ""},   1, true,  false, false, false, false},
        {"けん",     {"件", "軒", "",   ""},   2, true,  false, false, false, false},
        {"げん",     {"軒", "",   "",   ""},   1, false, false, false, false, false},
        {"ばん",     {"番", "",   "",   ""},   1, false, false, false, false, false},
        {"ど",       {"度", "",   "",   ""},   1, false, false, false, false, false},
        {"わり",     {"割", "",   "",   ""},   1, false, true,  false, false, false},
        {"てん",     {"点", "",   "",   ""},   1, true,  false, false, false, false},
        {"しょう",   {"章", "勝", "",   ""},   2, true,  false, false, false, false},
        {"ぶ",       {"部", "",   "",   ""},   1, false, false, false, false, false},
        {"つう",     {"通", "",   "",   ""},   1, true,  false, false, false, false},
        {"せき",     {"隻", "席", "",   ""},   2, true,  false, false, false, false},
        {"りょう",   {"両", "",   "",   ""},   1, false, false, false, false, false},
        {"くみ",     {"組", "",   "",   ""},   1, true,  false, false, false, false},
        {"つ",       {"つ", "",   "",   ""},   1, false, false, false, false, true},
    }};
    for (size_t i = 1; i < arr.size(); ++i) {
        CounterDef key = arr[i];
        size_t j = i;
        while (j > 0 && key.reading < arr[j - 1].reading) {
            arr[j] = arr[j - 1];
            --j;
        }
        arr[j] = key;
    }
    return arr;
}

constexpr auto kCounters = makeSortedCounters();

const CounterDef* findCounter(std::string_view reading) noexcept {
    auto it = std::lower_bound(
        kCounters.begin(), kCounters.end(), reading,
        [](const CounterDef& def, std::string_view key) { return def.reading < key; });
    if (it != kCounters.end() && it->reading == reading) {
        return &(*it);
    }
    return nullptr;
}

struct WagoSpecialDef {
    std::string_view reading;
    uint64_t         value;
    std::string_view kanjiSurface;
    std::string_view arabicSurface;
};

constexpr std::array<WagoSpecialDef, 11> kWagoSpecials = {{
    {"ひとつ",   1, "一つ", "1つ"},
    {"ふたつ",   2, "二つ", "2つ"},
    {"みっつ",   3, "三つ", "3つ"},
    {"よっつ",   4, "四つ", "4つ"},
    {"いつつ",   5, "五つ", "5つ"},
    {"むっつ",   6, "六つ", "6つ"},
    {"ななつ",   7, "七つ", "7つ"},
    {"やっつ",   8, "八つ", "8つ"},
    {"ここのつ", 9, "九つ", "9つ"},
    {"ひとり",   1, "一人", "1人"},
    {"ふたり",   2, "二人", "2人"},
}};

const WagoSpecialDef* findWagoSpecial(std::string_view reading) noexcept {
    for (const auto& def : kWagoSpecials) {
        if (def.reading == reading) return &def;
    }
    return nullptr;
}

bool consumePrefix(std::string_view& s, std::string_view prefix) noexcept {
    if (s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0) {
        s.remove_prefix(prefix.size());
        return true;
    }
    return false;
}

// 算用数字（半角 0-9 または全角 ０-９）を先頭から解析する
bool parseArabicDigitsExact(std::string_view s, NumberConverter::ParsedNumber& out) noexcept {
    if (s.empty()) return false;
    uint64_t val = 0;
    int digits = 0;
    bool leadingZero = false;
    size_t i = 0;
    while (i < s.size()) {
        int d = -1;
        const unsigned char c0 = static_cast<unsigned char>(s[i]);
        if (c0 >= '0' && c0 <= '9') {
            d = c0 - '0';
            i += 1;
        } else if (c0 == 0xEF && i + 2 < s.size() &&
                   static_cast<unsigned char>(s[i + 1]) == 0xBC &&
                   static_cast<unsigned char>(s[i + 2]) >= 0x90 &&
                   static_cast<unsigned char>(s[i + 2]) <= 0x99) {
            d = static_cast<unsigned char>(s[i + 2]) - 0x90;
            i += 3;
        } else {
            return false;
        }
        if (digits == 0 && d == 0) leadingZero = true;
        if (digits >= 16) return false; // 最大16桁（千兆まで）
        val = val * 10ULL + static_cast<uint64_t>(d);
        ++digits;
    }
    if (digits == 0) return false;
    out = {};
    out.value          = val;
    out.isArabicInput  = true;
    out.hasLeadingZero = leadingZero && (digits > 1);
    out.digitCount     = digits;
    out.componentCount = digits;
    out.unitCount      = 0;
    return true;
}

// 1..9999 の 4桁ブロックをひらがなから解析する
// allowTrailingSokuon: 助数詞直前の促音便（いっ/ろっ/はっ/じゅっ/ひゃっ）を末尾のみ許可
bool parseKanaUnder10000(std::string_view& s,
                         uint64_t& outVal,
                         int& outComponents,
                         int& outUnits,
                         bool& outExplicitIchiSen,
                         bool allowTrailingSokuon,
                         bool allowShi,
                         bool allowKu,
                         bool allowYo) noexcept
{
    uint64_t total = 0;
    int components = 0;
    int units = 0;
    bool matchedAny = false;

    // 千の位 (1000..9000)
    {
        struct Entry { std::string_view p; uint64_t d; bool explicitIchi; };
        constexpr Entry kThousands[] = {
            {"きゅうせん", 9, false},
            {"はっせん",   8, false},
            {"ななせん",   7, false},
            {"しちせん",   7, false},
            {"ろくせん",   6, false},
            {"ごせん",     5, false},
            {"よんせん",   4, false},
            {"さんぜん",   3, false},
            {"にせん",     2, false},
            {"いっせん",   1, true},
            {"せん",       1, false},
        };
        for (const auto& e : kThousands) {
            if (consumePrefix(s, e.p)) {
                total += e.d * 1000ULL;
                ++components;
                ++units;
                if (e.explicitIchi) outExplicitIchiSen = true;
                matchedAny = true;
                break;
            }
        }
    }

    // 百の位 (100..900)
    {
        struct Entry { std::string_view p; uint64_t d; bool sokuonEnd; };
        constexpr Entry kHundreds[] = {
            {"きゅうひゃく", 9, false},
            {"はっぴゃく",   8, false},
            {"ななひゃく",   7, false},
            {"しちひゃく",   7, false},
            {"ろっぴゃく",   6, false},
            {"ごひゃく",     5, false},
            {"よんひゃく",   4, false},
            {"さんびゃく",   3, false},
            {"にひゃく",     2, false},
            {"いっぴゃく",   1, false},
            {"ひゃく",       1, false},
            {"ひゃっ",       1, true},
        };
        for (const auto& e : kHundreds) {
            if (e.sokuonEnd && !allowTrailingSokuon) continue;
            std::string_view probe = s;
            if (consumePrefix(probe, e.p)) {
                if (e.sokuonEnd && !probe.empty()) continue; // 促音便は末尾のみ
                s = probe;
                total += e.d * 100ULL;
                ++components;
                ++units;
                matchedAny = true;
                if (e.sokuonEnd) {
                    outVal = total;
                    outComponents += components;
                    outUnits += units;
                    return true;
                }
                break;
            }
        }
    }

    // 十の位 (10..90)
    {
        struct Entry { std::string_view p; uint64_t d; bool sokuonEnd; };
        constexpr Entry kTens[] = {
            {"きゅうじゅう", 9, false},
            {"きゅうじゅっ", 9, true},
            {"きゅうじっ",   9, true},
            {"くじゅう",     9, false},
            {"はちじゅう",   8, false},
            {"はちじゅっ",   8, true},
            {"はちじっ",     8, true},
            {"ななじゅう",   7, false},
            {"ななじゅっ",   7, true},
            {"しちじゅう",   7, false},
            {"ろくじゅう",   6, false},
            {"ろくじゅっ",   6, true},
            {"ごじゅう",     5, false},
            {"ごじゅっ",     5, true},
            {"よんじゅう",   4, false},
            {"よんじゅっ",   4, true},
            {"しじゅう",     4, false},
            {"さんじゅう",   3, false},
            {"さんじゅっ",   3, true},
            {"にじゅう",     2, false},
            {"にじゅっ",     2, true},
            {"じゅう",       1, false},
            {"じゅっ",       1, true},
            {"じっ",         1, true},
        };
        for (const auto& e : kTens) {
            if (e.sokuonEnd && !allowTrailingSokuon) continue;
            std::string_view probe = s;
            if (consumePrefix(probe, e.p)) {
                if (e.sokuonEnd && !probe.empty()) continue;
                s = probe;
                total += e.d * 10ULL;
                ++components;
                ++units;
                matchedAny = true;
                if (e.sokuonEnd) {
                    outVal = total;
                    outComponents += components;
                    outUnits += units;
                    return true;
                }
                break;
            }
        }
    }

    // 一の位 (1..9)
    {
        struct Entry { std::string_view p; uint64_t d; bool sokuonEnd; bool needsShi; bool needsKu; bool needsYo; };
        constexpr Entry kOnes[] = {
            {"きゅう", 9, false, false, false, false},
            {"はち",   8, false, false, false, false},
            {"なな",   7, false, false, false, false},
            {"しち",   7, false, false, false, false},
            {"ろく",   6, false, false, false, false},
            {"よん",   4, false, false, false, false},
            {"さん",   3, false, false, false, false},
            {"いち",   1, false, false, false, false},
            {"いっ",   1, true,  false, false, false},
            {"ろっ",   6, true,  false, false, false},
            {"はっ",   8, true,  false, false, false},
            {"ご",     5, false, false, false, false},
            {"に",     2, false, false, false, false},
            {"し",     4, false, true,  false, false},
            {"く",     9, false, false, true,  false},
            {"よ",     4, false, false, false, true},
        };
        for (const auto& e : kOnes) {
            if (e.sokuonEnd && !allowTrailingSokuon) continue;
            if (e.needsShi && !allowShi) continue;
            if (e.needsKu  && !allowKu)  continue;
            if (e.needsYo  && !allowYo)  continue;
            std::string_view probe = s;
            if (consumePrefix(probe, e.p)) {
                if (e.sokuonEnd && !probe.empty()) continue;
                s = probe;
                total += e.d;
                ++components;
                matchedAny = true;
                break;
            }
        }
    }

    if (!matchedAny) return false;
    outVal = total;
    outComponents += components;
    outUnits += units;
    return true;
}

bool parseKanaNumberExact(std::string_view yomi,
                          NumberConverter::ParsedNumber& out,
                          bool allowTrailingSokuon,
                          bool allowShi,
                          bool allowKu,
                          bool allowYo) noexcept
{
    if (yomi.empty()) return false;
    // 早期 O(1) フィルタ: UTF-8 ひらがな先頭バイトは 0xE3 のみ
    if (static_cast<unsigned char>(yomi[0]) != 0xE3) return false;

    if (yomi == "ぜろ" || yomi == "れい") {
        out = {};
        out.value = 0;
        out.componentCount = 1;
        return true;
    }

    std::string_view rem = yomi;
    uint64_t total = 0;
    int components = 0;
    int units = 0;
    bool explicitIchiSen = false;

    // 4桁大単位の順序制約: 兆 (3) > 億 (2) > 万 (1) > 基本 (0)
    int maxAllowedScale = 3;
    bool matchedAny = false;

    while (!rem.empty()) {
        uint64_t blockVal = 0;
        int blockComp = 0;
        int blockUnits = 0;
        std::string_view beforeBlock = rem;

        // 末尾の促音便は、大単位がつかない最終ブロックのみ許可したいが、
        // "いっちょう" / "はっちょう" のように兆の直前に促音が入るケースもあるため別途扱う。
        bool gotBlock = false;

        // 大単位の促音直前 ("いっちょう", "はっちょう", "じゅっちょう", "じっちょう")
        if (maxAllowedScale >= 3) {
            struct SpecialCho { std::string_view p; uint64_t v; int u; };
            constexpr SpecialCho kCho[] = {
                {"いっちょう",   1, 1},
                {"はっちょう",   8, 1},
                {"じゅっちょう", 10, 2},
                {"じっちょう",   10, 2},
            };
            for (const auto& sc : kCho) {
                if (consumePrefix(rem, sc.p)) {
                    total += sc.v * 1000000000000ULL;
                    components += 1;
                    units += sc.u;
                    maxAllowedScale = 2;
                    matchedAny = true;
                    gotBlock = true;
                    break;
                }
            }
            if (gotBlock) continue;
        }

        // 通常ブロック解析
        // ブロック直後に大単位 (ちょう/おく/まん) が続く可能性があるため、
        // まず促音なし版を試行し、残りが空なら allowTrailingSokuon 版も許容する。
        std::string_view afterBlock = beforeBlock;
        bool parsedNoSokuon = parseKanaUnder10000(
            afterBlock, blockVal, blockComp, blockUnits, explicitIchiSen,
            false, allowShi, allowKu, allowYo);

        if (!parsedNoSokuon && allowTrailingSokuon) {
            afterBlock = beforeBlock;
            blockVal = 0;
            blockComp = 0;
            blockUnits = 0;
            bool parsedSokuon = parseKanaUnder10000(
                afterBlock, blockVal, blockComp, blockUnits, explicitIchiSen,
                true, allowShi, allowKu, allowYo);
            if (parsedSokuon && afterBlock.empty()) {
                total += blockVal;
                components += blockComp;
                units += blockUnits;
                rem = afterBlock;
                matchedAny = true;
                break;
            }
        }

        if (!parsedNoSokuon) {
            return false;
        }

        rem = afterBlock;
        if (maxAllowedScale >= 3 && consumePrefix(rem, "ちょう")) {
            total += blockVal * 1000000000000ULL;
            components += blockComp;
            units += blockUnits + 1;
            maxAllowedScale = 2;
            matchedAny = true;
        } else if (maxAllowedScale >= 2 && consumePrefix(rem, "おく")) {
            total += blockVal * 100000000ULL;
            components += blockComp;
            units += blockUnits + 1;
            maxAllowedScale = 1;
            matchedAny = true;
        } else if (maxAllowedScale >= 1 && consumePrefix(rem, "まん")) {
            total += blockVal * 10000ULL;
            components += blockComp;
            units += blockUnits + 1;
            maxAllowedScale = 0;
            matchedAny = true;
        } else if (rem.empty()) {
            total += blockVal;
            components += blockComp;
            units += blockUnits;
            matchedAny = true;
            break;
        } else {
            return false;
        }
    }

    if (!matchedAny || !rem.empty()) return false;
    out = {};
    out.value           = total;
    out.isArabicInput   = false;
    out.componentCount  = components;
    out.unitCount       = units;
    out.explicitIchiSen = explicitIchiSen;
    return true;
}

std::string formatKanjiUnder10000(uint64_t n, bool forceIchiForSen) {
    static constexpr const char* kDigits[] = {
        "", "一", "二", "三", "四", "五", "六", "七", "八", "九"
    };
    std::string out;
    const uint64_t sen   = (n / 1000) % 10;
    const uint64_t hyaku = (n / 100) % 10;
    const uint64_t juu   = (n / 10) % 10;
    const uint64_t ichi  = n % 10;

    if (sen > 0) {
        if (sen > 1 || forceIchiForSen) out += kDigits[sen];
        out += "千";
    }
    if (hyaku > 0) {
        if (hyaku > 1) out += kDigits[hyaku];
        out += "百";
    }
    if (juu > 0) {
        if (juu > 1) out += kDigits[juu];
        out += "十";
    }
    if (ichi > 0) {
        out += kDigits[ichi];
    }
    return out;
}

} // namespace

bool NumberConverter::parsePureNumber(std::string_view yomi, ParsedNumber& out, bool allowSingleShort) noexcept {
    if (yomi.empty()) return false;

    // 算用数字（半角・全角）
    const unsigned char c0 = static_cast<unsigned char>(yomi[0]);
    if ((c0 >= '0' && c0 <= '9') || c0 == 0xEF) {
        return parseArabicDigitsExact(yomi, out);
    }

    // ひらがな数詞
    if (!parseKanaNumberExact(yomi, out, false, false, false, false)) {
        return false;
    }
    if (!allowSingleShort && out.unitCount == 0 && out.componentCount <= 1) {
        return false;
    }
    return true;
}

bool NumberConverter::parseMultiDigitKanjiCompound(std::string_view yomi, ParsedNumber& out) noexcept {
    if (yomi.empty()) return false;
    if (static_cast<unsigned char>(yomi[0]) != 0xE3) return false;
    if (!parseKanaNumberExact(yomi, out, false, false, false, false)) {
        return false;
    }
    // 2つ以上の位・単位を含む複合漢数字（例: "いちまんごせんななひゃく", "さんびゃくろくじゅうご",
    // "にせんにじゅうろく", "じゅうご" 等）のみ対象とし、単一語の "せん"(線) 等は除外する
    return (out.unitCount >= 2) || (out.unitCount >= 1 && out.componentCount >= 2);
}

bool NumberConverter::parseNumeralWithCounter(std::string_view yomi, ParsedNumeralWithCounter& out) noexcept {
    if (yomi.empty()) return false;

    // 1. 和語固有数詞 ("ひとつ"〜"ここのつ", "ひとり", "ふたり")
    if (static_cast<unsigned char>(yomi[0]) == 0xE3) {
        if (const auto* wago = findWagoSpecial(yomi)) {
            out = {};
            out.number.value          = wago->value;
            out.number.componentCount = 1;
            out.counterReading        = yomi;
            out.isWagoSpecial         = true;
            return true;
        }
    }

    // 2. 末尾から既知の助数詞に一致する最長サフィックスを探索
    const CounterDef* matchedDef = nullptr;
    std::string_view numPart;
    for (const auto& def : kCounters) {
        if (yomi.size() <= def.reading.size()) continue;
        if (yomi.compare(yomi.size() - def.reading.size(), def.reading.size(), def.reading) == 0) {
            if (!matchedDef || def.reading.size() > matchedDef->reading.size()) {
                const std::string_view candidateNum = yomi.substr(0, yomi.size() - def.reading.size());
                ParsedNumber parsed{};
                bool ok = false;
                const unsigned char c0 = static_cast<unsigned char>(candidateNum[0]);
                if ((c0 >= '0' && c0 <= '9') || c0 == 0xEF) {
                    ok = parseArabicDigitsExact(candidateNum, parsed);
                } else if (!def.arabicOnly) {
                    ok = parseKanaNumberExact(
                        candidateNum, parsed,
                        def.allowSokuon, def.allowShi, def.allowKu, def.allowYo);
                }
                if (ok) {
                    matchedDef = &def;
                    numPart = candidateNum;
                    out = {};
                    out.number         = parsed;
                    out.counterReading = def.reading;
                    out.isWagoSpecial  = false;
                }
            }
        }
    }
    return matchedDef != nullptr && !numPart.empty();
}

bool NumberConverter::isKnownCounter(std::string_view counterYomi) noexcept {
    return findCounter(counterYomi) != nullptr;
}

bool NumberConverter::isNumericSurface(std::string_view surface) noexcept {
    if (surface.empty()) return false;
    size_t i = 0;
    while (i < surface.size()) {
        const unsigned char c0 = static_cast<unsigned char>(surface[i]);
        if (c0 >= '0' && c0 <= '9') {
            i += 1;
            continue;
        }
        if (c0 == ',' && i > 0 && i + 1 < surface.size()) {
            i += 1;
            continue;
        }
        if (i + 2 < surface.size() && (c0 & 0xF0) == 0xE0) {
            const std::string_view ch = surface.substr(i, 3);
            const bool isFullDigit = (c0 == 0xEF &&
                                      static_cast<unsigned char>(surface[i + 1]) == 0xBC &&
                                      static_cast<unsigned char>(surface[i + 2]) >= 0x90 &&
                                      static_cast<unsigned char>(surface[i + 2]) <= 0x99);
            const bool isKanjiNum =
                (ch == "〇" || ch == "零" || ch == "一" || ch == "二" || ch == "三" ||
                 ch == "四" || ch == "五" || ch == "六" || ch == "七" || ch == "八" ||
                 ch == "九" || ch == "十" || ch == "百" || ch == "千" || ch == "万" ||
                 ch == "億" || ch == "兆" || ch == "壱" || ch == "弐" || ch == "参");
            if (isFullDigit || isKanjiNum) {
                i += 3;
                continue;
            }
        }
        return false;
    }
    return true;
}

std::string NumberConverter::formatKanjiPositional(uint64_t value, bool explicitIchiSen) {
    if (value == 0) return "零";
    std::string out;

    const uint64_t cho = (value / 1000000000000ULL) % 10000ULL;
    const uint64_t oku = (value / 100000000ULL) % 10000ULL;
    const uint64_t man = (value / 10000ULL) % 10000ULL;
    const uint64_t rem = value % 10000ULL;

    if (cho > 0) {
        out += formatKanjiUnder10000(cho, cho == 1000 || explicitIchiSen);
        out += "兆";
    }
    if (oku > 0) {
        out += formatKanjiUnder10000(oku, oku == 1000 || explicitIchiSen);
        out += "億";
    }
    if (man > 0) {
        out += formatKanjiUnder10000(man, man == 1000 || explicitIchiSen);
        out += "万";
    }
    if (rem > 0) {
        out += formatKanjiUnder10000(rem, explicitIchiSen);
    }
    return out;
}

std::string NumberConverter::formatKanjiDigits(uint64_t value, int minDigits) {
    static constexpr const char* kDigits[] = {
        "〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"
    };
    std::string ascii = std::to_string(value);
    if (minDigits > static_cast<int>(ascii.size())) {
        ascii.insert(0, static_cast<size_t>(minDigits) - ascii.size(), '0');
    }
    std::string out;
    out.reserve(ascii.size() * 3);
    for (char c : ascii) {
        if (c >= '0' && c <= '9') {
            out += kDigits[c - '0'];
        }
    }
    return out;
}

std::string NumberConverter::formatArabic(uint64_t value) {
    return std::to_string(value);
}

std::string NumberConverter::formatArabicComma(uint64_t value) {
    std::string s = std::to_string(value);
    if (s.size() <= 3) return s;
    std::string out;
    out.reserve(s.size() + s.size() / 3);
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && ((s.size() - i) % 3 == 0)) {
            out.push_back(',');
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string NumberConverter::formatArabicWithLargeUnit(uint64_t value) {
    if (value < 10000ULL) return std::to_string(value);
    std::string out;
    const uint64_t cho = (value / 1000000000000ULL) % 10000ULL;
    const uint64_t oku = (value / 100000000ULL) % 10000ULL;
    const uint64_t man = (value / 10000ULL) % 10000ULL;
    const uint64_t rem = value % 10000ULL;
    if (cho > 0) out += std::to_string(cho) + "兆";
    if (oku > 0) out += std::to_string(oku) + "億";
    if (man > 0) out += std::to_string(man) + "万";
    if (rem > 0) out += std::to_string(rem);
    return out;
}

std::string NumberConverter::formatFullWidthArabic(std::string_view asciiDigits) {
    std::string out;
    out.reserve(asciiDigits.size() * 3);
    for (char c : asciiDigits) {
        if (c >= '0' && c <= '9') {
            out.push_back(static_cast<char>(0xEF));
            out.push_back(static_cast<char>(0xBC));
            out.push_back(static_cast<char>(0x90 + (c - '0')));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool NumberConverter::generateCandidates(std::string_view yomi,
                                         std::vector<std::string>& outCandidates,
                                         bool& outIsPureMultiDigit,
                                         size_t maxCount)
{
    outCandidates.clear();
    outIsPureMultiDigit = false;
    if (yomi.empty() || maxCount == 0) return false;

    std::unordered_set<std::string> seen;
    seen.reserve(maxCount * 2);
    auto push = [&](std::string s) {
        if (outCandidates.size() >= maxCount) return;
        if (!s.empty() && seen.insert(s).second) {
            outCandidates.push_back(std::move(s));
        }
    };

    // 1. 純粋な数詞（算用数字列 または 複数桁漢数字・単位付き数詞）
    ParsedNumber pure{};
    if (parsePureNumber(yomi, pure, false)) {
        const std::string arabic = formatArabic(pure.value);
        if (pure.isArabicInput) {
            outIsPureMultiDigit = (pure.digitCount >= 2);
            if (pure.hasLeadingZero) {
                push(std::string(yomi));
                push(formatFullWidthArabic(yomi));
                push(formatKanjiDigits(pure.value, pure.digitCount));
                return !outCandidates.empty();
            }
            push(arabic);
            if (pure.value >= 1000ULL) {
                push(formatArabicComma(pure.value));
            }
            if (pure.value >= 10ULL || pure.digitCount == 1) {
                push(formatKanjiPositional(pure.value));
            }
            if (pure.value >= 10000ULL) {
                push(formatArabicWithLargeUnit(pure.value));
            }
            push(formatFullWidthArabic(arabic));
            if (pure.digitCount >= 2) {
                push(formatKanjiDigits(pure.value, pure.digitCount));
            }
            return !outCandidates.empty();
        }

        // ひらがな数詞（"いちまんごせんななひゃく", "さんびゃく", "にせんにじゅうろく" 等）
        if (pure.unitCount >= 1) {
            outIsPureMultiDigit = (pure.unitCount >= 2) || (pure.componentCount >= 2);
            push(formatKanjiPositional(pure.value, pure.explicitIchiSen));
            if (pure.explicitIchiSen) {
                push(formatKanjiPositional(pure.value, false));
            }
            push(arabic);
            if (pure.value >= 1000ULL) {
                push(formatArabicComma(pure.value));
            }
            if (pure.value >= 10000ULL) {
                push(formatArabicWithLargeUnit(pure.value));
            }
            push(formatFullWidthArabic(arabic));
            return !outCandidates.empty();
        }
    }

    // 2. 数詞＋助数詞（"いちわ", "にわ", "さんわ", "1わ", "2わ", "3わ", "いちまんごせんななひゃくえん" 等）
    ParsedNumeralWithCounter wc{};
    if (parseNumeralWithCounter(yomi, wc)) {
        if (wc.isWagoSpecial) {
            if (const auto* wago = findWagoSpecial(wc.counterReading)) {
                push(std::string(wago->kanjiSurface));
                push(std::string(wago->arabicSurface));
                return !outCandidates.empty();
            }
        }

        const CounterDef* def = findCounter(wc.counterReading);
        if (!def) return false;

        const std::string kanjiNum  = formatKanjiPositional(wc.number.value, wc.number.explicitIchiSen);
        const std::string arabicNum = formatArabic(wc.number.value);
        const bool hasComma         = wc.number.value >= 1000ULL;
        const std::string commaNum  = hasComma ? formatArabicComma(wc.number.value) : std::string{};
        const bool hasLargeUnit     = wc.number.value >= 10000ULL;
        const std::string mixedNum  = hasLargeUnit ? formatArabicWithLargeUnit(wc.number.value) : std::string{};

        for (uint8_t i = 0; i < def->count; ++i) {
            const std::string_view suf = def->surfaces[i];
            if (suf.empty()) continue;

            if (wc.number.isArabicInput) {
                // 算用数字入力（例: "1わ", "2わ", "3わ", "15700えん"）:
                // 算用数字＋助数詞 と 漢数字＋助数詞 の両方を上位に確実に含める
                if (hasComma) push(commaNum + std::string(suf));
                push(arabicNum + std::string(suf));
                push(kanjiNum + std::string(suf));
                if (hasLargeUnit) push(mixedNum + std::string(suf));
            } else {
                // ひらがな入力（例: "いちわ", "にわ", "さんわ", "いちまんごせんななひゃくえん"）:
                // 漢数字＋助数詞を最優先に、続けて算用数字＋助数詞を生成する
                push(kanjiNum + std::string(suf));
                push(arabicNum + std::string(suf));
                if (hasComma) push(commaNum + std::string(suf));
                if (hasLargeUnit) push(mixedNum + std::string(suf));
            }
        }
        return !outCandidates.empty();
    }

    return false;
}

std::string NumberConverter::primarySurfaceForSegment(std::string_view yomi) {
    ParsedNumber compound{};
    if (parseMultiDigitKanjiCompound(yomi, compound)) {
        return formatKanjiPositional(compound.value, compound.explicitIchiSen);
    }

    ParsedNumeralWithCounter wc{};
    if (parseNumeralWithCounter(yomi, wc) && !wc.isWagoSpecial) {
        if (!wc.number.isArabicInput &&
            ((wc.number.unitCount >= 2) || (wc.number.unitCount >= 1 && wc.number.componentCount >= 2))) {
            if (const CounterDef* def = findCounter(wc.counterReading); def && def->count > 0) {
                return formatKanjiPositional(wc.number.value, wc.number.explicitIchiSen) +
                       std::string(def->surfaces[0]);
            }
        }
    }
    return {};
}

} // namespace mokz
