#include "mokz/session/mokz_session.hpp"
#include "mokz/input/kana_utils.hpp"
#include "mokz/session/candidate_builder.hpp"
#include <algorithm>

namespace mokz {

MokzSession::MokzSession(EngineRuntime& runtime)
    : runtime_(runtime),
      ownedWorkspace_(std::make_unique<EngineWorkspace>()),
      workspace_(*ownedWorkspace_) {}

MokzSession::MokzSession(EngineRuntime& runtime, EngineWorkspace& externalWorkspace)
    : runtime_(runtime),
      ownedWorkspace_(),
      workspace_(externalWorkspace) {}

bool MokzSession::hasComposition() const noexcept {
    return !currentPreedit_.empty() || !romajiConverter_.pending().empty() || !currentSegments_.empty();
}

bool MokzSession::isCurrentSelectionWhole() const noexcept {
    if (selectedIndex_ >= 0 && selectedIndex_ < static_cast<int>(currentCandidateIsWhole_.size())) {
        return currentCandidateIsWhole_[static_cast<size_t>(selectedIndex_)];
    }
    return false;
}

std::string MokzSession::makeDisplayedTextForCommit() const {
    std::string display;
    const bool hasSelectedCandidate =
        !currentSegmentCandidates_.empty() && selectedIndex_ >= 0 &&
        selectedIndex_ < static_cast<int>(currentSegmentCandidates_.size());
    const std::string chosen =
        hasSelectedCandidate ? currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)] : std::string();

    if (currentMode_ == ImeMode::INPUTTING) {
        display = currentPreedit_ + romajiConverter_.pending();
    } else if (currentMode_ == ImeMode::CONVERT_STAGE1) {
        display = (hasSelectedCandidate && !chosen.empty())
                      ? chosen
                      : (currentPreedit_ + romajiConverter_.pending());
    } else {
        if (!currentSegments_.empty()) {
            if (hasSelectedCandidate && !chosen.empty() && isCurrentSelectionWhole()) {
                display = chosen;
            } else {
                for (size_t i = 0; i < currentSegments_.size(); ++i) {
                    const std::string& w =
                        (static_cast<int>(i) == focusedSegmentIndex_ && hasSelectedCandidate && !chosen.empty())
                            ? chosen
                            : currentSegments_[i].word;
                    display += w;
                }
            }
        } else if (hasSelectedCandidate && !chosen.empty()) {
            display = chosen;
        } else {
            display = currentPreedit_ + romajiConverter_.pending();
        }
    }
    return display;
}

SessionOutput MokzSession::snapshot(bool consumed, std::string committedText) const {
    SessionOutput out;
    out.consumed       = consumed;
    out.mode           = currentMode_;
    out.hasComposition = hasComposition();
    out.committedText  = std::move(committedText);

    if (currentMode_ == ImeMode::INPUTTING) {
        std::string display = currentPreedit_ + romajiConverter_.pending();
        if (!display.empty()) {
            out.preeditSegments.push_back({std::move(display), PreeditStyle::Underline});
        }
    } else if (currentMode_ == ImeMode::CONVERT_STAGE1) {
        if (!currentSegmentCandidates_.empty()) {
            const int idx = std::clamp(selectedIndex_, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
            out.preeditSegments.push_back({currentSegmentCandidates_[static_cast<size_t>(idx)], PreeditStyle::Highlight});
        } else {
            std::string display = currentPreedit_ + romajiConverter_.pending();
            if (!display.empty()) {
                out.preeditSegments.push_back({std::move(display), PreeditStyle::Underline});
            }
        }
    } else {
        // CONVERT_STAGE2
        std::string chosen;
        if (!currentSegmentCandidates_.empty() &&
            selectedIndex_ >= 0 &&
            selectedIndex_ < static_cast<int>(currentSegmentCandidates_.size())) {
            chosen = currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)];
        }
        if (!currentSegments_.empty()) {
            if (!chosen.empty() && isCurrentSelectionWhole()) {
                out.preeditSegments.push_back({std::move(chosen), PreeditStyle::Highlight});
            } else {
                for (size_t i = 0; i < currentSegments_.size(); ++i) {
                    const bool isFocused = (static_cast<int>(i) == focusedSegmentIndex_);
                    std::string w = (isFocused && !chosen.empty()) ? chosen : currentSegments_[i].word;
                    out.preeditSegments.push_back({
                        std::move(w),
                        isFocused ? PreeditStyle::Highlight : PreeditStyle::Underline
                    });
                }
            }
        }
    }

    out.candidates.pageSize = CANDIDATE_PAGE_SIZE;
    if (showCandidatePopup_ && !currentSegmentCandidates_.empty()) {
        out.candidates.visible       = true;
        out.candidates.selectedIndex = std::clamp(
            selectedIndex_, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
        out.candidates.items         = currentSegmentCandidates_;
    } else {
        out.candidates.visible       = false;
        out.candidates.selectedIndex = 0;
    }

    return out;
}

