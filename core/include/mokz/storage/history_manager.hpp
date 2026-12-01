#pragma once

#include "mokz/platform/storage_paths.hpp"
#include "mokz/storage/decay_history.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>

namespace mokz {

class HistoryManager {
public:
    static constexpr size_t MAX_UNI_HISTORY       = 1000;
    static constexpr size_t MAX_BI_PER_WORD       = 5;
    static constexpr size_t MAX_LOAD_HISTORY_SIZE = 200;

    // 既定のユーザーデータディレクトリからロードする
    void initFromDefaultDir() {
        initFromDirectory(platform::defaultUserDataDir());
    }

    // 任意のディレクトリを指定してロードする（テスト・サーバー注入用）
    void initFromDirectory(const std::filesystem::path& userDir) {
        std::unique_lock lock(mutex_);
        commitHistory_.clear();
        bigramHistory_.clear();
        lastCommittedWord_.clear();
        decayHistory_ = DecayHistory{};

        if (userDir.empty()) {
            historyPath_.clear();
            decayHistoryPath_.clear();
            lockPath_.clear();
            return;
        }

        historyPath_      = userDir / "user_history.dat";
        decayHistoryPath_ = userDir / "user_history.dat.decay";
        lockPath_         = userDir / "user_history.lock";

        platform::ScopedFileLock fileLock(lockPath_);

        std::error_code ec;
        if (std::filesystem::exists(historyPath_, ec)) {
            loadHistoryLocked();
        }
        if (std::filesystem::exists(decayHistoryPath_, ec)) {
            decayHistory_.load(decayHistoryPath_);
        }
    }

    void save() const {
        std::shared_lock lock(mutex_);
        saveDecayLocked();
    }

    void recordCommit(const std::string& yomi, const std::string& word) {
        if (!DecayHistory::isLearnableWord(yomi, word)) return;

        std::unique_lock lock(mutex_);
        decayHistory_.recordCommit(yomi, word);

        if (!historyPath_.empty()) {
            platform::ScopedFileLock fileLock(lockPath_);
            appendHistoryRecordLocked(1, yomi, word);
        }

        auto it = std::find_if(commitHistory_.begin(), commitHistory_.end(),
            [&](const std::pair<std::string, std::string>& entry) {
                return entry.first == yomi && entry.second == word;
            });
        if (it != commitHistory_.end()) commitHistory_.erase(it);
        commitHistory_.push_front(std::make_pair(yomi, word));
        while (commitHistory_.size() > MAX_UNI_HISTORY) commitHistory_.pop_back();

        if (!lastCommittedWord_.empty() && lastCommittedWord_.size() <= 24) {
            auto& nextWords = bigramHistory_[lastCommittedWord_];
            if (std::find(nextWords.begin(), nextWords.end(), word) == nextWords.end()) {
                nextWords.push_back(word);
                while (nextWords.size() > MAX_BI_PER_WORD) nextWords.pop_back();
            }
            if (!historyPath_.empty()) {
                platform::ScopedFileLock fileLock(lockPath_);
                appendHistoryRecordLocked(2, lastCommittedWord_, word);
            }
        }

        lastCommittedWord_ = word;
        saveDecayLocked();
    }

    void purgeWord(const std::string& targetWord) {
        if (targetWord.empty()) return;

        std::unique_lock lock(mutex_);
        decayHistory_.removeEntry(targetWord);
        saveDecayLocked();

        commitHistory_.erase(
            std::remove_if(commitHistory_.begin(), commitHistory_.end(),
                [&](const auto& item) { return item.second == targetWord; }),
            commitHistory_.end());

        bigramHistory_.erase(targetWord);
        for (auto& [prev, nextList] : bigramHistory_) {
            (void)prev;
            nextList.erase(std::remove(nextList.begin(), nextList.end(), targetWord), nextList.end());
        }

        rewriteHistoryFileLocked();
    }

    // スレッド安全な参照用 API（読み取りロック下でスナップショットを返す）
    std::vector<std::string> getDecayExact(const std::string& yomi) const {
        std::shared_lock lock(mutex_);
        return decayHistory_.getWordsForExact(yomi);
    }

    std::vector<std::string> getDecayPrefix(const std::string& prefix) const {
        std::shared_lock lock(mutex_);
        return decayHistory_.getWordsForPrefix(prefix);
    }

    std::vector<std::string> getCommitExact(const std::string& yomi) const {
        std::shared_lock lock(mutex_);
        std::vector<std::string> res;
        for (const auto& entry : commitHistory_) {
            if (entry.first == yomi) res.push_back(entry.second);
        }
        return res;
    }

    std::vector<std::string> getCommitPrefix(const std::string& prefix) const {
        std::shared_lock lock(mutex_);
        std::vector<std::string> res;
        for (const auto& entry : commitHistory_) {
            if (entry.first.size() > prefix.size() &&
                entry.first.size() <= prefix.size() + 12 &&
                entry.first.rfind(prefix, 0) == 0) {
                res.push_back(entry.second);
            }
        }
        return res;
    }

    std::vector<std::pair<std::string, std::string>> getCommitHistorySnapshot() const {
        std::shared_lock lock(mutex_);
        return {commitHistory_.begin(), commitHistory_.end()};
    }

