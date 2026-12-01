#pragma once

#include "mokz/engine_runtime.hpp"
#include "mokz/input/kana_utils.hpp"
#include "mokz/nlp/engine_workspace.hpp"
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
    static void buildInputtingSuggestions(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        const std::string& evalYomi,
        const std::string& rawInput,
        const std::set<int>& forcedBoundaries,
        std::vector<std::string>& outCandidates,
        std::vector<bool>& outIsWhole)
    {
        outCandidates.clear();
        outIsWhole.clear();
        if (evalYomi.empty()) return;

        const auto& history = runtime.history();
        std::unordered_set<std::string> seen;
        auto pushCandidate = [&](const std::string& w) {
            if (!w.empty() && seen.insert(w).second) {
                outCandidates.push_back(w);
                outIsWhole.push_back(true);
            }
        };

        // 1. 完全一致する学習履歴
        for (const auto& dw : history.getDecayExact(evalYomi)) {
            pushCandidate(dw);
        }
        for (const auto& cw : history.getCommitExact(evalYomi)) {
            pushCandidate(cw);
        }

        // 2. リアルタイム Viterbi 変換結果
        auto liveSegments = ViterbiEngine::convertToSegments(runtime, ws, evalYomi, forcedBoundaries);
        std::string fullViterbi;
        for (const auto& seg : liveSegments) {
            fullViterbi += seg.word;
        }
        if (!fullViterbi.empty()) {
            pushCandidate(fullViterbi);
        }

        // 3. Stage1Engine による上位変換候補
        if (runtime.enginesReady()) {
            std::vector<int> fbVec(forcedBoundaries.begin(), forcedBoundaries.end());
            std::vector<std::string> cands;
            std::vector<int32_t> costs;
            try {
                runtime.stage1().decodeTopN(ws.stage1(), evalYomi, 8, cands, &costs, &fbVec, nullptr);
            } catch (...) {
                cands.clear();
            }
            std::vector<std::pair<int32_t, std::string>> scored;
            scored.reserve(cands.size());
            for (size_t i = 0; i < cands.size(); ++i) {
                scored.push_back({i < costs.size() ? costs[i] : 0, cands[i]});
            }
            std::sort(scored.begin(), scored.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            for (const auto& item : scored) {
                pushCandidate(item.second);
                if (outCandidates.size() >= 6) break;
            }
        }

        // 4. 短い単語のみの前方一致サジェスト (+4文字/12バイト以内)
        for (const auto& dw : history.getDecayPrefix(evalYomi)) {
            pushCandidate(dw);
        }
        for (const auto& cw : history.getCommitPrefix(evalYomi)) {
            pushCandidate(cw);
        }

        pushCandidate(KanaUtils::applyFnConversion(evalYomi, rawInput, FnKey::F7));
        pushCandidate(evalYomi);
    }

    static void buildConversionCandidates(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        const std::string& currentPreedit,
        const std::string& rawInput,
        const std::vector<ViterbiSegment>& currentSegments,
        int focusedSegmentIndex,
        bool segmentEdited,
        std::vector<std::string>& outCandidates,
        std::vector<bool>& outIsWhole)
    {
        outCandidates.clear();
        outIsWhole.clear();
        if (currentSegments.empty()) return;

        const auto& history = runtime.history();
        std::unordered_set<std::string> seen;
        auto pushCandidate = [&](const std::string& w, bool isWhole) {
            if (!w.empty() && seen.insert(w).second) {
                outCandidates.push_back(w);
                outIsWhole.push_back(isWhole);
            }
        };

        std::string fullViterbiSentence;
        for (const auto& seg : currentSegments) {
            fullViterbiSentence += seg.word;
        }
        const std::string fullKata = KanaUtils::applyFnConversion(currentPreedit, rawInput, FnKey::F7);

        if (!segmentEdited && focusedSegmentIndex == 0) {
            if (!fullViterbiSentence.empty()) {
                pushCandidate(fullViterbiSentence, true);
            }
            for (const auto& dw : history.getDecayExact(currentPreedit)) {
                pushCandidate(dw, true);
            }
            if (currentSegments.size() <= 1) {
                pushCandidate(fullKata, true);
                pushCandidate(currentPreedit, true);
            }
        }

        const bool segIsWhole = (currentSegments.size() <= 1);
        if (focusedSegmentIndex >= 0 && focusedSegmentIndex < static_cast<int>(currentSegments.size())) {
            const auto& activeSeg         = currentSegments[static_cast<size_t>(focusedSegmentIndex)];
            const std::string& stemYomi   = activeSeg.stemYomi.empty() ? activeSeg.yomi : activeSeg.stemYomi;
            const std::string& suffixWord = activeSeg.suffixWord;

            pushCandidate(activeSeg.word, segIsWhole);

            for (const auto& dw : history.getDecayExact(activeSeg.yomi)) {
                pushCandidate(dw, segIsWhole);
            }
            if (!suffixWord.empty()) {
                for (const auto& dw : history.getDecayExact(stemYomi)) {
                    pushCandidate(dw + suffixWord, segIsWhole);
                }
            }

            const auto commitSnapshot = history.getCommitHistorySnapshot();
            for (const auto& entry : commitSnapshot) {
                if (entry.first == stemYomi) {
                    pushCandidate(entry.second + suffixWord, segIsWhole);
                } else if (entry.first == activeSeg.yomi) {
                    pushCandidate(entry.second, segIsWhole);
                }
            }

            auto searchStage1Exact = [&](const std::string& qYomi, const std::string& tailSuffix) {
                if (qYomi.empty() || !runtime.enginesReady()) return;
                std::vector<std::string> cands;
                std::vector<int32_t> costs;
                try {
                    runtime.stage1().decodeTopN(ws.stage1(), qYomi, 8, cands, &costs, nullptr, nullptr);
                } catch (...) {
                    return;
                }
                std::vector<std::pair<int32_t, std::string>> scored;
                scored.reserve(cands.size());
                for (size_t i = 0; i < cands.size(); ++i) {
                    scored.push_back({i < costs.size() ? costs[i] : 0, cands[i]});
                }
                std::sort(scored.begin(), scored.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                for (const auto& item : scored) {
                    std::string cand = item.second;
                    if (!tailSuffix.empty()) {
                        if (cand.size() < tailSuffix.size() ||
                            cand.compare(cand.size() - tailSuffix.size(), tailSuffix.size(), tailSuffix) != 0) {
                            cand += tailSuffix;
                        }
                    }
                    pushCandidate(cand, segIsWhole);
                }
            };

            searchStage1Exact(stemYomi, suffixWord);

            static const char* const kInflections[] = {
                "ました", "ません", "ている", "ていた", "ていて",
                "した", "して", "ます", "です", "ない", "たい", "から", "まで",
                "た", "て", "だ", "で", "は", "が", "を", "に", "へ", "と", "も", "の"
            };
            for (const char* inf : kInflections) {
                const std::string_view infView(inf);
                if (activeSeg.yomi.size() > infView.size() + 3 &&
                    activeSeg.yomi.compare(activeSeg.yomi.size() - infView.size(), infView.size(), infView) == 0) {
                    const std::string subStem = activeSeg.yomi.substr(0, activeSeg.yomi.size() - infView.size());
                    if (subStem != stemYomi) {
                        searchStage1Exact(subStem, std::string(infView));
                    }
                }
            }

            pushCandidate(activeSeg.yomi, segIsWhole);
            pushCandidate(KanaUtils::applyFnConversion(activeSeg.yomi, "", FnKey::F7), segIsWhole);
        }

        if (!segmentEdited && currentSegments.size() > 1) {
            pushCandidate(fullKata, true);
            pushCandidate(currentPreedit, true);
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
        outCandidates.clear();
        outCandidateCharLengths.clear();
        outIsWhole.clear();
        if (currentSegments.empty()) return;

        const int totalChars = static_cast<int>(KanaUtils::countUtf8Chars(currentPreedit));
        const int activeLen = (focusedSegmentIndex >= 0 && focusedSegmentIndex < static_cast<int>(currentSegments.size()))
            ? currentSegments[static_cast<size_t>(focusedSegmentIndex)].endChar -
              currentSegments[static_cast<size_t>(focusedSegmentIndex)].startChar
            : totalChars;

        auto pushCandidate = [&](const std::string& w, int len, bool isWhole) {
            if (w.empty()) return;
            for (const auto& existing : outCandidates) {
                if (existing == w) return;
            }
            outCandidates.push_back(w);
            outCandidateCharLengths.push_back(std::max(1, len));
            outIsWhole.push_back(isWhole);
        };

        if (!runtime.enginesReady()) {
            buildConversionCandidates(
                runtime, ws, currentPreedit, rawInput, currentSegments, focusedSegmentIndex, segmentEdited,
                outCandidates, outIsWhole);
            outCandidateCharLengths.clear();
            for (bool isWhole : outIsWhole) {
                outCandidateCharLengths.push_back(isWhole ? totalChars : activeLen);
            }
            return;
        }

        const auto& history = runtime.history();

        std::string fullViterbi;
        for (const auto& seg : currentSegments) fullViterbi += seg.word;

        if (!segmentEdited && focusedSegmentIndex == 0 && !fullViterbi.empty()) {
            pushCandidate(fullViterbi, totalChars, true);
        }

        if (focusedSegmentIndex < 0 || focusedSegmentIndex >= static_cast<int>(currentSegments.size())) {
            pushCandidate(currentPreedit, totalChars, true);
            return;
        }

        const auto& activeSeg = currentSegments[static_cast<size_t>(focusedSegmentIndex)];
        const bool segIsWhole = (currentSegments.size() <= 1);
        const int segLen      = activeSeg.endChar - activeSeg.startChar;

        pushCandidate(activeSeg.word, segLen, segIsWhole);

        for (const auto& dw : history.getDecayExact(activeSeg.yomi)) {
            pushCandidate(dw, segLen, segIsWhole);
        }

        const std::string suffixWord = activeSeg.suffixWord;
        const std::string stemYomi   = activeSeg.stemYomi.empty() ? activeSeg.yomi : activeSeg.stemYomi;

        if (!suffixWord.empty()) {
            for (const auto& dw : history.getDecayExact(stemYomi)) {
                pushCandidate(dw + suffixWord, segLen, segIsWhole);
            }
        }

        const std::string subYomi = suffixWord.empty() ? activeSeg.yomi : stemYomi;
        const bool appendSuffix   = !suffixWord.empty() && !activeSeg.stemYomi.empty();

        if (!subYomi.empty()) {
            std::vector<std::string> cands;
            std::vector<int32_t> costs;
            std::vector<std::vector<hp_ime::WordSegment>> segLists;
            runtime.stage1().decodeTopN(ws.stage1(), subYomi, 8, cands, &costs, nullptr, &segLists);

            std::vector<std::pair<int32_t, std::string>> scored;
            scored.reserve(cands.size());
            for (size_t i = 0; i < cands.size(); ++i) {
                const int32_t c = (i < costs.size()) ? costs[i] : 0;
                scored.push_back({c, cands[i]});
            }
            std::sort(scored.begin(), scored.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });

            for (const auto& p : scored) {
                std::string cand = p.second;
                if (appendSuffix) {
                    if (cand.size() < suffixWord.size() ||
                        cand.compare(cand.size() - suffixWord.size(), suffixWord.size(), suffixWord) != 0) {
                        cand += suffixWord;
                    }
                }
                pushCandidate(cand, segLen, segIsWhole);
            }
        }

        pushCandidate(activeSeg.yomi, segLen, segIsWhole);
        pushCandidate(KanaUtils::applyFnConversion(activeSeg.yomi, "", FnKey::F7), segLen, segIsWhole);

        if (!segmentEdited && currentSegments.size() > 1) {
            pushCandidate(KanaUtils::applyFnConversion(currentPreedit, rawInput, FnKey::F7), totalChars, true);
            pushCandidate(currentPreedit, totalChars, true);
        }
    }
};

} // namespace mokz
