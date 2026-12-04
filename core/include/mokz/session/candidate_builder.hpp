#pragma once

#include "mokz/engine_runtime.hpp"
#include "mokz/input/kana_utils.hpp"
#include "mokz/nlp/engine_workspace.hpp"
#include "mokz/nlp/single_kanji_dict.hpp"
#include "mokz/nlp/viterbi.hpp"
#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mokz {

class CandidateBuilder {
public:
    static constexpr size_t kMaxInputtingSuggestions = 50;
    static constexpr size_t kMaxConversionCandidates = 200;
    static constexpr size_t kExactFullDumpLimit      = 190;

    static void buildInputtingSuggestions(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        const std::string& evalYomi,
        const std::vector<std::string>& expandedPendingPrefixes,
        const std::string& rawInput,
        const std::set<int>& forcedBoundaries,
        std::vector<std::string>& outCandidates,
        std::vector<bool>& outIsWhole)
    {
        outCandidates.clear();
        outIsWhole.clear();

        const bool hasPending = !(expandedPendingPrefixes.empty() ||
                                  (expandedPendingPrefixes.size() == 1 && expandedPendingPrefixes[0].empty()));
        if (evalYomi.empty() && !hasPending) return;

        const auto& history = runtime.history();
        std::unordered_set<std::string> seen;
        seen.reserve(kMaxInputtingSuggestions * 2);

        auto pushCandidate = [&](const std::string& w) {
            if (outCandidates.size() >= kMaxInputtingSuggestions) return;
            if (!w.empty() && seen.insert(w).second) {
                outCandidates.push_back(w);
                outIsWhole.push_back(true);
            }
        };

        std::vector<std::string> searchPrefixes;
        if (!hasPending) {
            if (!evalYomi.empty()) {
                searchPrefixes.push_back(evalYomi);
            }
        } else {
            searchPrefixes.reserve(expandedPendingPrefixes.size());
            for (const auto& p : expandedPendingPrefixes) {
                if (!p.empty()) {
                    searchPrefixes.push_back(evalYomi + p);
                }
            }
            if (searchPrefixes.empty() && !evalYomi.empty()) {
                searchPrefixes.push_back(evalYomi);
            }
        }

        // 1. 最優先: 学習履歴（完全一致）
        for (const auto& prefix : searchPrefixes) {
            for (const auto& dw : history.getDecayExact(prefix)) {
                pushCandidate(dw);
            }
            for (const auto& cw : history.getCommitExact(prefix)) {
                pushCandidate(cw);
            }
        }

        // 2. 未確定ローマ字が無い場合はリアルタイム Viterbi + リランク上位候補を積む
        if (!hasPending && !evalYomi.empty()) {
            auto liveSegments = ViterbiEngine::convertToSegments(runtime, ws, evalYomi, forcedBoundaries);
            std::string fullViterbi;
            for (const auto& seg : liveSegments) {
                fullViterbi += seg.word;
            }
            if (!fullViterbi.empty()) {
                pushCandidate(fullViterbi);
            }

            if (runtime.enginesReady()) {
                std::vector<std::string> ranked;
                ViterbiEngine::rankTopCandidates(runtime, ws, evalYomi, 8, ranked);
                for (const auto& c : ranked) {
                    pushCandidate(c);
                }
            }
        } else if (hasPending && !evalYomi.empty()) {
            // 末尾 'n' の場合は "ん" を繋げたリアルタイム変換も候補に入れる
            for (const auto& p : expandedPendingPrefixes) {
                if (p == "ん") {
                    const std::string withN = evalYomi + "ん";
                    auto liveSegments = ViterbiEngine::convertToSegments(runtime, ws, withN, forcedBoundaries);
                    std::string fullViterbi;
                    for (const auto& seg : liveSegments) fullViterbi += seg.word;
                    if (!fullViterbi.empty()) pushCandidate(fullViterbi);
                    break;
                }
            }
        }

        // 3. 学習履歴（前方一致）
        for (const auto& prefix : searchPrefixes) {
            for (const auto& dw : history.getDecayPrefix(prefix)) {
                pushCandidate(dw);
            }
            for (const auto& cw : history.getCommitPrefix(prefix)) {
                pushCandidate(cw);
            }
        }

        // 4. MARISA-Trie 前方一致予測（1文字目未確定子音にも対応、最大 40〜50 件）
        if (runtime.enginesReady() && !searchPrefixes.empty() &&
            outCandidates.size() < kMaxInputtingSuggestions) {
            std::vector<hp_ime::PredictiveEntry> predEntries;
            runtime.stage1().predictiveSearch(searchPrefixes, kMaxInputtingSuggestions, predEntries);
            for (const auto& pe : predEntries) {
                pushCandidate(pe.surface);
                if (outCandidates.size() >= kMaxInputtingSuggestions) break;
            }
        }

        // 5. 確定済みひらがなのカタカナ／そのまま表記フォールバックおよび単漢字候補補完
        if (!hasPending && !evalYomi.empty()) {
            pushCandidate(KanaUtils::applyFnConversion(evalYomi, rawInput, FnKey::F7));
            pushCandidate(evalYomi);
            if (outCandidates.size() < kMaxInputtingSuggestions) {
                SingleKanjiDict::forEachKanji(evalYomi, 12, [&](std::string_view k) {
                    pushCandidate(std::string(k));
                });
            }
        }
    }

