#pragma once

#include <memory>
#include <reranker_engine.hpp>
#include <stage1_engine.hpp>

namespace mokz {

// セッション単位（またはスレッド単位）で保持するヒープ確保スクラッチパッド。
// 変換実行時のスタック消費を数 KiB 以下に抑えつつ、並列変換を完全ロックフリーにする。
class EngineWorkspace {
public:
    EngineWorkspace()
        : stage1_(std::make_unique<hp_ime::Stage1Workspace>()),
          reranker_(std::make_unique<hp_ime::RerankerWorkspace>()) {}

    hp_ime::Stage1Workspace& stage1() noexcept { return *stage1_; }
    hp_ime::RerankerWorkspace& reranker() noexcept { return *reranker_; }

private:
    std::unique_ptr<hp_ime::Stage1Workspace>   stage1_;
    std::unique_ptr<hp_ime::RerankerWorkspace> reranker_;
};

} // namespace mokz
