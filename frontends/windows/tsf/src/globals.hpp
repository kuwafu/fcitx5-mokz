#pragma once

// Loader Lock 厳守: ここにはトリビアル初期化の POD / atomic のみ置く。
// DllMain でコンストラクタが走る非トリビアルなグローバルオブジェクトは一切禁止。

#include "tsf_compat.hpp"

#include <atomic>

namespace mokz::tsf {

extern HINSTANCE          g_hInst;
extern std::atomic<LONG>  g_dllRefCount;

inline void dllAddRef() noexcept {
    g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
}

inline void dllRelease() noexcept {
    g_dllRefCount.fetch_sub(1, std::memory_order_acq_rel);
}

} // namespace mokz::tsf
