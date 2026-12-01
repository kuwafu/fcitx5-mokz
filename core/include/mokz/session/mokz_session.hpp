#pragma once

#include "mokz/engine_runtime.hpp"
#include "mokz/input/key_event.hpp"
#include "mokz/input/romaji_converter.hpp"
#include "mokz/nlp/engine_workspace.hpp"
#include "mokz/nlp/viterbi.hpp"
#include "mokz/session/session_types.hpp"
#include <set>
#include <string>
#include <vector>

namespace mokz {

// Fcitx5 / Windows TSF 双方から共有される純粋 C++20 IME 状態機械。
// 1 セッションにつき 1 つのヒープ確保済み EngineWorkspace を保持する。
class MokzSession {
public:
    static constexpr int CANDIDATE_PAGE_SIZE = 9;

    explicit MokzSession(EngineRuntime& runtime);

    SessionOutput handleKeyEvent(const KeyEvent& ev);
    SessionOutput selectCandidate(int index);
    SessionOutput commitOnDeactivate();
    SessionOutput reset();

    bool hasComposition() const noexcept;
    ImeMode mode() const noexcept { return currentMode_; }
    SessionOutput snapshot(bool consumed = false, std::string committedText = {}) const;

private:
    std::string makeDisplayedTextForCommit() const;
    bool isCurrentSelectionWhole() const noexcept;
    void updateInputtingSuggestions();
    void syncForcedBoundaries();
    void resegmentFromFocused(int chosenCharLen, const std::string& chosenWord);
    void buildSegmentCandidateList();
    void cancelConversionToInputting();
    void resetInternal();
    void insertShiftUppercase(char c);
    void backspaceInConversion();
    void startViterbiConversion();
    std::string commitStage1Selection();
    std::string commitCurrentSelection();

    EngineRuntime&  runtime_;
    EngineWorkspace workspace_;
    RomajiConverter romajiConverter_;

    bool segmentEdited_       = false;
    bool showCandidatePopup_  = false;
    int  selectedIndex_       = 0;
    int  focusedSegmentIndex_ = 0;

    std::string                 rawInput_;
    std::string                 currentPreedit_;
    std::vector<ViterbiSegment> currentSegments_;
    std::set<int>               forcedBoundaries_;
    ImeMode                     currentMode_ = ImeMode::INPUTTING;
    std::vector<std::string>    currentSegmentCandidates_;
    std::vector<int>            candidateCharLengths_;
    std::vector<bool>           currentCandidateIsWhole_;
};

} // namespace mokz