    std::string lastCommittedWord() const {
        std::shared_lock lock(mutex_);
        return lastCommittedWord_;
    }

private:
    static void writeBinaryString(std::ostream& out, const std::string& s) {
        const auto len = static_cast<std::uint16_t>(
            std::min<std::size_t>(s.size(), static_cast<std::size_t>(65535)));
        out.write(reinterpret_cast<const char*>(&len), sizeof(len));
        if (len > 0) {
            out.write(s.data(), static_cast<std::streamsize>(len));
        }
    }

    static bool readBinaryString(std::istream& in, std::string& s) {
        std::uint16_t len = 0;
        if (!in.read(reinterpret_cast<char*>(&len), sizeof(len))) return false;
        s.resize(len);
        if (len > 0 && !in.read(s.data(), static_cast<std::streamsize>(len))) return false;
        return true;
    }

    void saveDecayLocked() const {
        if (decayHistoryPath_.empty()) return;
        try {
            platform::ScopedFileLock fileLock(lockPath_);
            std::error_code ec;
            if (decayHistoryPath_.has_parent_path()) {
                std::filesystem::create_directories(decayHistoryPath_.parent_path(), ec);
            }
            decayHistory_.save(decayHistoryPath_);
        } catch (...) {}
    }

    void appendHistoryRecordLocked(std::uint8_t type, const std::string& first, const std::string& second) const {
        if (historyPath_.empty()) return;
        try {
            std::error_code ec;
            if (historyPath_.has_parent_path()) {
                std::filesystem::create_directories(historyPath_.parent_path(), ec);
            }
            std::ofstream out(historyPath_, std::ios::binary | std::ios::app);
            if (!out) return;
            out.write(reinterpret_cast<const char*>(&type), sizeof(type));
            writeBinaryString(out, first);
            writeBinaryString(out, second);
        } catch (...) {}
    }

    void rewriteHistoryFileLocked() const {
        if (historyPath_.empty()) return;
        try {
            platform::ScopedFileLock fileLock(lockPath_);
            std::error_code ec;
            if (historyPath_.has_parent_path()) {
                std::filesystem::create_directories(historyPath_.parent_path(), ec);
            }
            std::filesystem::path tmpPath = historyPath_;
            tmpPath += ".tmp";
            {
                std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
                if (!out) return;
                for (const auto& entry : commitHistory_) {
                    const std::uint8_t type = 1;
                    out.write(reinterpret_cast<const char*>(&type), sizeof(type));
                    writeBinaryString(out, entry.first);
                    writeBinaryString(out, entry.second);
                }
                for (const auto& entry : bigramHistory_) {
                    for (const auto& next : entry.second) {
                        const std::uint8_t type = 2;
                        out.write(reinterpret_cast<const char*>(&type), sizeof(type));
                        writeBinaryString(out, entry.first);
                        writeBinaryString(out, next);
                    }
                }
                out.flush();
                if (!out.good()) return;
            }
            platform::atomicReplaceFile(tmpPath, historyPath_);
        } catch (...) {}
    }

    void loadHistoryLocked() {
        if (historyPath_.empty()) return;
        std::ifstream in(historyPath_, std::ios::binary);
        if (!in) return;

        bool purgedLong = false;
        std::uint8_t type = 0;
        while (in.read(reinterpret_cast<char*>(&type), sizeof(type))) {
            if (type == 1) {
                std::string yomi, word;
                if (!readBinaryString(in, yomi) || !readBinaryString(in, word)) break;
                if (yomi.empty() || word.empty()) continue;

                if (!DecayHistory::isLearnableWord(yomi, word)) {
                    purgedLong = true;
                    continue;
                }

                auto it = std::find_if(commitHistory_.begin(), commitHistory_.end(),
                    [&](const auto& entry) { return entry.first == yomi && entry.second == word; });
                if (it != commitHistory_.end()) commitHistory_.erase(it);
                commitHistory_.push_front(std::make_pair(std::move(yomi), std::move(word)));
            } else if (type == 2) {
                std::string prev, next;
                if (!readBinaryString(in, prev) || !readBinaryString(in, next)) break;
                if (prev.empty() || next.empty()) continue;
                if (prev.size() > 24 || next.size() > 24) {
                    purgedLong = true;
                    continue;
                }

                auto& nextWords = bigramHistory_[prev];
                if (std::find(nextWords.begin(), nextWords.end(), next) == nextWords.end()) {
                    nextWords.push_back(std::move(next));
                    while (nextWords.size() > MAX_BI_PER_WORD) nextWords.pop_back();
                }
            } else {
                break;
            }
        }
        in.close();
        while (commitHistory_.size() > MAX_LOAD_HISTORY_SIZE) commitHistory_.pop_back();
        if (purgedLong) {
            rewriteHistoryFileLocked();
        }
    }

    mutable std::shared_mutex mutex_;
    std::deque<std::pair<std::string, std::string>> commitHistory_;
    std::map<std::string, std::vector<std::string>> bigramHistory_;
    std::string lastCommittedWord_;
    std::filesystem::path historyPath_;
    std::filesystem::path decayHistoryPath_;
    std::filesystem::path lockPath_;
    DecayHistory decayHistory_;
};

} // namespace mokz