void MokzSession::updateInputtingSuggestions() {
    const std::string display = currentPreedit_ + romajiConverter_.pending();
    if (display.empty()) {
        currentSegmentCandidates_.clear();
        currentCandidateIsWhole_.clear();
        showCandidatePopup_ = false;
        selectedIndex_      = 0;
        return;
    }

    std::string evalYomi = currentPreedit_;
    if (romajiConverter_.pending() == "n") evalYomi += "ん";

    CandidateBuilder::buildInputtingSuggestions(
        runtime_, workspace_, evalYomi, rawInput_, forcedBoundaries_,
        currentSegmentCandidates_, currentCandidateIsWhole_);

    selectedIndex_      = 0;
    showCandidatePopup_ = !currentSegmentCandidates_.empty();
}

void MokzSession::syncForcedBoundaries() {
    forcedBoundaries_.clear();
    if (currentSegments_.empty()) return;

    const int totalChars = static_cast<int>(KanaUtils::countUtf8Chars(currentPreedit_));
    if (totalChars <= 0) return;

    for (const auto& seg : currentSegments_) {
        const int start = std::clamp(seg.startChar, 0, totalChars);
        const int end   = std::clamp(seg.endChar, start, totalChars);
        if (start > 0 && start < totalChars) forcedBoundaries_.insert(start);
        if (end > 0 && end < totalChars) forcedBoundaries_.insert(end);
    }
}

void MokzSession::resegmentFromFocused(int chosenCharLen, const std::string& chosenWord) {
    if (focusedSegmentIndex_ < 0 || focusedSegmentIndex_ >= static_cast<int>(currentSegments_.size())) return;

    const int totalChars = static_cast<int>(KanaUtils::countUtf8Chars(currentPreedit_));
    if (totalChars <= 0) return;

    auto& activeSeg    = currentSegments_[static_cast<size_t>(focusedSegmentIndex_)];
    const int segStart = std::clamp(activeSeg.startChar, 0, totalChars);
    if (segStart >= totalChars) {
        activeSeg.startChar = activeSeg.endChar = totalChars;
        if (static_cast<int>(currentSegments_.size()) > focusedSegmentIndex_ + 1) {
            currentSegments_.resize(static_cast<size_t>(focusedSegmentIndex_ + 1));
        }
        syncForcedBoundaries();
        return;
    }

    if (chosenCharLen <= 0) {
        activeSeg.startChar = segStart;
        activeSeg.endChar   = std::clamp(activeSeg.endChar, segStart, totalChars);
        syncForcedBoundaries();
        return;
    }

    const int maxLen  = totalChars - segStart;
    const int safeLen = std::min(chosenCharLen, maxLen);
    const int newEnd  = segStart + safeLen;

    activeSeg.startChar = segStart;
    activeSeg.endChar   = newEnd;
    activeSeg.word      = chosenWord;

    if (newEnd >= totalChars) {
        if (static_cast<int>(currentSegments_.size()) > focusedSegmentIndex_ + 1) {
            currentSegments_.resize(static_cast<size_t>(focusedSegmentIndex_ + 1));
        }
        syncForcedBoundaries();
        return;
    }

    std::set<int> boundaries;
    for (int i = 0; i <= focusedSegmentIndex_; ++i) {
        const int start = std::clamp(currentSegments_[static_cast<size_t>(i)].startChar, 0, totalChars);
        const int end   = std::clamp(currentSegments_[static_cast<size_t>(i)].endChar, start, totalChars);
        if (start > 0 && start < totalChars) boundaries.insert(start);
        if (i < focusedSegmentIndex_ && end > 0 && end < totalChars) boundaries.insert(end);
    }
    boundaries.insert(newEnd);

    auto reseg = ViterbiEngine::convertToSegments(runtime_, workspace_, currentPreedit_, boundaries);

    std::vector<ViterbiSegment> updated;
    updated.reserve(currentSegments_.size());
    for (int i = 0; i <= focusedSegmentIndex_; ++i) {
        updated.push_back(currentSegments_[static_cast<size_t>(i)]);
    }
    for (const auto& seg : reseg) {
        if (seg.startChar >= newEnd) {
            updated.push_back(seg);
        }
    }
    currentSegments_ = std::move(updated);
    syncForcedBoundaries();
}

void MokzSession::buildSegmentCandidateList() {
    if (currentSegments_.empty()) return;
    CandidateBuilder::buildConversionCandidatesDynamic(
        runtime_, workspace_, currentPreedit_, rawInput_, currentSegments_,
        focusedSegmentIndex_, segmentEdited_,
        currentSegmentCandidates_, candidateCharLengths_, currentCandidateIsWhole_);
    showCandidatePopup_ = !currentSegmentCandidates_.empty();
}

