#pragma once

#include "mokz/engine_runtime.hpp"
#include "mokz/input/kana_utils.hpp"
#include "mokz/nlp/engine_workspace.hpp"
#include "mokz/nlp/pos_matrix.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace mokz {

inline const std::set<int>& emptyIntSet() {
    static const std::set<int> empty;
    return empty;
}

struct ViterbiSegment {
    int         startChar      = 0;
    int         endChar        = 0;
    std::string word;
    std::string yomi;
    std::string stemYomi;
    std::string suffixWord;
    int         candidateIndex = 0;
};

class ViterbiEngine {
public:
    static constexpr int INF_COST = 100000000;

    static std::vector<ViterbiSegment> convertToSegments(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        const std::string& preedit,
        const std::set<int>& forcedBoundaries = emptyIntSet())
    {
        if (preedit.empty() || !runtime.enginesReady()) {
            return {};
        }

        std::vector<size_t> charOffsets;
        std::vector<uint32_t> codepoints;
        for (size_t i = 0; i < preedit.size();) {
            charOffsets.push_back(i);
            const uint32_t cp = KanaUtils::decodeUtf8(preedit, i);
            codepoints.push_back(cp);
        }
        charOffsets.push_back(preedit.size());

        const int numChars = static_cast<int>(codepoints.size());
        if (numChars == 0) return {};

        enum class SpanKind : uint8_t { Kana = 0, Ascii = 1, Punct = 2 };
        struct InputSpan {
            SpanKind kind;
            int      startChar;
            int      endChar;
        };

        auto isAsciiTokenChar = [](uint32_t cp) noexcept {
            return (cp >= 0x21 && cp <= 0x7E);
        };
        auto isAsciiAlphaOrSymbol = [](uint32_t cp) noexcept {
            return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
                   (cp >= 0x21 && cp <= 0x7E && !(cp >= '0' && cp <= '9'));
        };

        std::vector<InputSpan> spans;
        for (int i = 0; i < numChars;) {
            const uint32_t cp = codepoints[static_cast<size_t>(i)];
            if (KanaUtils::isJapanesePunctuationOrSymbol(cp) || cp == ' ') {
                spans.push_back({SpanKind::Punct, i, i + 1});
                ++i;
                continue;
            }
            if (isAsciiTokenChar(cp)) {
                int j = i;
                bool hasNonDigit = false;
                while (j < numChars && isAsciiTokenChar(codepoints[static_cast<size_t>(j)])) {
                    if (isAsciiAlphaOrSymbol(codepoints[static_cast<size_t>(j)])) {
                        hasNonDigit = true;
                    }
                    ++j;
                }
                if (hasNonDigit) {
                    spans.push_back({SpanKind::Ascii, i, j});
                    i = j;
                    continue;
                }
            }
            // Kana / pure digits span
            int j = i + 1;
            while (j < numChars) {
                const uint32_t ncp = codepoints[static_cast<size_t>(j)];
                if (KanaUtils::isJapanesePunctuationOrSymbol(ncp) || ncp == ' ') break;
                if (isAsciiTokenChar(ncp)) {
                    int k = j;
                    bool hasNonDigit = false;
                    while (k < numChars && isAsciiTokenChar(codepoints[static_cast<size_t>(k)])) {
                        if (isAsciiAlphaOrSymbol(codepoints[static_cast<size_t>(k)])) {
                            hasNonDigit = true;
                            break;
                        }
                        ++k;
                    }
                    if (hasNonDigit) break;
                }
                ++j;
            }
            spans.push_back({SpanKind::Kana, i, j});
            i = j;
        }

        std::vector<ViterbiSegment> result;
        for (const auto& span : spans) {
            const size_t sb = charOffsets[static_cast<size_t>(span.startChar)];
            const size_t eb = charOffsets[static_cast<size_t>(span.endChar)];
            const std::string spanText = preedit.substr(sb, eb - sb);

            if (span.kind == SpanKind::Ascii || span.kind == SpanKind::Punct) {
                result.push_back(ViterbiSegment{
                    span.startChar, span.endChar,
                    spanText, spanText, spanText, ""
                });
                continue;
            }

            std::vector<int> localFb;
            for (int b : forcedBoundaries) {
                if (b > span.startChar && b < span.endChar) {
                    localFb.push_back(b - span.startChar);
                }
            }

            auto kanaSegs = convertKanaSpan(runtime, ws, spanText, span.startChar, localFb);
            for (auto& seg : kanaSegs) {
                result.push_back(std::move(seg));
            }
        }
        return result;
    }

