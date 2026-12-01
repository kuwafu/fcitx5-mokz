#include "mokz/server/session_manager.hpp"

#include <limits>
#include <vector>

namespace mokz::server {

SessionManager::SessionManager(mokz::EngineRuntime& runtime, SessionManagerConfig config)
    : runtime_(runtime), config_(config) {
    std::uint64_t seed = static_cast<std::uint64_t>(
        Clock::now().time_since_epoch().count());
    seed ^= reinterpret_cast<std::uintptr_t>(this);
    try {
        std::random_device rd;
        seed ^= (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
    } catch (...) {}
    fallbackRng_.seed(seed);
}

std::shared_ptr<SessionManager::ConnectionSlot>
SessionManager::getOrCreateConnectionLocked(std::uint64_t connectionId) {
    auto it = connections_.find(connectionId);
    if (it != connections_.end()) {
        return it->second;
    }
    auto slot = std::make_shared<ConnectionSlot>();
    slot->connectionId = connectionId;
    connections_.emplace(connectionId, slot);
    return slot;
}

std::uint64_t SessionManager::generateSessionIdLocked() {
    auto nextRandom64 = [&]() -> std::uint64_t {
        try {
            std::random_device rd;
            const std::uint64_t hi = static_cast<std::uint64_t>(rd());
            const std::uint64_t lo = static_cast<std::uint64_t>(rd());
            return (hi << 32) | lo;
        } catch (...) {
            return fallbackRng_();
        }
    };

    for (int attempt = 0; attempt < 64; ++attempt) {
        const std::uint64_t id = nextRandom64();
        if (id != 0 && sessions_.find(id) == sessions_.end()) {
            return id;
        }
    }

    // 極端にまれなフォールバック
    std::uint64_t id = fallbackRng_();
    while (id == 0 || sessions_.find(id) != sessions_.end()) {
        ++id;
    }
    return id;
}

void SessionManager::registerConnection(std::uint64_t connectionId) {
    std::lock_guard lock(mutex_);
    (void)getOrCreateConnectionLocked(connectionId);
}

std::size_t SessionManager::destroyConnectionSessions(std::uint64_t connectionId) {
    std::shared_ptr<ConnectionSlot>                connSlot;
    std::vector<std::shared_ptr<SessionEntry>>     removed;

    {
        std::lock_guard lock(mutex_);
        auto cit = connections_.find(connectionId);
        if (cit != connections_.end()) {
            connSlot = std::move(cit->second);
            connections_.erase(cit);
        }

        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (it->second->connectionId == connectionId) {
                removed.push_back(std::move(it->second));
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
        if (connSlot) {
            connSlot->sessionCount = 0;
        }
    }

    const std::size_t count = removed.size();
    if (connSlot) {
        // この接続の実行ロックを取ってから全 MokzSession を破棄し、その後 EngineWorkspace を解放する
        std::lock_guard execLock(connSlot->execMutex);
        removed.clear();
    } else {
        removed.clear();
    }
    connSlot.reset();
    return count;
}

ipc::Status SessionManager::createSession(std::uint64_t connectionId,
                                          const ipc::CreateSessionRequest& req,
                                          std::uint64_t& outSessionId,
                                          mokz::SessionOutput& outInitialSnapshot) {
    outSessionId       = 0;
    outInitialSnapshot = mokz::SessionOutput{};

    std::shared_ptr<ConnectionSlot> connSlot;
    {
        std::lock_guard lock(mutex_);
        if (sessions_.size() >= config_.maxTotalSessions) {
            return ipc::Status::SessionLimitExceeded;
        }
        connSlot = getOrCreateConnectionLocked(connectionId);
        if (connSlot->sessionCount >= config_.maxSessionsPerConnection) {
            return ipc::Status::SessionLimitExceeded;
        }

        auto entry          = std::make_shared<SessionEntry>();
        entry->sessionId    = generateSessionIdLocked();
        entry->connectionId = connectionId;
        entry->clientPid    = req.clientPid;
        entry->clientArch   = req.clientArch;
        entry->clientName   = req.clientName;
        entry->owner        = connSlot;
        entry->session      = std::make_unique<mokz::MokzSession>(runtime_, connSlot->workspace);
        entry->lastActive   = Clock::now();

        outSessionId       = entry->sessionId;
        outInitialSnapshot = entry->session->snapshot(false);

        sessions_.emplace(entry->sessionId, std::move(entry));
        ++connSlot->sessionCount;
    }

    return ipc::Status::Ok;
}

ipc::Status SessionManager::destroySession(std::uint64_t connectionId, std::uint64_t sessionId) {
    std::shared_ptr<SessionEntry> entry;
    {
        std::lock_guard lock(mutex_);
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end() || it->second->connectionId != connectionId) {
            return ipc::Status::UnknownSession;
        }
        entry = std::move(it->second);
        sessions_.erase(it);
        if (entry->owner && entry->owner->sessionCount > 0) {
            --entry->owner->sessionCount;
        }
    }

    if (entry && entry->owner) {
        auto owner = entry->owner;
        std::lock_guard execLock(owner->execMutex);
        entry.reset();
    }
    return ipc::Status::Ok;
}

void SessionManager::discardSession(std::uint64_t connectionId, std::uint64_t sessionId) {
    (void)destroySession(connectionId, sessionId);
}

template <class Fn>
ipc::Status SessionManager::withSession(std::uint64_t connectionId, std::uint64_t sessionId, Fn&& fn) {
    std::shared_ptr<SessionEntry> entry;
    {
        std::lock_guard lock(mutex_);
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end() || it->second->connectionId != connectionId) {
            return ipc::Status::UnknownSession;
        }
        entry = it->second;
        ++entry->inFlight;
        entry->lastActive = Clock::now();
    }

    struct InFlightGuard {
        SessionManager*               self;
        std::shared_ptr<SessionEntry> entry;
        ~InFlightGuard() noexcept {
            std::lock_guard lock(self->mutex_);
            if (entry->inFlight > 0) {
                --entry->inFlight;
            }
            entry->lastActive = Clock::now();
        }
    } guard{this, entry};

    // SessionManager::mutex_ を解放した状態で接続専用 execMutex のみ取得するため、
    // 他接続の変換とは完全に並列実行される。
    std::lock_guard execLock(entry->owner->execMutex);
    fn(*entry->session);
    return ipc::Status::Ok;
}

ipc::Status SessionManager::testKeyEvent(std::uint64_t connectionId,
                                         std::uint64_t sessionId,
                                         const mokz::KeyEvent& ev,
                                         mokz::SessionOutput& outSnapshot) {
    outSnapshot = mokz::SessionOutput{};
    return withSession(connectionId, sessionId, [&](mokz::MokzSession& s) {
        const bool consumed = s.wouldConsume(ev);
        outSnapshot         = s.snapshot(consumed);
    });
}

ipc::Status SessionManager::handleKeyEvent(std::uint64_t connectionId,
                                           std::uint64_t sessionId,
                                           const mokz::KeyEvent& ev,
                                           mokz::SessionOutput& outSnapshot) {
    outSnapshot = mokz::SessionOutput{};
    return withSession(connectionId, sessionId, [&](mokz::MokzSession& s) {
        outSnapshot = s.handleKeyEvent(ev);
    });
}

ipc::Status SessionManager::selectCandidate(std::uint64_t connectionId,
                                            std::uint64_t sessionId,
                                            std::uint32_t index,
                                            mokz::SessionOutput& outSnapshot) {
    outSnapshot = mokz::SessionOutput{};
    if (index > static_cast<std::uint32_t>((std::numeric_limits<int>::max)())) {
        return ipc::Status::MalformedRequest;
    }
    return withSession(connectionId, sessionId, [&](mokz::MokzSession& s) {
        outSnapshot = s.selectCandidate(static_cast<int>(index));
    });
}

ipc::Status SessionManager::commitAction(std::uint64_t connectionId,
                                         std::uint64_t sessionId,
                                         ipc::CommitActionKind action,
                                         mokz::SessionOutput& outSnapshot) {
    outSnapshot = mokz::SessionOutput{};
    return withSession(connectionId, sessionId, [&](mokz::MokzSession& s) {
        switch (action) {
        case ipc::CommitActionKind::Commit:
            outSnapshot = s.commitOnDeactivate();
            break;
        case ipc::CommitActionKind::Cancel:
            outSnapshot = s.reset();
            break;
        case ipc::CommitActionKind::QueryState:
            outSnapshot = s.snapshot(false);
            break;
        }
    });
}

std::size_t SessionManager::reapIdleSessions(Clock::time_point now) {
    if (config_.idleTtl.count() <= 0) return 0;

    std::vector<std::shared_ptr<SessionEntry>> expired;
    {
        std::lock_guard lock(mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            auto& entry = it->second;
            if (entry->inFlight == 0 && (now - entry->lastActive) >= config_.idleTtl) {
                if (entry->owner && entry->owner->sessionCount > 0) {
                    --entry->owner->sessionCount;
                }
                expired.push_back(std::move(entry));
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // mutex_ の外で破棄する（各 entry は owner を保持しているため workspace 寿命は安全）
    const std::size_t count = expired.size();
    expired.clear();
    return count;
}

void SessionManager::clearAll() {
    std::unordered_map<std::uint64_t, std::shared_ptr<SessionEntry>>   oldSessions;
    std::unordered_map<std::uint64_t, std::shared_ptr<ConnectionSlot>> oldConns;
    {
        std::lock_guard lock(mutex_);
        oldSessions.swap(sessions_);
        oldConns.swap(connections_);
    }
    // 必ずセッションを先に破棄し、その後接続ワークスペースを破棄する
    oldSessions.clear();
    oldConns.clear();
}

std::uint32_t SessionManager::activeSessionCount() const noexcept {
    std::lock_guard lock(mutex_);
    return static_cast<std::uint32_t>(sessions_.size());
}

std::uint32_t SessionManager::activeConnectionCount() const noexcept {
    std::lock_guard lock(mutex_);
    return static_cast<std::uint32_t>(connections_.size());
}

} // namespace mokz::server