    static void buildConversionCandidatesDynamic(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        const std::string& currentPreedit,
        const std::string& rawInput,
        const std::vector<ViterbiSegment>& currentSegments,
        int focusedSegmentIndex,
        bool segmentEdited,
        std::vector<std::string>& outCandidates,
        std::vector<int>& outCandidateCharLengths,
        std::vector<bool>& outIsWhole)
    {
        (void)currentPreedit;
        (void)rawInput;
        outCandidates.clear();
        outCandidateCharLengths.clear();
        outIsWhole.clear();
        if (currentSegments.empty()) return;

        if (focusedSegmentIndex < 0 || focusedSegmentIndex >= static_cast<int>(currentSegments.size())) {
            return;
        }

        const auto& activeSeg  = currentSegments[static_cast<size_t>(focusedSegmentIndex)];
        const bool segIsWhole  = (currentSegments.size() <= 1);
        const int  segLen      = std::max(1, activeSeg.endChar - activeSeg.startChar);

        std::unordered_set<std::string> seen;
        seen.reserve(kMaxConversionCandidates * 2);

        auto pushCandidate = [&](const std::string& w) {
            if (outCandidates.size() >= kMaxConversionCandidates) return;
            if (!w.empty() && seen.insert(w).second) {
                outCandidates.push_back(w);
                outCandidateCharLengths.push_back(segLen);
                outIsWhole.push_back(segIsWhole);
            }
        };

        // 1. 現在アクティブな文節の最良候補
        pushCandidate(activeSeg.word);

        // 2. 学習履歴（完全一致）
        const auto& history = runtime.history();
        for (const auto& dw : history.getDecayExact(activeSeg.yomi)) {
            pushCandidate(dw);
        }
        for (const auto& cw : history.getCommitExact(activeSeg.yomi)) {
            pushCandidate(cw);
        }

        const std::string& suffixWord = activeSeg.suffixWord;
        const std::string& stemYomi   = activeSeg.stemYomi.empty() ? activeSeg.yomi : activeSeg.stemYomi;
        if (!suffixWord.empty() && stemYomi != activeSeg.yomi) {
            for (const auto& dw : history.getDecayExact(stemYomi)) {
                pushCandidate(dw + suffixWord);
            }
            for (const auto& cw : history.getCommitExact(stemYomi)) {
                pushCandidate(cw + suffixWord);
            }
        }

        // 3. 句読点・記号トークン専用候補
        if (KanaUtils::countUtf8Chars(activeSeg.yomi) == 1) {
            size_t pos = 0;
            const uint32_t cp = KanaUtils::decodeUtf8(activeSeg.yomi, pos);
            if (KanaUtils::isJapanesePunctuationOrSymbol(cp)) {
                pushCandidate(activeSeg.yomi);
                if (activeSeg.yomi == "。") pushCandidate(".");
                else if (activeSeg.yomi == "、") pushCandidate(",");
                else if (activeSeg.yomi == "？") pushCandidate("?");
                else if (activeSeg.yomi == "！") pushCandidate("!");
                else if (activeSeg.yomi == "・") pushCandidate("/");
                else if (activeSeg.yomi == "〜") pushCandidate("~");
                return;
            }
        }

        // 4. ASCII トークン専用候補
        bool isPureAscii = !activeSeg.yomi.empty();
        for (unsigned char c : activeSeg.yomi) {
            if (c >= 0x80) {
                isPureAscii = false;
                break;
            }
        }
        if (isPureAscii) {
            pushCandidate(activeSeg.yomi);
            pushCandidate(KanaUtils::applyFnConversion(activeSeg.yomi, activeSeg.yomi, FnKey::F9));
            return;
        }

        // 5. N-best 上位分割パス候補（Viterbi + KenLM + Reranker）
        if (runtime.enginesReady()) {
            std::vector<std::string> nbestFull;
            ViterbiEngine::rankTopCandidates(runtime, ws, activeSeg.yomi, 12, nbestFull);
            size_t pushedNbest = 0;
            for (const auto& c : nbestFull) {
                pushCandidate(c);
                if (++pushedNbest >= 8) break;
            }

            if (!suffixWord.empty() && stemYomi != activeSeg.yomi) {
                std::vector<std::string> nbestStem;
                ViterbiEngine::rankTopCandidates(runtime, ws, stemYomi, 8, nbestStem);
                for (std::string c : nbestStem) {
                    if (c.size() < suffixWord.size() ||
                        c.compare(c.size() - suffixWord.size(), suffixWord.size(), suffixWord) != 0) {
                        c += suffixWord;
                    }
                    pushCandidate(c);
                }
            }

            // 6. 単漢字・単一単語変換時の「辞書大放出（Exact Trie Full-Dump）」特別枠
            //    連文節変換時は発動させずレイテンシを維持する。
            if (currentSegments.size() == 1 && segLen >= 1 && segLen <= 6) {
                std::vector<hp_ime::ExactTokenEntry> exactEntries;
                runtime.stage1().exactLookupTokens(activeSeg.yomi, kExactFullDumpLimit, exactEntries);
                for (const auto& entry : exactEntries) {
                    pushCandidate(entry.surface);
                }
            }
        }

        // 7. ひらがな・カタカナ表記フォールバック（大量の単漢字候補に押し出されないよう先に配置）
        pushCandidate(activeSeg.yomi);
        pushCandidate(KanaUtils::applyFnConversion(activeSeg.yomi, "", FnKey::F7));

        // 8. 単漢字変換候補（Issue #7: 組み込み SingleKanjiDict から音訓・語幹単漢字を展開）
        //    - 単一文節変換または文節伸縮編集時は全候補を展開（最大 kMaxConversionCandidates まで）
        //    - 連文節変換の初期フォーカス時はコンパクト枠（最大 24 件）で応答性・一覧性を両立
        {
            const size_t singleKanjiLimit =
                (currentSegments.size() == 1 || segmentEdited)
                    ? kMaxConversionCandidates
                    : 24;
            SingleKanjiDict::forEachKanji(activeSeg.yomi, singleKanjiLimit, [&](std::string_view k) {
                pushCandidate(std::string(k));
            });

            // 助詞・助動詞付き文節（例: "きを" -> stemYomi="き", suffixWord="を"）の語幹単漢字候補も補完
            if (!suffixWord.empty() && stemYomi != activeSeg.yomi) {
                const size_t stemLimit =
                    (currentSegments.size() == 1 || segmentEdited) ? 32 : 12;
                SingleKanjiDict::forEachKanji(stemYomi, stemLimit, [&](std::string_view k) {
                    std::string combined;
                    combined.reserve(k.size() + suffixWord.size());
                    combined.append(k);
                    combined.append(suffixWord);
                    pushCandidate(combined);
                });
            }
        }
    }
};

} // namespace mokz
