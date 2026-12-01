#include "mokz/engine_runtime.hpp"

namespace mokz {

EngineRuntime::~EngineRuntime() {
    saveHistory();
}

bool EngineRuntime::initEnginesOnly(const std::filesystem::path& dataDir) {
    enginesReady_ = false;
    if (dataDir.empty()) return false;

    const std::filesystem::path dictPath     = dataDir / "dict.bin";
    const std::filesystem::path kenlmPath    = dataDir / "kenlm.binary";
    const std::filesystem::path rerankerPath = dataDir / "reranker.bin";

    if (!stage1_.init(dictPath, kenlmPath)) {
        return false;
    }
    if (!reranker_.init(rerankerPath)) {
        return false;
    }
    enginesReady_ = true;
    return true;
}

void EngineRuntime::initHistoryOnly(const std::filesystem::path& userDataDir) {
    if (userDataDir.empty()) {
        history_.initFromDefaultDir();
    } else {
        history_.initFromDirectory(userDataDir);
    }
}

bool EngineRuntime::init(const std::filesystem::path& dataDir,
                         const std::filesystem::path& userDataDir) {
    initHistoryOnly(userDataDir);
    return initEnginesOnly(dataDir);
}

void EngineRuntime::saveHistory() const {
    history_.save();
}

} // namespace mokz