    // Stage1 + Reranker で統合スコア順に Top-N 候補を返す（重複表記排除つき）
    static void rankTopCandidates(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        std::string_view yomi,
        size_t topN,
        std::vector<std::string>& outCandidates)
    {
        outCandidates.clear();
        if (yomi.empty() || !runtime.enginesReady() || topN == 0) return;

        const size_t requestN = std::max<size_t>(topN, 16);
        std::vector<std::string> cands;
        std::vector<int32_t> costs;
        try {
            runtime.stage1().decodeTopN(ws.stage1(), yomi, requestN, cands, &costs, nullptr, nullptr);
        } catch (...) {
            return;
        }
        if (cands.empty()) return;

        std::vector<float> scores(cands.size(), 0.0f);
        size_t evalNodes = 0;
        runtime.reranker().scoreCandidatesTrie(ws.reranker(), cands, scores.data(), evalNodes);

        std::vector<size_t> order(cands.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const int32_t sa = (a < costs.size() ? costs[a] : 0) - static_cast<int32_t>(scores[a] * 600.0f);
            const int32_t sb = (b < costs.size() ? costs[b] : 0) - static_cast<int32_t>(scores[b] * 600.0f);
            return sa < sb;
        });

        std::unordered_set<std::string> seen;
        seen.reserve(topN * 2);
        for (size_t idx : order) {
            if (seen.insert(cands[idx]).second) {
                outCandidates.push_back(std::move(cands[idx]));
                if (outCandidates.size() >= topN) break;
            }
        }
    }

