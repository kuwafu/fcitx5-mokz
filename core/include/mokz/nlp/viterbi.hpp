#pragma once

#include "mokz/engine_runtime.hpp"
#include "mokz/nlp/engine_workspace.hpp"
#include "mokz/nlp/pos_matrix.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mokz {

inline const std::set<int>& emptyIntSet() {
    static const std::set<int> empty;
    return empty;
}

struct ViterbiSegment {
    int         startChar = 0;
    int         endChar   = 0;
    std::string word;
    std::string yomi;
    std::string stemYomi;
    std::string suffixWord;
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
        for (size_t i = 0; i <= preedit.size(); ++i) {
            if (i == preedit.size() || (static_cast<unsigned char>(preedit[i]) & 0xC0) != 0x80) {
                charOffsets.push_back(i);
            }
        }

        const size_t numChars = charOffsets.size() - 1;
        if (numChars == 0) return {};

        auto makeFallback = [&]() -> std::vector<ViterbiSegment> {
            return {ViterbiSegment{0, static_cast<int>(numChars), preedit, preedit, preedit, ""}};
        };

        std::vector<int> fbVec;
        fbVec.reserve(forcedBoundaries.size());
        for (int b : forcedBoundaries) fbVec.push_back(b);

        std::vector<std::string> cands;
        std::vector<int32_t> costs;
        std::vector<std::vector<hp_ime::WordSegment>> segLists;
        runtime.stage1().decodeTopN(ws.stage1(), preedit, 8, cands, &costs, &fbVec, &segLists);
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

        std::vector<RawSegment> chunks;
        chunks.reserve(rawSegments.size());

        for (const auto& seg : rawSegments) {
            bool merged = false;

            if (!chunks.empty() && forcedBoundaries.count(seg.startChar) == 0) {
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
                chunk.startChar, chunk.endChar,
                std::move(chunk.word), std::move(chunk.yomi),
                std::move(chunk.stemYomi), std::move(chunk.suffixWord)
            });
        }

        return segments;
    }

private:
    static bool isFunctionPos(POS p) noexcept {
        return p == POS_PARTICLE || p == POS_AUX || p == POS_PUNCT;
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
