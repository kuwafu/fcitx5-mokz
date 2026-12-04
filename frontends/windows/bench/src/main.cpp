#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "mokz/engine_runtime.hpp"
#include "mokz/input/key_event.hpp"
#include "mokz/nlp/engine_workspace.hpp"
#include "mokz/session/mokz_session.hpp"

#include "mokz/ipc/messages.hpp"
#include "mokz/ipc/pipe_client.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct BenchPattern {
    const char* name;
    const char* label;
    const char* romaji;
};

constexpr BenchPattern kPatterns[] = {
    {"short",        "短文",       "kyouhaiitenkidesu"},
    {"medium",       "中文",       "watashihanihongononyuuryokutesutowoshiteimasu"},
    {"long",         "長文",       "kyouhaasakaraharetatamenikouendesanpowoshinagarashashinwotorimashita"},
    {"single_kanji", "単漢字展開", "kan"},
};

struct LatencyStats {
    double meanUs = 0.0;
    double p50Us  = 0.0;
    double p95Us  = 0.0;
    double p99Us  = 0.0;
    double minUs  = 0.0;
    double maxUs  = 0.0;
};

double percentileSorted(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    if (sorted.size() == 1) return sorted[0];
    const double idx = p * static_cast<double>(sorted.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(idx);
    const std::size_t hi = (std::min)(lo + 1, sorted.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] + (sorted[hi] - sorted[lo]) * frac;
}

LatencyStats computeStats(std::vector<double> samplesUs) {
    LatencyStats s{};
    if (samplesUs.empty()) return s;
    std::sort(samplesUs.begin(), samplesUs.end());
    const double sum = std::accumulate(samplesUs.begin(), samplesUs.end(), 0.0);
    s.meanUs = sum / static_cast<double>(samplesUs.size());
    s.p50Us  = percentileSorted(samplesUs, 0.50);
    s.p95Us  = percentileSorted(samplesUs, 0.95);
    s.p99Us  = percentileSorted(samplesUs, 0.99);
    s.minUs  = samplesUs.front();
    s.maxUs  = samplesUs.back();
    return s;
}

void printStatsRow(const char* label, const LatencyStats& s) {
    std::cout << std::fixed << std::setprecision(2)
              << "  " << std::left << std::setw(24) << label
              << " mean=" << std::setw(8) << s.meanUs << " us (" << std::setw(6) << std::setprecision(3) << (s.meanUs / 1000.0) << " ms)"
              << " | p50=" << std::setprecision(2) << std::setw(8) << s.p50Us << " us (" << std::setprecision(3) << (s.p50Us / 1000.0) << " ms)"
              << " | p95=" << std::setprecision(2) << std::setw(8) << s.p95Us << " us (" << std::setprecision(3) << (s.p95Us / 1000.0) << " ms)"
              << " | p99=" << std::setprecision(2) << std::setw(8) << s.p99Us << " us (" << std::setprecision(3) << (s.p99Us / 1000.0) << " ms)"
              << "\n";
}

double elapsedUs(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double, std::micro>(t1 - t0).count();
}

double elapsedMs(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

const char* simdDisplayName(std::string_view backend) {
    if (backend == "avx512") return "AVX-512 (avx512)";
    if (backend == "avx2")   return "AVX2+FMA (avx2)";
    if (backend == "scalar") return "Scalar (scalar)";
    return "Uninitialized";
}

std::string joinCorePreedit(const mokz::SessionOutput& out) {
    std::string s;
    for (const auto& seg : out.preeditSegments) s += seg.text;
    return s;
}

std::string joinIpcPreedit(const mokz::ipc::SessionSnapshot& snap) {
    std::string s;
    for (const auto& seg : snap.preedit) s += seg.text;
    return s;
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);

    std::filesystem::path dataDir = R"(C:\Program Files\Mokz\data)";
    int iterations = 1000;
    int warmup     = 20;
    bool skipIpc   = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--data-dir" && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (arg == "--iterations" && i + 1 < argc) {
            iterations = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--warmup" && i + 1 < argc) {
            warmup = std::max(0, std::atoi(argv[++i]));
        } else if (arg == "--skip-ipc") {
            skipIpc = true;
        }
    }

    std::cout << "=== mokz_bench (Release) ===\n";
    std::cout << "Data directory : " << dataDir.string() << "\n";
    std::cout << "Iterations     : " << iterations << " (warmup=" << warmup << ")\n\n";

    // 1 & 2. 個別コンポーネントロード計測 + SIMD ディスパッチ結果
    const std::filesystem::path dictPath     = dataDir / "dict.bin";
    const std::filesystem::path kenlmPath    = dataDir / "kenlm.binary";
    const std::filesystem::path rerankerPath = dataDir / "reranker.bin";

    std::cout << "[1] Dictionary & Model Load Timing\n";
    {
        std::error_code ec;
        std::cout << "  Files: dict.bin=" << std::filesystem::file_size(dictPath, ec) << " B"
                  << ", kenlm.binary=" << std::filesystem::file_size(kenlmPath, ec) << " B"
                  << ", reranker.bin=" << std::filesystem::file_size(rerankerPath, ec) << " B\n";

        hp_ime::Stage1Engine stage1;
        const auto t0 = Clock::now();
        const bool ok1 = stage1.init(dictPath, kenlmPath);
        const auto t1 = Clock::now();
        const double stage1Ms = elapsedMs(t0, t1);
        std::cout << std::fixed << std::setprecision(3)
                  << "  Stage1Engine::init (dict.bin + kenlm.binary) : "
                  << (ok1 ? "OK" : "FAILED") << " (" << stage1Ms << " ms)\n";
        if (!ok1) return 1;

        hp_ime::RerankerEngine reranker;
        const auto t2 = Clock::now();
        const bool ok2 = reranker.init(rerankerPath);
        const auto t3 = Clock::now();
        const double rerankerMs = elapsedMs(t2, t3);
        std::cout << "  RerankerEngine::init (reranker.bin)          : "
                  << (ok2 ? "OK" : "FAILED") << " (" << rerankerMs << " ms)\n";
        if (!ok2) return 1;

        std::cout << "  First-pass Combined (Stage1 + Reranker)      : "
                  << (stage1Ms + rerankerMs) << " ms\n";
        std::cout << "  x86 SIMD Dispatch                            : "
                  << simdDisplayName(reranker.activeBackendName()) << "\n";
    }

    mokz::EngineRuntime runtime;
    const auto rt0 = Clock::now();
    const bool rtOk = runtime.initEnginesOnly(dataDir);
    const auto rt1 = Clock::now();
    std::cout << std::fixed << std::setprecision(3)
              << "  EngineRuntime::initEnginesOnly (warm reload) : "
              << (rtOk ? "OK" : "FAILED") << " (" << elapsedMs(rt0, rt1) << " ms)\n";
    std::cout << "  Active Reranker Backend                      : "
              << simdDisplayName(runtime.reranker().activeBackendName()) << "\n\n" << std::flush;
    if (!rtOk) return 1;

    // 3. 変換エンジン単体ベンチマーク
    std::cout << "[2] Core Conversion Engine Benchmark (Romaji -> Viterbi -> GRU Reranker -> Candidates)\n";
    {
        auto workspace = std::make_unique<mokz::EngineWorkspace>();
        mokz::MokzSession session(runtime, *workspace);

        for (const auto& pat : kPatterns) {
            std::string samplePreedit;
            std::string sampleTopCand;
            std::size_t sampleCandCount = 0;

            auto runOnce = [&](double& outTotalUs, double& outSpaceUs) {
                session.reset();
                const auto tTotal0 = Clock::now();
                for (const char* p = pat.romaji; *p != '\0'; ++p) {
                    mokz::KeyEvent ev{};
                    ev.code      = mokz::KeyCode::PrintableAscii;
                    ev.modifiers = mokz::KeyMod_None;
                    ev.ascii     = *p;
                    (void)session.handleKeyEvent(ev);
                }
                const auto tSpace0 = Clock::now();
                mokz::KeyEvent sp{};
                sp.code = mokz::KeyCode::Space;
                auto out = session.handleKeyEvent(sp);
                const auto tEnd = Clock::now();

                outTotalUs = elapsedUs(tTotal0, tEnd);
                outSpaceUs = elapsedUs(tSpace0, tEnd);
                return out;
            };

            for (int w = 0; w < warmup; ++w) {
                double dummy1 = 0.0, dummy2 = 0.0;
                auto out = runOnce(dummy1, dummy2);
                if (w == 0) {
                    samplePreedit   = joinCorePreedit(out);
                    sampleCandCount = out.candidates.items.size();
                    if (!out.candidates.items.empty()) sampleTopCand = out.candidates.items[0];
                }
            }

            std::vector<double> totalSamples;
            std::vector<double> spaceSamples;
            totalSamples.reserve(static_cast<std::size_t>(iterations));
            spaceSamples.reserve(static_cast<std::size_t>(iterations));

            for (int it = 0; it < iterations; ++it) {
                double tUs = 0.0, sUs = 0.0;
                (void)runOnce(tUs, sUs);
                totalSamples.push_back(tUs);
                spaceSamples.push_back(sUs);
            }

            std::cout << "  Pattern [" << pat.name << " / " << pat.label << "] romaji=\"" << pat.romaji
                      << "\" (" << std::strlen(pat.romaji) << " keys)"
                      << " -> preedit=\"" << samplePreedit << "\""
                      << ", top=\"" << sampleTopCand << "\", cands=" << sampleCandCount << "\n";
            printStatsRow("Total (Romaji+Space)", computeStats(std::move(totalSamples)));
            printStatsRow("Space only (Conv)", computeStats(std::move(spaceSamples)));
            std::cout << std::flush;
        }
        std::cout << "\n";
    }

    // 4. Named Pipe 経由 E2E レイテンシベンチマーク
    if (!skipIpc) {
        std::cout << "[3] Named Pipe E2E Benchmark (via running mokz_server.exe)\n";
        mokz::ipc::PipeClientConfig cfg;
        cfg.connectTimeoutMs = 1000;
        cfg.rpcTimeoutMs     = 5000;
        cfg.enableAutoStart  = false;

        mokz::ipc::PipeClient client(cfg);
        std::uint32_t winErr = 0;
        const auto connErr = client.connect(&winErr);
        if (connErr != mokz::ipc::RpcError::Ok) {
            std::cout << "  ERROR: Failed to connect to mokz_server.exe ("
                      << mokz::ipc::rpcErrorName(connErr) << ", winErr=" << winErr << ")\n";
            return 2;
        }

        const auto pingRes = client.ping(0x12345678ULL);
        if (!pingRes.ok()) {
            std::cout << "  ERROR: Ping failed (" << mokz::ipc::rpcErrorName(pingRes.error) << ")\n";
            return 2;
        }
        std::cout << "  Connected to mokz_server.exe PID=" << pingRes.value.serverPid
                  << ", enginesReady="
                  << ((pingRes.value.serverFlags & mokz::ipc::kServerFlagEnginesReady) ? "true" : "false")
                  << ", activeSessions=" << pingRes.value.activeSessions << "\n";

        // Baseline PING RPC round-trip (1,000 iterations)
        {
            for (int w = 0; w < warmup; ++w) {
                if (!client.ping(static_cast<std::uint64_t>(w)).ok()) return 2;
            }
            std::vector<double> pingSamples;
            pingSamples.reserve(static_cast<std::size_t>(iterations));
            for (int it = 0; it < iterations; ++it) {
                const auto p0 = Clock::now();
                const auto pr = client.ping(static_cast<std::uint64_t>(it + 1));
                const auto p1 = Clock::now();
                if (!pr.ok()) return 2;
                pingSamples.push_back(elapsedUs(p0, p1));
            }
            printStatsRow("Baseline PING RPC", computeStats(std::move(pingSamples)));
            std::cout << std::flush;
        }

        mokz::ipc::CreateSessionRequest csReq;
        csReq.clientPid  = GetCurrentProcessId();
        csReq.clientArch = mokz::ipc::currentClientArch();
        csReq.clientName = "mokz_bench";
        const auto csRes = client.createSession(csReq);
        if (!csRes.ok() || csRes.value.status != mokz::ipc::Status::Ok) {
            std::cout << "  ERROR: CreateSession failed (" << mokz::ipc::rpcErrorName(csRes.error) << ")\n";
            return 2;
        }
        const std::uint64_t sessionId = csRes.value.sessionId;
        std::cout << "  Session created: sessionId=" << sessionId << "\n";

        for (const auto& pat : kPatterns) {
            std::string samplePreedit;
            std::string sampleTopCand;
            std::size_t sampleCandCount = 0;

            auto runOnceIpc = [&](double& outTotalUs, double& outSpaceUs) -> bool {
                const auto cancelRes = client.commitAction(sessionId, mokz::ipc::CommitActionKind::Cancel);
                if (!cancelRes.ok()) return false;

                const auto tTotal0 = Clock::now();
                for (const char* p = pat.romaji; *p != '\0'; ++p) {
                    mokz::ipc::KeyEvent ev{};
                    ev.code      = mokz::ipc::KeyCode::PrintableAscii;
                    ev.modifiers = mokz::ipc::kModNone;
                    ev.ascii     = static_cast<std::uint8_t>(*p);
                    const auto res = client.keyEvent(sessionId, ev);
                    if (!res.ok()) return false;
                }
                const auto tSpace0 = Clock::now();
                mokz::ipc::KeyEvent sp{};
                sp.code = mokz::ipc::KeyCode::Space;
                const auto spRes = client.keyEvent(sessionId, sp);
                const auto tEnd = Clock::now();
                if (!spRes.ok()) return false;

                outTotalUs = elapsedUs(tTotal0, tEnd);
                outSpaceUs = elapsedUs(tSpace0, tEnd);
                if (samplePreedit.empty()) {
                    samplePreedit   = joinIpcPreedit(spRes.value.snapshot);
                    sampleCandCount = spRes.value.snapshot.candidates.items.size();
                    if (!spRes.value.snapshot.candidates.items.empty()) {
                        sampleTopCand = spRes.value.snapshot.candidates.items[0];
                    }
                }
                return true;
            };

            for (int w = 0; w < warmup; ++w) {
                double d1 = 0.0, d2 = 0.0;
                if (!runOnceIpc(d1, d2)) {
                    std::cout << "  ERROR: IPC warmup failed\n";
                    return 2;
                }
            }

            std::vector<double> totalSamples;
            std::vector<double> spaceSamples;
            totalSamples.reserve(static_cast<std::size_t>(iterations));
            spaceSamples.reserve(static_cast<std::size_t>(iterations));

            for (int it = 0; it < iterations; ++it) {
                double tUs = 0.0, sUs = 0.0;
                if (!runOnceIpc(tUs, sUs)) {
                    std::cout << "  ERROR: IPC iteration " << it << " failed\n";
                    return 2;
                }
                totalSamples.push_back(tUs);
                spaceSamples.push_back(sUs);
            }

            std::cout << "  Pattern [" << pat.name << " / " << pat.label << "] romaji=\"" << pat.romaji
                      << "\" (" << std::strlen(pat.romaji) << " keys)"
                      << " -> preedit=\"" << samplePreedit << "\""
                      << ", top=\"" << sampleTopCand << "\", cands=" << sampleCandCount << "\n";
            printStatsRow("E2E Total (Romaji+Space)", computeStats(std::move(totalSamples)));
            printStatsRow("E2E Space RPC", computeStats(std::move(spaceSamples)));
            std::cout << std::flush;
        }

        (void)client.destroySession(sessionId);
        client.disconnect();
    }

    return 0;
}