private:
    static std::vector<ViterbiSegment> convertKanaSpan(
        const EngineRuntime& runtime,
        EngineWorkspace& ws,
        const std::string& preedit,
        int baseCharOffset,
        const std::vector<int>& fbVec)
    {
        std::vector<size_t> charOffsets;
        for (size_t i = 0; i <= preedit.size(); ++i) {
            if (i == preedit.size() || (static_cast<unsigned char>(preedit[i]) & 0xC0) != 0x80) {
                charOffsets.push_back(i);
            }
        }

        const size_t numChars = charOffsets.size() - 1;
        if (numChars == 0) return {};

        auto makeFallback = [&]() -> std::vector<ViterbiSegment> {
            return {ViterbiSegment{
                baseCharOffset,
                baseCharOffset + static_cast<int>(numChars),
                preedit, preedit, preedit, ""
            }};
        };

        std::vector<std::string> cands;
        std::vector<int32_t> costs;
        std::vector<std::vector<hp_ime::WordSegment>> segLists;
        runtime.stage1().decodeTopN(ws.stage1(), preedit, 16, cands, &costs, &fbVec, &segLists);
        if (cands.empty()) return makeFallback();

        std::vector<float> scores(cands.size(), 0.0f);
        size_t evalNodes = 0;
        runtime.reranker().scoreCandidatesTrie(ws.reranker(), cands, scores.data(), evalNodes);

        size_t bestIdx    = 0;
        int32_t bestScore = std::numeric_limits<int32_t>::max();
        for (size_t i = 0; i < cands.size(); ++i) {
            const int32_t lmTerm   = static_cast<int32_t>(scores[i] * 600.0f);
            const int32_t combined = (i < costs.size()) ? (costs[i] - lmTerm) : (-lmTerm);
            if (combined < bestScore) {
                bestScore = combined;
                bestIdx   = i;
            }
        }

        struct RawSegment {
            int         startChar;
            int         endChar;
            std::string word;
            std::string yomi;
            std::string stemYomi;
            std::string suffixWord;
            POS         pos;
        };

        std::vector<RawSegment> rawSegments;
        if (bestIdx < segLists.size() && !segLists[bestIdx].empty()) {
            for (const auto& seg : segLists[bestIdx]) {
                const int startChar = std::clamp(seg.start_char, 0, static_cast<int>(numChars));
                const int endChar   = std::clamp(seg.start_char + seg.char_length, startChar, static_cast<int>(numChars));
                if (endChar <= startChar) continue;

                std::string yomi = seg.yomi;
                if (yomi.empty()) {
                    const size_t sb = charOffsets[static_cast<size_t>(startChar)];
                    const size_t eb = charOffsets[static_cast<size_t>(endChar)];
                    yomi = preedit.substr(sb, eb - sb);
                }
                std::string surface = seg.surface.empty() ? yomi : seg.surface;
                const POS pos = classifyWord(surface, yomi);
                rawSegments.push_back(RawSegment{
                    startChar, endChar, std::move(surface), yomi, yomi, "", pos
                });
            }
        }

        if (!rawSegments.empty()) {
            bool contiguous = true;
            int expected = 0;
            for (const auto& s : rawSegments) {
                if (s.startChar != expected) {
                    contiguous = false;
                    break;
                }
                expected = s.endChar;
            }
            if (!contiguous || expected != static_cast<int>(numChars)) {
                rawSegments.clear();
            }
        }

        if (rawSegments.empty()) {
            rawSegments.push_back(RawSegment{
                0, static_cast<int>(numChars), cands[bestIdx], preedit, preedit, "",
                classifyWord(cands[bestIdx], preedit)
            });
        }

        std::set<int> localFbSet(fbVec.begin(), fbVec.end());
        std::vector<RawSegment> chunks;
        chunks.reserve(rawSegments.size());

        for (const auto& seg : rawSegments) {
            bool merged = false;

            if (!chunks.empty() && localFbSet.count(seg.startChar) == 0) {
                auto& back = chunks.back();

                const bool mergeFunction = isFunctionPos(seg.pos);
                const bool mergePrefix   = (back.pos == POS_PREFIX);
                const bool mergeVerbAux  = (back.pos == POS_VERB && seg.pos == POS_AUX);

                if (mergeFunction || mergePrefix || mergeVerbAux) {
                    back.endChar = seg.endChar;
                    back.word += seg.word;
                    back.yomi += seg.yomi;

                    if (isFunctionPos(seg.pos)) {
                        back.suffixWord += seg.word;
                    }
                    if (back.pos == POS_PREFIX) {
                        back.pos = seg.pos;
                    }
                    merged = true;
                }
            }

            if (!merged) {
                chunks.push_back(seg);
            }
        }

        std::vector<ViterbiSegment> segments;
        segments.reserve(chunks.size());

        for (auto& chunk : chunks) {
            segments.push_back(ViterbiSegment{
                baseCharOffset + chunk.startChar,
                baseCharOffset + chunk.endChar,
                std::move(chunk.word), std::move(chunk.yomi),
                std::move(chunk.stemYomi), std::move(chunk.suffixWord)
            });
        }

        return segments;
    }

    static bool isFunctionPos(POS p) noexcept {
        return p == POS_PARTICLE || p == POS_AUX;
    }

    static bool endsWith(std::string_view s, std::string_view suffix) noexcept {
        return s.size() >= suffix.size() &&
               s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    static POS classifyWord(const std::string& word, const std::string& yomi) noexcept {
        const POS pos = PosClassifier::classify(word, yomi);
        if (word == yomi && isFunctionPos(pos)) {
            return pos;
        }
        if (endsWith(word, "いた") || endsWith(word, "いだ") || endsWith(word, "した") ||
            endsWith(word, "った") || endsWith(word, "んだ") ||
            endsWith(word, "いて") || endsWith(word, "いで") || endsWith(word, "して") ||
            endsWith(word, "って") || endsWith(word, "んで") ||
            endsWith(yomi, "て") || endsWith(yomi, "で")) {
            return POS_VERB;
        }
        return pos;
    }
};

} // namespace mokz