void MokzSession::cancelConversionToInputting() {
    currentSegments_.clear();
    currentSegmentCandidates_.clear();
    currentCandidateIsWhole_.clear();
    candidateCharLengths_.clear();
    forcedBoundaries_.clear();
    focusedSegmentIndex_ = 0;
    selectedIndex_       = 0;
    segmentEdited_       = false;
    currentMode_         = ImeMode::INPUTTING;
    updateInputtingSuggestions();
}

void MokzSession::resetInternal() {
    currentPreedit_.clear();
    rawInput_.clear();
    romajiConverter_.clear();
    currentSegments_.clear();
    currentSegmentCandidates_.clear();
    currentCandidateIsWhole_.clear();
    candidateCharLengths_.clear();
    forcedBoundaries_.clear();
    focusedSegmentIndex_ = 0;
    selectedIndex_       = 0;
    segmentEdited_       = false;
    showCandidatePopup_  = false;
    currentMode_         = ImeMode::INPUTTING;
}

void MokzSession::insertShiftUppercase(char c) {
    auto res = romajiConverter_.appendLiteral(c);
    if (!res.committedKana.empty()) currentPreedit_ += res.committedKana;
    rawInput_ += c;
    currentMode_ = ImeMode::INPUTTING;
    updateInputtingSuggestions();
}

void MokzSession::backspaceInConversion() {
    std::string displayed = makeDisplayedTextForCommit();
    if (displayed.empty()) {
        resetInternal();
        return;
    }

    KanaUtils::popBackUtf8(displayed);
    if (displayed.empty()) {
        resetInternal();
        return;
    }

    currentPreedit_ = displayed;
    rawInput_.clear();
    romajiConverter_.clear();
    currentSegments_.clear();
    currentSegmentCandidates_.clear();
    currentCandidateIsWhole_.clear();
    candidateCharLengths_.clear();
    forcedBoundaries_.clear();
    focusedSegmentIndex_ = 0;
    selectedIndex_       = 0;
    segmentEdited_       = false;
    currentMode_         = ImeMode::INPUTTING;

    updateInputtingSuggestions();
    if (currentSegmentCandidates_.empty() && !currentPreedit_.empty()) {
        currentSegmentCandidates_.push_back(currentPreedit_);
        currentCandidateIsWhole_.clear();
        currentCandidateIsWhole_.push_back(true);
        selectedIndex_      = 0;
        showCandidatePopup_ = true;
    }
}

void MokzSession::startViterbiConversion() {
    currentPreedit_ += romajiConverter_.flush();
    currentSegments_ = ViterbiEngine::convertToSegments(
        runtime_, workspace_, currentPreedit_, forcedBoundaries_);
    if (!currentSegments_.empty()) {
        focusedSegmentIndex_ = 0;
        selectedIndex_       = 0;
        segmentEdited_       = false;
        currentMode_         = ImeMode::CONVERT_STAGE2;
        buildSegmentCandidateList();
    }
}

std::string MokzSession::commitStage1Selection() {
    std::string yomi = currentPreedit_ + romajiConverter_.flush();
    currentPreedit_  = yomi;
    std::string chosen = (!currentSegmentCandidates_.empty() && selectedIndex_ >= 0 &&
                          selectedIndex_ < static_cast<int>(currentSegmentCandidates_.size()))
                             ? currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)]
                             : yomi;
    runtime_.history().recordCommit(yomi, chosen);
    resetInternal();
    return chosen;
}

std::string MokzSession::commitCurrentSelection() {
    if (currentMode_ == ImeMode::CONVERT_STAGE1) {
        return commitStage1Selection();
    }
    if (currentSegments_.empty()) return {};

    currentPreedit_ += romajiConverter_.flush();
    const std::string chosen = (!currentSegmentCandidates_.empty() && selectedIndex_ >= 0 &&
                                selectedIndex_ < static_cast<int>(currentSegmentCandidates_.size()))
                                   ? currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)]
                                   : currentSegments_[static_cast<size_t>(focusedSegmentIndex_)].word;

    auto learnSegment = [&](const ViterbiSegment& seg) {
        if (!seg.stemYomi.empty() && !seg.suffixWord.empty() && seg.word.size() > seg.suffixWord.size()) {
            const std::string stemWord = seg.word.substr(0, seg.word.size() - seg.suffixWord.size());
            runtime_.history().recordCommit(seg.stemYomi, stemWord);
        } else {
            runtime_.history().recordCommit(seg.yomi, seg.word);
        }
    };

    if (isCurrentSelectionWhole()) {
        if (currentSegments_.size() == 1) {
            runtime_.history().recordCommit(currentPreedit_, chosen);
        } else {
            for (const auto& seg : currentSegments_) learnSegment(seg);
        }
        resetInternal();
        return chosen;
    }

    currentSegments_[static_cast<size_t>(focusedSegmentIndex_)].word = chosen;
    std::string commitStr;
    for (const auto& seg : currentSegments_) {
        commitStr += seg.word;
        learnSegment(seg);
    }
    resetInternal();
    return commitStr;
}

