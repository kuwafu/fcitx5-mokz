#include "mokz/nlp/symbol_dict.hpp"

#include <algorithm>
#include <array>

namespace mokz {

namespace {

struct SymbolEntry {
    std::string_view        yomi;
    const std::string_view* items;
    size_t                  count;
    bool                    highPriority;
};

// 括弧類
constexpr std::string_view kKakko[] = {
    "「」", "『』", "（）", "【】", "〈〉", "《》", "〔〕", "［］", "｛｝", "()", "[]", "{}"
};
constexpr std::string_view kKagikakko[] = {
    "「」", "『』", "「", "」", "『", "』"
};
constexpr std::string_view kNijuuKagikakko[] = {
    "『』", "『", "』"
};
constexpr std::string_view kNijuuKakko[] = {
    "『』", "《》", "『", "』", "《", "》"
};
constexpr std::string_view kSumitsukiKakko[] = {
    "【】", "【", "】", "〖〗"
};
constexpr std::string_view kYamaKakko[] = {
    "〈〉", "《》", "〈", "〉", "《", "》", "<>"
};
constexpr std::string_view kNijuuYamaKakko[] = {
    "《》", "《", "》"
};
constexpr std::string_view kKikkouKakko[] = {
    "〔〕", "〔", "〕"
};
constexpr std::string_view kMaruKakko[] = {
    "（）", "()", "（", "）"
};
constexpr std::string_view kKakuKakko[] = {
    "［］", "[]", "【】", "［", "］"
};
constexpr std::string_view kNamiKakko[] = {
    "｛｝", "{}", "｛", "｝"
};
constexpr std::string_view kDaiKakko[] = {
    "［］", "｛｝", "【】", "[]", "{}"
};
constexpr std::string_view kShouKakko[] = {
    "（）", "()"
};
constexpr std::string_view kInyou[] = {
    "『』", "「」", "“”", "\"\"", "''"
};

// 直接記号キーからの展開
constexpr std::string_view kOpenKagi[] = {
    "「", "『", "【", "〈", "《", "〔", "（", "［", "｛", "["
};
constexpr std::string_view kCloseKagi[] = {
    "」", "』", "】", "〉", "》", "〕", "）", "］", "｝", "]"
};
constexpr std::string_view kNakaguroKey[] = {
    "・", "/", "／", "…", "‥", "•"
};
constexpr std::string_view kWaveKey[] = {
    "〜", "～", "~", "ー", "―", "‐"
};
constexpr std::string_view kPeriodKey[] = {
    "。", ".", "．"
};
constexpr std::string_view kCommaKey[] = {
    "、", ",", "，", "・"
};
constexpr std::string_view kQuestionKey[] = {
    "？", "?"
};
constexpr std::string_view kExclamationKey[] = {
    "！", "!"
};
constexpr std::string_view kChouonKey[] = {
    "ー", "―", "—", "‐", "-", "－", "〜", "～"
};

// 一般記号
constexpr std::string_view kKigou[] = {
    "※", "〒", "・", "…", "‥", "§", "¶", "†", "‡", "々", "〆", "〇",
    "♪", "★", "☆", "◎", "○", "●", "△", "□", "→", "←", "↑", "↓"
};
constexpr std::string_view kKome[] = {
    "※", "＊", "*"
};
constexpr std::string_view kYuubin[] = {
    "〒"
};
constexpr std::string_view kNakaguro[] = {
    "・", "•", "･"
};
constexpr std::string_view kTen[] = {
    "・", "…", "‥", "、", "。"
};
constexpr std::string_view kSanten[] = {
    "…", "‥", "・・・"
};
constexpr std::string_view kOnaji[] = {
    "々", "〃", "ゝ", "ゞ", "ヽ", "ヾ"
};
constexpr std::string_view kShime[] = {
    "〆"
};
constexpr std::string_view kNami[] = {
    "〜", "～", "~"
};
constexpr std::string_view kDash[] = {
    "—", "―", "‐", "-", "－", "ー"
};
constexpr std::string_view kYajirushi[] = {
    "→", "←", "↑", "↓", "↔", "⇒", "⇐", "⇔", "↗", "↘", "↙", "↖"
};
constexpr std::string_view kMigi[] = {
    "→", "⇒", "▶", "▷"
};
constexpr std::string_view kHidari[] = {
    "←", "⇐", "◀", "◁"
};
constexpr std::string_view kUe[] = {
    "↑", "⇑", "▲", "△"
};
constexpr std::string_view kShita[] = {
    "↓", "⇓", "▼", "▽"
};
constexpr std::string_view kMaru[] = {
    "○", "●", "◎", "〇", "◯"
};
constexpr std::string_view kBatsu[] = {
    "×", "✕", "✖"
};
constexpr std::string_view kSankaku[] = {
    "△", "▲", "▽", "▼"
};
constexpr std::string_view kShikaku[] = {
    "□", "■", "◇", "◆"
};
constexpr std::string_view kHishigata[] = {
    "◇", "◆", "♦"
};
constexpr std::string_view kHoshi[] = {
    "★", "☆", "※", "＊"
};
constexpr std::string_view kOnpu[] = {
    "♪", "♫", "♬", "♩", "♭", "♯"
};
constexpr std::string_view kHeart[] = {
    "♡", "♥"
};
constexpr std::string_view kCheck[] = {
    "✓", "✔", "☑"
};

// 数学・単位・通貨・商業記号
constexpr std::string_view kPlus[] = {"＋", "+", "±"};
constexpr std::string_view kMinus[] = {"－", "-", "−", "∓"};
constexpr std::string_view kPlusMinus[] = {"±", "∓"};
constexpr std::string_view kKakeru[] = {"×", "*", "＊"};
constexpr std::string_view kWaru[] = {"÷", "/", "／"};
constexpr std::string_view kEqual[] = {"＝", "=", "≠", "≒", "≡"};
constexpr std::string_view kFutougou[] = {"＜", "＞", "≦", "≧", "≪", "≫", "≠", "<", ">"};
constexpr std::string_view kMugen[] = {"∞"};
constexpr std::string_view kRoot[] = {"√"};
constexpr std::string_view kDo[] = {"°", "℃", "℉"};
constexpr std::string_view kPercent[] = {"％", "%", "‰"};
constexpr std::string_view kYen[] = {"￥", "¥"};
constexpr std::string_view kDollar[] = {"＄", "$"};
constexpr std::string_view kEuro[] = {"€"};
constexpr std::string_view kAtMark[] = {"＠", "@"};
constexpr std::string_view kSharp[] = {"＃", "#", "♯"};
constexpr std::string_view kAnd[] = {"＆", "&"};
constexpr std::string_view kCopyright[] = {"©"};
constexpr std::string_view kRegistered[] = {"®"};
constexpr std::string_view kTrademark[] = {"™"};
constexpr std::string_view kSection[] = {"§"};
constexpr std::string_view kParagraph[] = {"¶"};

constexpr std::string_view kMaru1[] = {"①"};
constexpr std::string_view kMaru2[] = {"②"};
constexpr std::string_view kMaru3[] = {"③"};
constexpr std::string_view kMaru4[] = {"④"};
constexpr std::string_view kMaru5[] = {"⑤"};
constexpr std::string_view kMaru6[] = {"⑥"};
constexpr std::string_view kMaru7[] = {"⑦"};
constexpr std::string_view kMaru8[] = {"⑧"};
constexpr std::string_view kMaru9[] = {"⑨"};
constexpr std::string_view kMaru10[] = {"⑩"};

template <size_t N>
constexpr SymbolEntry makeEntry(std::string_view yomi, const std::string_view (&arr)[N], bool highPriority) {
    return SymbolEntry{yomi, arr, N, highPriority};
}

constexpr auto makeSortedEntries() {
    auto arr = std::to_array<SymbolEntry>({
        // 括弧類（highPriority = true で括弧記号を1ページ目上位に配置）
        makeEntry("かっこ",             kKakko,          true),
        makeEntry("かぎかっこ",         kKagikakko,      true),
        makeEntry("にじゅうかぎかっこ", kNijuuKagikakko, true),
        makeEntry("にじゅうかっこ",     kNijuuKakko,     true),
        makeEntry("すみつきかっこ",     kSumitsukiKakko, true),
        makeEntry("やまかっこ",         kYamaKakko,      true),
        makeEntry("にじゅうやまかっこ", kNijuuYamaKakko, true),
        makeEntry("きっこうかっこ",     kKikkouKakko,    true),
        makeEntry("まるかっこ",         kMaruKakko,      true),
        makeEntry("かくかっこ",         kKakuKakko,      true),
        makeEntry("なみかっこ",         kNamiKakko,      true),
        makeEntry("ちゅうかっこ",       kNamiKakko,      true),
        makeEntry("だいかっこ",         kDaiKakko,       true),
        makeEntry("しょうかっこ",       kShouKakko,      true),
        makeEntry("いんよう",           kInyou,          false),

        // 直接記号キー展開
        makeEntry("「", kOpenKagi,       true),
        makeEntry("」", kCloseKagi,      true),
        makeEntry("・", kNakaguroKey,    true),
        makeEntry("〜", kWaveKey,        true),
        makeEntry("。", kPeriodKey,      true),
        makeEntry("、", kCommaKey,       true),
        makeEntry("？", kQuestionKey,    true),
        makeEntry("！", kExclamationKey, true),
        makeEntry("ー", kChouonKey,      true),

        // 一般記号
        makeEntry("きごう",           kKigou,     true),
        makeEntry("こめじるし",       kKome,      true),
        makeEntry("こめ",             kKome,      false),
        makeEntry("ゆうびんばんごう", kYuubin,    true),
        makeEntry("ゆうびん",         kYuubin,    false),
        makeEntry("なかぐろ",         kNakaguro,  true),
        makeEntry("なかてん",         kNakaguro,  true),
        makeEntry("てん",             kTen,       false),
        makeEntry("さんてん",         kSanten,    true),
        makeEntry("さんてんりーだー", kSanten,    true),
        makeEntry("てんてん",         kSanten,    true),
        makeEntry("おなじ",           kOnaji,     false),
        makeEntry("くりかえし",       kOnaji,     false),
        makeEntry("のま",             kOnaji,     true),
        makeEntry("しめ",             kShime,     false),
        makeEntry("なみ",             kNami,      false),
        makeEntry("から",             kNami,      false),
        makeEntry("だっしゅ",         kDash,      true),
        makeEntry("はいふん",         kDash,      true),
        makeEntry("ぼう",             kDash,      false),
        makeEntry("やじるし",         kYajirushi, true),
        makeEntry("みぎ",             kMigi,      false),
        makeEntry("ひだり",           kHidari,    false),
        makeEntry("うえ",             kUe,        false),
        makeEntry("した",             kShita,     false),
        makeEntry("まる",             kMaru,      false),
        makeEntry("ばつ",             kBatsu,     false),
        makeEntry("さんかく",         kSankaku,   false),
        makeEntry("しかく",           kShikaku,   false),
        makeEntry("ひしがた",         kHishigata, false),
        makeEntry("だいや",           kHishigata, false),
        makeEntry("ほし",             kHoshi,     false),
        makeEntry("おんぷ",           kOnpu,      true),
        makeEntry("はーと",           kHeart,     false),
        makeEntry("ちぇっく",         kCheck,     false),

        // 数学・単位・通貨・商業記号
        makeEntry("ぷらす",         kPlus,       false),
        makeEntry("まいなす",       kMinus,      false),
        makeEntry("ぷらすまいなす", kPlusMinus,  true),
        makeEntry("かける",         kKakeru,     false),
        makeEntry("わる",           kWaru,       false),
        makeEntry("いこーる",       kEqual,      false),
        makeEntry("ふとうごう",     kFutougou,   true),
        makeEntry("むげん",         kMugen,      false),
        makeEntry("るーと",         kRoot,       false),
        makeEntry("ど",             kDo,         false),
        makeEntry("ぱーせんと",     kPercent,    false),
        makeEntry("えん",           kYen,        false),
        makeEntry("どる",           kDollar,     false),
        makeEntry("ゆーろ",         kEuro,       false),
        makeEntry("あっと",         kAtMark,     false),
        makeEntry("あっとまーく",   kAtMark,     true),
        makeEntry("しゃーぷ",       kSharp,      false),
        makeEntry("あんど",         kAnd,        false),
        makeEntry("こぴーらいと",   kCopyright,  true),
        makeEntry("れじすたーど",   kRegistered, true),
        makeEntry("とれーどまーく", kTrademark,  true),
        makeEntry("せくしょん",     kSection,    false),
        makeEntry("ぱらぐらふ",     kParagraph,  false),

        // 丸数字
        makeEntry("まるいち",   kMaru1,  true),
        makeEntry("まるに",     kMaru2,  true),
        makeEntry("まるさん",   kMaru3,  true),
        makeEntry("まるよん",   kMaru4,  true),
        makeEntry("まるご",     kMaru5,  true),
        makeEntry("まるろく",   kMaru6,  true),
        makeEntry("まるなな",   kMaru7,  true),
        makeEntry("まるはち",   kMaru8,  true),
        makeEntry("まるきゅう", kMaru9,  true),
        makeEntry("まるじゅう", kMaru10, true),
    });

    for (size_t i = 1; i < arr.size(); ++i) {
        SymbolEntry key = arr[i];
        size_t j = i;
        while (j > 0 && key.yomi < arr[j - 1].yomi) {
            arr[j] = arr[j - 1];
            --j;
        }
        arr[j] = key;
    }
    return arr;
}

constexpr auto kSymbolEntries = makeSortedEntries();

} // namespace

SymbolDict::LookupView SymbolDict::lookupView(std::string_view yomi) noexcept {
    if (yomi.empty()) return {};
    auto it = std::lower_bound(
        kSymbolEntries.begin(), kSymbolEntries.end(), yomi,
        [](const SymbolEntry& e, std::string_view key) { return e.yomi < key; });
    if (it != kSymbolEntries.end() && it->yomi == yomi) {
        return LookupView{it->items, it->count, it->highPriority};
    }
    return {};
}

size_t SymbolDict::entryCount() noexcept {
    return kSymbolEntries.size();
}

} // namespace mokz