SessionOutput MokzSession::selectCandidate(int index) {
    if (index < 0 || index >= static_cast<int>(currentSegmentCandidates_.size())) {
        return snapshot(false);
    }
    selectedIndex_ = index;
    std::string committed;
    if (currentMode_ == ImeMode::INPUTTING || currentMode_ == ImeMode::CONVERT_STAGE1) {
        committed = commitStage1Selection();
    } else {
        committed = commitCurrentSelection();
    }
    return snapshot(true, std::move(committed));
}

SessionOutput MokzSession::commitOnDeactivate() {
    std::string committed = makeDisplayedTextForCommit();
    resetInternal();
    return snapshot(!committed.empty(), std::move(committed));
}

SessionOutput MokzSession::reset() {
    resetInternal();
    return snapshot(false);
}

SessionOutput MokzSession::handleKeyEvent(const KeyEvent& ev) {
    const bool hasShift = ev.hasShift();
    const bool hasCtrl  = ev.hasCtrl();
    const bool hasAlt   = ev.hasAlt();

    const bool isSpace     = (ev.code == KeyCode::Space);
    const bool isEnter     = (ev.code == KeyCode::Enter);
    const bool isTab       = (ev.code == KeyCode::Tab);
    const bool isEscape    = (ev.code == KeyCode::Escape);
    const bool isBackSpace = (ev.code == KeyCode::BackSpace);
    const bool isLeft      = (ev.code == KeyCode::Left);
    const bool isRight     = (ev.code == KeyCode::Right);
    const bool isUp        = (ev.code == KeyCode::Up);
    const bool isDown      = (ev.code == KeyCode::Down);
    const bool isPageUp    = (ev.code == KeyCode::PageUp);
    const bool isPageDown  = (ev.code == KeyCode::PageDown);
    const FnKey fnKey      = ev.toFnKey();
    const bool isFnKey     = (fnKey != FnKey::None);
    const bool isPrintable = (ev.code == KeyCode::PrintableAscii &&
                              ev.ascii >= 0x20 && ev.ascii <= 0x7E);

    const bool isShiftUppercaseLetter =
        !hasCtrl && !hasAlt && isPrintable &&
        ((ev.ascii >= 'A' && ev.ascii <= 'Z') ||
         (hasShift && ev.ascii >= 'a' && ev.ascii <= 'z'));
    char shiftUppercaseChar = 0;
    if (isShiftUppercaseLetter) {
        shiftUppercaseChar = static_cast<char>(
            (ev.ascii >= 'a' && ev.ascii <= 'z') ? (ev.ascii - 'a' + 'A') : ev.ascii);
    }

    int digitSelectIndex = -1;
    if (!hasCtrl && !hasAlt && !hasShift && isPrintable &&
        ev.ascii >= '1' && ev.ascii <= '9') {
        digitSelectIndex = static_cast<int>(ev.ascii - '1');
    }

    const bool isPurgeKey =
        (ev.code == KeyCode::Delete) ||
        (hasShift && isBackSpace) ||
        (hasCtrl && isPrintable && (ev.ascii == 'd' || ev.ascii == 'D'));

    // --- F6 / F7 / F8 / F9 / F10 ---
    if (isFnKey && (!currentPreedit_.empty() || !romajiConverter_.pending().empty())) {
        currentPreedit_ += romajiConverter_.flush();

        if (currentMode_ == ImeMode::INPUTTING) {
            const std::string converted = KanaUtils::applyFnConversion(currentPreedit_, rawInput_, fnKey);
            const int totalChars        = static_cast<int>(KanaUtils::countUtf8Chars(currentPreedit_));

            currentSegments_.clear();
            currentSegments_.push_back({0, totalChars, converted, currentPreedit_, currentPreedit_, ""});
            focusedSegmentIndex_ = 0;

            currentSegmentCandidates_.clear();
            currentSegmentCandidates_.push_back(converted);
            candidateCharLengths_.clear();
            candidateCharLengths_.push_back(totalChars);
            currentCandidateIsWhole_.clear();
            currentCandidateIsWhole_.push_back(true);
            selectedIndex_      = 0;
            segmentEdited_      = true;
            showCandidatePopup_ = false;
            currentMode_        = ImeMode::CONVERT_STAGE2;
        } else if (!currentSegments_.empty()) {
            focusedSegmentIndex_ = std::clamp(
                focusedSegmentIndex_, 0, static_cast<int>(currentSegments_.size()) - 1);
            auto& seg = currentSegments_[static_cast<size_t>(focusedSegmentIndex_)];
            const std::string rawForSeg = (currentSegments_.size() == 1 && !rawInput_.empty())
                                              ? rawInput_
                                              : KanaUtils::kanaToRomaji(seg.yomi);
            const std::string converted = KanaUtils::applyFnConversion(seg.yomi, rawForSeg, fnKey);
            seg.word       = converted;
            segmentEdited_ = true;

            auto it = std::find(currentSegmentCandidates_.begin(), currentSegmentCandidates_.end(), converted);
            if (it != currentSegmentCandidates_.end()) {
                currentSegmentCandidates_.erase(it);
            }
            currentSegmentCandidates_.insert(currentSegmentCandidates_.begin(), converted);
            if (!currentCandidateIsWhole_.empty()) {
                currentCandidateIsWhole_[0] = (currentSegments_.size() <= 1);
            }
            selectedIndex_      = 0;
            showCandidatePopup_ = !currentSegmentCandidates_.empty();
        }
        return snapshot(true);
    }

    // --- 状態 1: INPUTTING ---
    if (currentMode_ == ImeMode::INPUTTING) {
        if (isPurgeKey && !currentSegmentCandidates_.empty()) {
            runtime_.history().purgeWord(currentSegmentCandidates_[0]);
            updateInputtingSuggestions();
            return snapshot(true);
        }

        if (isBackSpace && !hasCtrl && !hasAlt) {
            if (!romajiConverter_.pending().empty() || !currentPreedit_.empty()) {
                if (!rawInput_.empty()) rawInput_.pop_back();
                if (!romajiConverter_.backspace()) KanaUtils::popBackUtf8(currentPreedit_);
                updateInputtingSuggestions();
                return snapshot(true);
            }
            return snapshot(false);
        }

        if (isTab && (!currentPreedit_.empty() || !romajiConverter_.pending().empty())) {
            currentPreedit_ += romajiConverter_.flush();
            if (currentSegmentCandidates_.empty()) updateInputtingSuggestions();
            if (!currentSegmentCandidates_.empty()) {
                currentMode_        = ImeMode::CONVERT_STAGE1;
                selectedIndex_      = 0;
                showCandidatePopup_ = true;
            }
            return snapshot(true);
        }

        if (isSpace && (!currentPreedit_.empty() || !romajiConverter_.pending().empty())) {
            startViterbiConversion();
            return snapshot(true);
        }

        if (isEnter && (!currentPreedit_.empty() || !romajiConverter_.pending().empty())) {
            currentPreedit_ += romajiConverter_.flush();
            std::string commitStr = currentPreedit_;
            runtime_.history().recordCommit(commitStr, commitStr);
            resetInternal();
            return snapshot(true, std::move(commitStr));
        }

        if (isEscape) {
            if (!currentPreedit_.empty() || !romajiConverter_.pending().empty()) {
                resetInternal();
                return snapshot(true);
            }
            return snapshot(false);
        }

        if (isShiftUppercaseLetter) {
            insertShiftUppercase(shiftUppercaseChar);
            return snapshot(true);
        }

        if (!hasCtrl && !hasAlt && isPrintable) {
            rawInput_ += ev.ascii;
            auto res = romajiConverter_.feed(ev.ascii);
            if (!res.committedKana.empty()) currentPreedit_ += res.committedKana;
            updateInputtingSuggestions();
            return snapshot(true);
        }
        return snapshot(false);
    }

    // --- 状態 2: CONVERT_STAGE1 (Tab サジェスト選択) ---
    if (currentMode_ == ImeMode::CONVERT_STAGE1) {
        if (isPurgeKey && !currentSegmentCandidates_.empty()) {
            const int delIdx = std::clamp(selectedIndex_, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
            runtime_.history().purgeWord(currentSegmentCandidates_[static_cast<size_t>(delIdx)]);
            currentSegmentCandidates_.erase(currentSegmentCandidates_.begin() + delIdx);
            if (delIdx < static_cast<int>(currentCandidateIsWhole_.size())) {
                currentCandidateIsWhole_.erase(currentCandidateIsWhole_.begin() + delIdx);
            }
            if (currentSegmentCandidates_.empty()) {
                currentMode_ = ImeMode::INPUTTING;
                updateInputtingSuggestions();
            } else {
                selectedIndex_ = std::clamp(delIdx, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
            }
            return snapshot(true);
        }

        if (digitSelectIndex >= 0 && !currentSegmentCandidates_.empty()) {
            const int pageOffset = (selectedIndex_ / CANDIDATE_PAGE_SIZE) * CANDIDATE_PAGE_SIZE;
            const int targetIdx  = pageOffset + digitSelectIndex;
            if (targetIdx < static_cast<int>(currentSegmentCandidates_.size())) {
                selectedIndex_ = targetIdx;
                return snapshot(true, commitStage1Selection());
            }
        }

        if ((isPageDown || isPageUp) && !currentSegmentCandidates_.empty()) {
            const int delta = isPageDown ? CANDIDATE_PAGE_SIZE : -CANDIDATE_PAGE_SIZE;
            selectedIndex_  = std::clamp(
                selectedIndex_ + delta, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
            return snapshot(true);
        }

        if (isBackSpace && !hasShift) {
            backspaceInConversion();
            return snapshot(true);
        }

        if (isSpace) {
            startViterbiConversion();
            return snapshot(true);
        }

        if ((isTab && !hasShift) || isDown) {
            if (!currentSegmentCandidates_.empty()) {
                selectedIndex_ = (selectedIndex_ + 1) % static_cast<int>(currentSegmentCandidates_.size());
            }
            return snapshot(true);
        }

        if ((isTab && hasShift) || isUp) {
            if (!currentSegmentCandidates_.empty()) {
                const int n    = static_cast<int>(currentSegmentCandidates_.size());
                selectedIndex_ = (selectedIndex_ - 1 + n) % n;
            }
            return snapshot(true);
        }

        if (isEnter || isRight) {
            return snapshot(true, commitStage1Selection());
        }

        if (isEscape) {
            cancelConversionToInputting();
            return snapshot(true);
        }

        if (isShiftUppercaseLetter) {
            std::string committed = commitStage1Selection();
            insertShiftUppercase(shiftUppercaseChar);
            return snapshot(true, std::move(committed));
        }

        if (!hasCtrl && !hasAlt && isPrintable) {
            std::string committed = commitStage1Selection();
            rawInput_ += ev.ascii;
            auto res = romajiConverter_.feed(ev.ascii);
            if (!res.committedKana.empty()) currentPreedit_ += res.committedKana;
            updateInputtingSuggestions();
            return snapshot(true, std::move(committed));
        }
        return snapshot(false);
    }

    // --- 状態 3: CONVERT_STAGE2 (Viterbi 連文節変換) ---
    if (currentMode_ == ImeMode::CONVERT_STAGE2) {
        if (isPurgeKey && !currentSegmentCandidates_.empty()) {
            const int delIdx = std::clamp(selectedIndex_, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
            runtime_.history().purgeWord(currentSegmentCandidates_[static_cast<size_t>(delIdx)]);

            currentSegmentCandidates_.erase(currentSegmentCandidates_.begin() + delIdx);
            if (delIdx < static_cast<int>(currentCandidateIsWhole_.size())) {
                currentCandidateIsWhole_.erase(currentCandidateIsWhole_.begin() + delIdx);
            }
            if (delIdx < static_cast<int>(candidateCharLengths_.size())) {
                candidateCharLengths_.erase(candidateCharLengths_.begin() + delIdx);
            }

            if (currentSegmentCandidates_.empty()) {
                selectedIndex_      = 0;
                showCandidatePopup_ = false;
            } else {
                selectedIndex_ = std::clamp(delIdx, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
                if (!isCurrentSelectionWhole() &&
                    selectedIndex_ < static_cast<int>(candidateCharLengths_.size())) {
                    segmentEdited_ = true;
                    resegmentFromFocused(
                        candidateCharLengths_[static_cast<size_t>(selectedIndex_)],
                        currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)]);
                }
            }
            return snapshot(true);
        }

        if (digitSelectIndex >= 0 && !currentSegmentCandidates_.empty()) {
            const int pageOffset = (selectedIndex_ / CANDIDATE_PAGE_SIZE) * CANDIDATE_PAGE_SIZE;
            const int targetIdx  = pageOffset + digitSelectIndex;
            if (targetIdx < static_cast<int>(currentSegmentCandidates_.size())) {
                selectedIndex_ = targetIdx;
                return snapshot(true, commitCurrentSelection());
            }
        }

        if ((isPageDown || isPageUp) && !currentSegmentCandidates_.empty()) {
            const int delta = isPageDown ? CANDIDATE_PAGE_SIZE : -CANDIDATE_PAGE_SIZE;
            selectedIndex_  = std::clamp(
                selectedIndex_ + delta, 0, static_cast<int>(currentSegmentCandidates_.size()) - 1);
            if (segmentEdited_ && !isCurrentSelectionWhole() && !currentSegments_.empty()) {
                currentSegments_[static_cast<size_t>(focusedSegmentIndex_)].word =
                    currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)];
            }
            return snapshot(true);
        }

        if (isBackSpace && !hasShift) {
            backspaceInConversion();
            return snapshot(true);
        }

        // Shift + 左右: フォーカス文節を物理伸縮し、後続のみ局所再構築
        if ((isLeft || isRight) && hasShift && !currentSegments_.empty()) {
            segmentEdited_       = true;
            focusedSegmentIndex_ = std::clamp(
                focusedSegmentIndex_, 0, static_cast<int>(currentSegments_.size()) - 1);
            auto& seg            = currentSegments_[static_cast<size_t>(focusedSegmentIndex_)];
            const int totalChars = static_cast<int>(KanaUtils::countUtf8Chars(currentPreedit_));
            const int newEnd     = seg.endChar + (isRight ? 1 : -1);

            if (newEnd > seg.startChar && newEnd <= totalChars) {
                seg.endChar    = newEnd;
                seg.yomi       = KanaUtils::substrByUtf8Char(currentPreedit_, seg.startChar, newEnd - seg.startChar);
                seg.stemYomi   = seg.yomi;
                seg.suffixWord.clear();
                seg.word       = seg.yomi;

                currentSegments_.resize(static_cast<size_t>(focusedSegmentIndex_ + 1));
                if (newEnd < totalChars) {
                    const std::string restYomi =
                        KanaUtils::substrByUtf8Char(currentPreedit_, newEnd, totalChars - newEnd);
                    auto restSegments = ViterbiEngine::convertToSegments(
                        runtime_, workspace_, restYomi, emptyIntSet());

                    if (restSegments.empty()) {
                        currentSegments_.push_back({newEnd, totalChars, restYomi, restYomi, restYomi, ""});
                    } else {
                        for (auto& rseg : restSegments) {
                            rseg.startChar += newEnd;
                            rseg.endChar   += newEnd;
                            currentSegments_.push_back(std::move(rseg));
                        }
                    }
                }

                syncForcedBoundaries();
                selectedIndex_ = 0;
                buildSegmentCandidateList();

                if (!currentSegmentCandidates_.empty()) {
                    currentSegments_[static_cast<size_t>(focusedSegmentIndex_)].word = currentSegmentCandidates_[0];
                }
            }
            return snapshot(true);
        }

        // 左右: No-Enter Navigation
        if ((isLeft || isRight) && !hasShift && !currentSegments_.empty()) {
            if (selectedIndex_ >= 0 && selectedIndex_ < static_cast<int>(currentSegmentCandidates_.size())) {
                if (!isCurrentSelectionWhole()) {
                    currentSegments_[static_cast<size_t>(focusedSegmentIndex_)].word =
                        currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)];
                } else if (selectedIndex_ > 0) {
                    return snapshot(true, commitCurrentSelection());
                }
            }

            const int nSeg = static_cast<int>(currentSegments_.size());
            if (isRight) {
                if (focusedSegmentIndex_ + 1 >= nSeg) {
                    segmentEdited_ = true;
                    return snapshot(true, commitCurrentSelection());
                }
                segmentEdited_ = true;
                ++focusedSegmentIndex_;
            } else {
                segmentEdited_       = true;
                focusedSegmentIndex_ = (focusedSegmentIndex_ - 1 + nSeg) % nSeg;
            }

            selectedIndex_ = 0;
            buildSegmentCandidateList();
            return snapshot(true);
        }

        if (isTab || isSpace || isDown) {
            if (!currentSegmentCandidates_.empty()) {
                selectedIndex_ = (selectedIndex_ + 1) % static_cast<int>(currentSegmentCandidates_.size());
                if (!isCurrentSelectionWhole() &&
                    selectedIndex_ < static_cast<int>(candidateCharLengths_.size())) {
                    segmentEdited_ = true;
                    resegmentFromFocused(
                        candidateCharLengths_[static_cast<size_t>(selectedIndex_)],
                        currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)]);
                }
                showCandidatePopup_ = true;
            }
            return snapshot(true);
        }

        if (isUp) {
            if (!currentSegmentCandidates_.empty()) {
                const int n    = static_cast<int>(currentSegmentCandidates_.size());
                selectedIndex_ = (selectedIndex_ - 1 + n) % n;
                if (!isCurrentSelectionWhole() &&
                    selectedIndex_ < static_cast<int>(candidateCharLengths_.size())) {
                    segmentEdited_ = true;
                    resegmentFromFocused(
                        candidateCharLengths_[static_cast<size_t>(selectedIndex_)],
                        currentSegmentCandidates_[static_cast<size_t>(selectedIndex_)]);
                }
                showCandidatePopup_ = true;
            }
            return snapshot(true);
        }

        if (isEnter) {
            return snapshot(true, commitCurrentSelection());
        }

        if (isEscape) {
            if (selectedIndex_ > 0) {
                selectedIndex_ = 0;
                buildSegmentCandidateList();
            } else {
                cancelConversionToInputting();
            }
            return snapshot(true);
        }

        if (isShiftUppercaseLetter) {
            std::string committed = commitCurrentSelection();
            insertShiftUppercase(shiftUppercaseChar);
            return snapshot(true, std::move(committed));
        }

        if (!hasCtrl && !hasAlt && isPrintable) {
            std::string committed = commitCurrentSelection();
            rawInput_ += ev.ascii;
            auto res = romajiConverter_.feed(ev.ascii);
            if (!res.committedKana.empty()) currentPreedit_ += res.committedKana;
            updateInputtingSuggestions();
            return snapshot(true, std::move(committed));
        }
    }

    return snapshot(false);
}

bool MokzSession::wouldConsume(const KeyEvent& ev) const noexcept {
    // 注意: handleKeyEvent の分岐構造を 1 対 1 で写した純粋判定。分岐を変更した場合は必ず同期すること
    // (tests/test_mokz_session.cpp の WouldConsumeMatchesHandleKeyEvent が全状態×全キーで整合を検証する)。
    const bool hasShift = ev.hasShift();
    const bool hasCtrl  = ev.hasCtrl();
    const bool hasAlt   = ev.hasAlt();

    const bool isSpace     = (ev.code == KeyCode::Space);
    const bool isEnter     = (ev.code == KeyCode::Enter);
    const bool isTab       = (ev.code == KeyCode::Tab);
    const bool isEscape    = (ev.code == KeyCode::Escape);
    const bool isBackSpace = (ev.code == KeyCode::BackSpace);
    const bool isLeft      = (ev.code == KeyCode::Left);
    const bool isRight     = (ev.code == KeyCode::Right);
    const bool isUp        = (ev.code == KeyCode::Up);
    const bool isDown      = (ev.code == KeyCode::Down);
    const bool isPageUp    = (ev.code == KeyCode::PageUp);
    const bool isPageDown  = (ev.code == KeyCode::PageDown);
    const bool isFnKey     = (ev.toFnKey() != FnKey::None);
    const bool isPrintable = (ev.code == KeyCode::PrintableAscii &&
                              ev.ascii >= 0x20 && ev.ascii <= 0x7E);

    const bool isShiftUppercaseLetter =
        !hasCtrl && !hasAlt && isPrintable &&
        ((ev.ascii >= 'A' && ev.ascii <= 'Z') ||
         (hasShift && ev.ascii >= 'a' && ev.ascii <= 'z'));

    int digitSelectIndex = -1;
    if (!hasCtrl && !hasAlt && !hasShift && isPrintable &&
        ev.ascii >= '1' && ev.ascii <= '9') {
        digitSelectIndex = static_cast<int>(ev.ascii - '1');
    }

    const bool isPurgeKey =
        (ev.code == KeyCode::Delete) ||
        (hasShift && isBackSpace) ||
        (hasCtrl && isPrintable && (ev.ascii == 'd' || ev.ascii == 'D'));

    const bool hasText       = !currentPreedit_.empty() || !romajiConverter_.pending().empty();
    const bool hasCandidates = !currentSegmentCandidates_.empty();
    const int  candidateCount = static_cast<int>(currentSegmentCandidates_.size());

    auto digitTargetValid = [&]() noexcept {
        if (digitSelectIndex < 0 || !hasCandidates) return false;
        const int pageOffset = (selectedIndex_ / CANDIDATE_PAGE_SIZE) * CANDIDATE_PAGE_SIZE;
        return (pageOffset + digitSelectIndex) < candidateCount;
    };

    if (isFnKey && hasText) return true;

    if (currentMode_ == ImeMode::INPUTTING) {
        if (isPurgeKey && hasCandidates) return true;
        if (isBackSpace && !hasCtrl && !hasAlt) return hasText;
        if (isTab && hasText) return true;
        if (isSpace && hasText) return true;
        if (isEnter && hasText) return true;
        if (isEscape) return hasText;
        if (isShiftUppercaseLetter) return true;
        if (!hasCtrl && !hasAlt && isPrintable) return true;
        return false;
    }

    if (currentMode_ == ImeMode::CONVERT_STAGE1) {
        if (isPurgeKey && hasCandidates) return true;
        if (digitTargetValid()) return true;
        if ((isPageDown || isPageUp) && hasCandidates) return true;
        if (isBackSpace && !hasShift) return true;
        if (isSpace) return true;
        if ((isTab && !hasShift) || isDown) return true;
        if ((isTab && hasShift) || isUp) return true;
        if (isEnter || isRight) return true;
        if (isEscape) return true;
        if (isShiftUppercaseLetter) return true;
        if (!hasCtrl && !hasAlt && isPrintable) return true;
        return false;
    }

    if (currentMode_ == ImeMode::CONVERT_STAGE2) {
        const bool hasSegments = !currentSegments_.empty();
        if (isPurgeKey && hasCandidates) return true;
        if (digitTargetValid()) return true;
        if ((isPageDown || isPageUp) && hasCandidates) return true;
        if (isBackSpace && !hasShift) return true;
        if ((isLeft || isRight) && hasSegments) return true; // Shift 有無どちらも消費
        if (isTab || isSpace || isDown) return true;
        if (isUp) return true;
        if (isEnter) return true;
        if (isEscape) return true;
        if (isShiftUppercaseLetter) return true;
        if (!hasCtrl && !hasAlt && isPrintable) return true;
    }

    return false;
}

} // namespace mokz
