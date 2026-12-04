#include "test_framework.hpp"

#include "mokz/ipc/binary_io.hpp"
#include "mokz/ipc/messages.hpp"
#include "mokz/ipc/pipe_names.hpp"
#include "mokz/ipc/protocol.hpp"
#include "mokz/ipc/utf8.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace mokz::ipc;

// ---------------------------------------------------------------------------
// 1. 24-byte 固定フレームヘッダ ABI 互換（固定幅 LE ゴールデンバイト列検証）
// ---------------------------------------------------------------------------
MOKZ_TEST(FrameHeaderFixedWidthLittleEndianGoldenBytes) {
    FrameHeader h;
    h.magic       = kMagic;           // 0x5A4B4F4D -> 'M','O','K','Z'
    h.version     = kProtocolVersion; // 1 -> 01 00
    h.msgType     = static_cast<std::uint16_t>(MsgType::KeyEvent); // 0x0202 -> 02 02
    h.flags       = kFlagResponse;    // 1 -> 01 00 00 00
    h.payloadSize = 0x00010203u;      // 03 02 01 00 (<= 256 KiB)
    h.requestId   = 0x0102030405060708ull;

    std::uint8_t raw[kFrameHeaderSize] = {};
    encodeFrameHeader(h, raw);

    const std::array<std::uint8_t, kFrameHeaderSize> expected = {
        0x4Du, 0x4Fu, 0x4Bu, 0x5Au, // magic "MOKZ"
        0x01u, 0x00u,               // version = 1
        0x02u, 0x02u,               // msg_type = 0x0202
        0x01u, 0x00u, 0x00u, 0x00u, // flags = kFlagResponse
        0x03u, 0x02u, 0x01u, 0x00u, // payload_size = 0x00010203
        0x08u, 0x07u, 0x06u, 0x05u, 0x04u, 0x03u, 0x02u, 0x01u, // request_id
    };
    EXPECT_TRUE(std::memcmp(raw, expected.data(), kFrameHeaderSize) == 0);

    FrameHeader decoded;
    EXPECT_EQ(decodeFrameHeader(raw, kFrameHeaderSize, decoded), HeaderError::None);
    EXPECT_EQ(decoded.magic, kMagic);
    EXPECT_EQ(decoded.version, kProtocolVersion);
    EXPECT_EQ(decoded.msgType, static_cast<std::uint16_t>(MsgType::KeyEvent));
    EXPECT_EQ(decoded.flags, static_cast<std::uint32_t>(kFlagResponse));
    EXPECT_EQ(decoded.payloadSize, 0x00010203u);
    EXPECT_EQ(decoded.requestId, 0x0102030405060708ull);
    EXPECT_TRUE(decoded.isResponse());
}

// ---------------------------------------------------------------------------
// 2. ヘッダ異常・境界値検証
// ---------------------------------------------------------------------------
MOKZ_TEST(FrameHeaderValidationAndBoundaries) {
    FrameHeader valid;
    valid.msgType     = static_cast<std::uint16_t>(MsgType::Ping);
    valid.payloadSize = kMaxPayloadSize; // ちょうど 256 KiB は許可
    valid.requestId   = 42;

    std::uint8_t raw[kFrameHeaderSize] = {};
    encodeFrameHeader(valid, raw);

    FrameHeader out;
    EXPECT_EQ(decodeFrameHeader(raw, kFrameHeaderSize, out), HeaderError::None);
    EXPECT_EQ(out.payloadSize, kMaxPayloadSize);

    // 24 byte 未満 / nullptr
    EXPECT_EQ(decodeFrameHeader(nullptr, kFrameHeaderSize, out), HeaderError::Truncated);
    EXPECT_EQ(decodeFrameHeader(raw, kFrameHeaderSize - 1, out), HeaderError::Truncated);

    // Bad magic
    std::uint8_t badMagic[kFrameHeaderSize];
    std::memcpy(badMagic, raw, kFrameHeaderSize);
    badMagic[0] ^= 0xFFu;
    EXPECT_EQ(decodeFrameHeader(badMagic, kFrameHeaderSize, out), HeaderError::BadMagic);

    // Version mismatch
    FrameHeader badVer = valid;
    badVer.version     = 2;
    encodeFrameHeader(badVer, raw);
    EXPECT_EQ(decodeFrameHeader(raw, kFrameHeaderSize, out), HeaderError::VersionMismatch);

    // Unknown flags
    FrameHeader badFlags = valid;
    badFlags.flags       = 0x80000000u;
    encodeFrameHeader(badFlags, raw);
    EXPECT_EQ(decodeFrameHeader(raw, kFrameHeaderSize, out), HeaderError::UnknownFlags);

    // Payload size > 256 KiB (256 KiB + 1)
    FrameHeader tooBig = valid;
    tooBig.payloadSize = kMaxPayloadSize + 1u;
    encodeFrameHeader(tooBig, raw);
    EXPECT_EQ(decodeFrameHeader(raw, kFrameHeaderSize, out), HeaderError::PayloadTooLarge);
}

// ---------------------------------------------------------------------------
// 3. 全メッセージ型のラウンドトリップ＋32/64bit 非依存バイト長検証
// ---------------------------------------------------------------------------
template <class T>
void assertRoundTrip(MsgType type, std::uint32_t flags, std::uint64_t reqId, const T& msg,
                     std::size_t expectedPayloadSize = static_cast<std::size_t>(-1)) {
    const auto frame = buildMessageFrame(type, flags, reqId, msg);
    EXPECT_FALSE(frame.empty());
    EXPECT_TRUE(frame.size() >= kFrameHeaderSize);

    FrameHeader hdr;
    EXPECT_EQ(decodeFrameHeader(frame.data(), frame.size(), hdr), HeaderError::None);
    EXPECT_EQ(hdr.type(), type);
    EXPECT_EQ(hdr.flags, flags);
    EXPECT_EQ(hdr.requestId, reqId);
    EXPECT_EQ(static_cast<std::size_t>(hdr.payloadSize), frame.size() - kFrameHeaderSize);
    if (expectedPayloadSize != static_cast<std::size_t>(-1)) {
        EXPECT_EQ(static_cast<std::size_t>(hdr.payloadSize), expectedPayloadSize);
    }

    T decoded{};
    EXPECT_TRUE(decodePayload(frame.data() + kFrameHeaderSize, hdr.payloadSize, decoded));
    EXPECT_EQ(decoded, msg);

    // 末尾に 1 バイト余剰ゴミを足すと必ず復号失敗すること
    std::vector<std::uint8_t> withTrailer(frame.begin() + static_cast<std::ptrdiff_t>(kFrameHeaderSize), frame.end());
    withTrailer.push_back(0x00);
    T trash{};
    EXPECT_FALSE(decodePayload(withTrailer, trash));
}

MOKZ_TEST(AllMessageTypesRoundTripAndWireSizes) {
    // PING (8 bytes)
    assertRoundTrip(MsgType::Ping, kFlagNone, 1, PingRequest{0xFEDCBA9876543210ull}, 8);

    // PONG (8 + 4*4 = 24 bytes)
    assertRoundTrip(MsgType::Pong, kFlagResponse, 1,
                    PongResponse{0xFEDCBA9876543210ull, 4321,
                                 kServerFlagEnginesReady | kServerFlagHistoryPersistent, 12, 3},
                    24);

    // CREATE_SESSION (4 + 1 + 4 + strlen)
    CreateSessionRequest createReq{9876, ClientArch::X86, "notepad.exe"};
    assertRoundTrip(MsgType::CreateSession, kFlagNone, 2, createReq, 4 + 1 + 4 + 11);

    // DESTROY_SESSION (8 bytes)
    assertRoundTrip(MsgType::DestroySession, kFlagNone, 3, DestroySessionRequest{0xAABBCCDDEEFF0011ull}, 8);

    // TEST_KEY_EVENT & KEY_EVENT (8 + 2 + 1 + 1 = 12 bytes)
    KeyEventRequest keyReq{0x1122334455667788ull, KeyEvent{KeyCode::PrintableAscii, kModShift, 'A'}};
    assertRoundTrip(MsgType::TestKeyEvent, kFlagNone, 4, keyReq, 12);
    assertRoundTrip(MsgType::KeyEvent, kFlagNone, 5, keyReq, 12);

    KeyEventRequest specialReq{0x1122334455667788ull, KeyEvent{KeyCode::Right, kModShift, 0}};
    assertRoundTrip(MsgType::KeyEvent, kFlagNone, 6, specialReq, 12);

    // Issue #14: Tab+数字 同時押し修飾フラグ kModTab ラウンドトリップ
    KeyEventRequest tabDigitReq{0x1122334455667788ull, KeyEvent{KeyCode::PrintableAscii, kModTab, '3'}};
    assertRoundTrip(MsgType::TestKeyEvent, kFlagNone, 61, tabDigitReq, 12);
    assertRoundTrip(MsgType::KeyEvent, kFlagNone, 62, tabDigitReq, 12);

    // SELECT_CANDIDATE (8 + 4 = 12 bytes)
    assertRoundTrip(MsgType::SelectCandidate, kFlagNone, 7, SelectCandidateRequest{42, 3}, 12);

    // COMMIT_ACTION (8 + 1 = 9 bytes)
    assertRoundTrip(MsgType::CommitAction, kFlagNone, 8, CommitActionRequest{42, CommitActionKind::Commit}, 9);
    assertRoundTrip(MsgType::CommitAction, kFlagNone, 9, CommitActionRequest{42, CommitActionKind::Cancel}, 9);
    assertRoundTrip(MsgType::CommitAction, kFlagNone, 10, CommitActionRequest{42, CommitActionKind::QueryState}, 9);
    assertRoundTrip(MsgType::CommitAction, kFlagNone, 101, CommitActionRequest{42, CommitActionKind::SetImeOpen}, 9);
    assertRoundTrip(MsgType::CommitAction, kFlagNone, 102, CommitActionRequest{42, CommitActionKind::SetImeClose}, 9);

    // SHUTDOWN_SERVER (0 bytes)
    assertRoundTrip(MsgType::ShutdownServer, kFlagNone, 11, ShutdownServerRequest{}, 0);

    // SESSION_STATE_RESP (日本語 UTF-8・複数文節・候補リスト・カーソル/モード拡張完全スナップショット)
    SessionStateResponse resp;
    resp.status                     = Status::Ok;
    resp.sessionId                  = 0x777788889999AAAAull;
    resp.snapshot.consumed          = true;
    resp.snapshot.mode              = ImeMode::ConvertStage2;
    resp.snapshot.hasComposition    = true;
    resp.snapshot.committedText     = "確定済み文字列😀";
    resp.snapshot.preedit = {
        {"今日は", PreeditStyle::Highlight},
        {"いい天気です", PreeditStyle::Underline},
    };
    resp.snapshot.candidates.visible       = true;
    resp.snapshot.candidates.selectedIndex = 1;
    resp.snapshot.candidates.pageSize      = 9;
    resp.snapshot.candidates.items         = {"今日は", "きょうは", "キョウハ"};
    resp.snapshot.charPos                  = 3;
    resp.snapshot.preeditCursorByte        = 9;
    resp.snapshot.activeSegmentIndex       = 1;
    resp.snapshot.tempAsciiMode            = true;
    resp.snapshot.pendingRomaji            = "k";
    resp.snapshot.imeOpen                  = false;
    assertRoundTrip(MsgType::SessionStateResp, kFlagResponse, 12, resp);
}

// ---------------------------------------------------------------------------
// 4. 破損・悪意ペイロード耐性（配列長 DoS・不正 UTF-8・境界超過・不正 enum）
// ---------------------------------------------------------------------------
MOKZ_TEST(CorruptedAndMaliciousPayloadsRejected) {
    // 1. UTF-8 検証（過剰長、サロゲート、U+10FFFF 超、NUL、途中切れ）
    EXPECT_TRUE(isValidUtf8(""));
    EXPECT_TRUE(isValidUtf8("Hello 日本語 😀"));
    EXPECT_FALSE(isValidUtf8(std::string_view("\x00", 1)));             // NUL
    EXPECT_FALSE(isValidUtf8(std::string_view("\xC0\xAF", 2)));         // overlong '/'
    EXPECT_FALSE(isValidUtf8(std::string_view("\xE0\x80\xAF", 3)));     // overlong 3-byte
    EXPECT_FALSE(isValidUtf8(std::string_view("\xED\xA0\x80", 3)));     // UTF-16 surrogate U+D800
    EXPECT_FALSE(isValidUtf8(std::string_view("\xF4\x90\x80\x80", 4))); // > U+10FFFF
    EXPECT_FALSE(isValidUtf8(std::string_view("\xE3\x81", 2)));         // truncated 'あ'
    EXPECT_FALSE(isValidUtf8(std::string_view("\x80", 1)));             // lone continuation

    // 2. session_id == 0 は要求側で拒否
    {
        BinaryWriter w(64);
        w.u64(0);
        DestroySessionRequest d;
        EXPECT_FALSE(decodePayload(w.data(), d));
    }

    // 3. KeyEvent の不整合（PrintableAscii で非印字 ascii、または非 PrintableAscii で ascii != 0）
    {
        KeyEvent bad1{KeyCode::PrintableAscii, kModNone, 0x01};
        KeyEvent bad2{KeyCode::Space, kModNone, ' '};
        KeyEvent bad3{static_cast<KeyCode>(999), kModNone, 0};
        KeyEvent bad4{KeyCode::Space, 0x80, 0};
        EXPECT_FALSE(isValidKeyEvent(bad1));
        EXPECT_FALSE(isValidKeyEvent(bad2));
        EXPECT_FALSE(isValidKeyEvent(bad3));
        EXPECT_FALSE(isValidKeyEvent(bad4));

        BinaryWriter w(64);
        w.u64(1);
        w.u16(static_cast<std::uint16_t>(KeyCode::Space));
        w.u8(0);
        w.u8('x'); // 非 PrintableAscii なのに ascii != 0
        KeyEventRequest kr;
        EXPECT_FALSE(decodePayload(w.data(), kr));
    }

    // 4. 配列長偽装 DoS（残り数バイトなのに preedit 配列長 = 0xFFFFFFFF や kMaxPreeditSegments+1）
    {
        BinaryWriter w(128);
        w.u32(0);     // status = Ok
        w.u64(1);     // session_id
        w.u8(1);      // consumed
        w.u8(0);      // mode
        w.u8(1);      // has_composition
        w.u32(0);     // committedText len = 0
        w.u32(0xFFFFFFFFu); // 巨大 n_segments
        SessionStateResponse r;
        EXPECT_FALSE(decodePayload(w.data(), r));
    }

    // 5. bool に 0/1 以外の値 (2)
    {
        BinaryWriter w(128);
        w.u32(0);
        w.u64(1);
        w.u8(2); // invalid bool
        w.u8(0);
        w.u8(0);
        w.u32(0);
        w.u32(0);
        w.u8(0);
        w.u32(0);
        w.u32(9);
        w.u32(0);
        SessionStateResponse r;
        EXPECT_FALSE(decodePayload(w.data(), r));
    }

    // 6. candidates.visible == true なのに items が空 / selectedIndex が範囲外
    {
        BinaryWriter w(128);
        w.u32(0);
        w.u64(1);
        w.u8(1);
        w.u8(0);
        w.u8(1);
        w.u32(0);
        w.u32(0);
        w.u8(1); // visible = true
        w.u32(0);
        w.u32(9);
        w.u32(0); // items empty!
        SessionStateResponse r;
        EXPECT_FALSE(decodePayload(w.data(), r));
    }

    // 7. CreateSessionRequest の不正 UTF-8 および clientName 256 byte 超過
    {
        BinaryWriter w(512);
        w.u32(100);
        w.u8(static_cast<std::uint8_t>(ClientArch::X64));
        w.u32(2);
        const std::uint8_t badUtf8[2] = {0xFFu, 0xFEu};
        w.bytes(badUtf8, 2);
        CreateSessionRequest cr;
        EXPECT_FALSE(decodePayload(w.data(), cr));

        CreateSessionRequest tooLong{100, ClientArch::X64, std::string(kMaxClientNameBytes + 1, 'a')};
        EXPECT_TRUE(buildMessageFrame(MsgType::CreateSession, kFlagNone, 1, tooLong).empty());
    }

    // 8. SelectCandidate の index 上限超過
    {
        BinaryWriter w(64);
        w.u64(1);
        w.u32(kMaxCandidateIndex + 1u);
        SelectCandidateRequest sr;
        EXPECT_FALSE(decodePayload(w.data(), sr));
    }

    // 9. 全切り詰め長でのファジング耐性（任意バイト途中切断でクラッシュしない）
    {
        SessionStateResponse resp;
        resp.status                  = Status::Ok;
        resp.sessionId               = 99;
        resp.snapshot.consumed       = true;
        resp.snapshot.mode           = ImeMode::ConvertStage1;
        resp.snapshot.hasComposition = true;
        resp.snapshot.preedit        = {{"にほんご", PreeditStyle::Highlight}};
        resp.snapshot.candidates     = {true, 0, 9, {"日本語", "にほんご"}};
        const auto frame = buildMessageFrame(MsgType::SessionStateResp, kFlagResponse, 7, resp);
        EXPECT_TRUE(frame.size() > kFrameHeaderSize);

        const std::size_t payloadLen = frame.size() - kFrameHeaderSize;
        for (std::size_t cut = 0; cut < payloadLen; ++cut) {
            SessionStateResponse out;
            EXPECT_FALSE(decodePayload(frame.data() + kFrameHeaderSize, cut, out));
        }
    }
}

// ---------------------------------------------------------------------------
// 5. UTF-8 安全切り詰め & Snapshot クランプ検証
// ---------------------------------------------------------------------------
MOKZ_TEST(TruncateUtf8AndClampSnapshot) {
    // "あいう" = 9 bytes (3+3+3)
    EXPECT_EQ(truncateUtf8("あいう", 9), std::string("あいう"));
    EXPECT_EQ(truncateUtf8("あいう", 8), std::string("あい"));
    EXPECT_EQ(truncateUtf8("あいう", 6), std::string("あい"));
    EXPECT_EQ(truncateUtf8("あいう", 4), std::string("あ"));
    EXPECT_EQ(truncateUtf8("あいう", 2), std::string(""));
    EXPECT_EQ(truncateUtf8("あいう", 0), std::string(""));

    SessionSnapshot snap;
    snap.preedit.resize(kMaxPreeditSegments + 5, {"a", PreeditStyle::Underline});
    snap.activeSegmentIndex       = 9999;
    snap.candidates.visible       = true;
    snap.candidates.selectedIndex = 9999;
    snap.candidates.pageSize      = 0;
    snap.candidates.items.resize(kMaxCandidates + 10, "候補");

    clampSnapshotToLimits(snap);
    EXPECT_EQ(snap.preedit.size(), static_cast<std::size_t>(kMaxPreeditSegments));
    EXPECT_EQ(snap.activeSegmentIndex, static_cast<std::uint32_t>(kMaxPreeditSegments - 1));
    EXPECT_EQ(snap.candidates.items.size(), static_cast<std::size_t>(kMaxCandidates));
    EXPECT_EQ(snap.candidates.selectedIndex, kMaxCandidates - 1u);
    EXPECT_EQ(snap.candidates.pageSize, 1u);

    BinaryWriter w(kMaxPayloadSize);
    EXPECT_TRUE(encode(w, snap));
}

// ---------------------------------------------------------------------------
// 6. SHA-256 / SID 検証 / パイプ命名 / AppContainer SDDL (0x0012019B) 検証
// ---------------------------------------------------------------------------
MOKZ_TEST(PipeNamingAndAppContainerSddlGeneration) {
    // NIST SHA-256 標準テストベクタ
    EXPECT_EQ(sha256Hex(""),
              std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    EXPECT_EQ(sha256Hex("abc"),
              std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    // 正常 SID と SDDL インジェクション文字列の拒否
    const std::string sid = "S-1-5-21-3623811015-3361044348-30300820-1013";
    EXPECT_TRUE(isValidSidString(sid));
    EXPECT_FALSE(isValidSidString(""));
    EXPECT_FALSE(isValidSidString("S-1-5-21-1000)(A;;GA;;;WD)")); // SDDL インジェクション試行
    EXPECT_FALSE(isValidSidString("S-1-"));
    EXPECT_FALSE(isValidSidString("BAD-1-5"));

    const std::string sidHash = hashUserSid(sid);
    EXPECT_TRUE(isValidSidHash(sidHash));
    EXPECT_EQ(sidHash.size(), static_cast<std::size_t>(16));

    // docs/WINDOWS_PORT.md §1.4 の命名規約一致
    EXPECT_EQ(formatPipeName(1, sidHash),
              std::string(R"(\\.\pipe\mokz-ipc-v1-1-)") + sidHash);
    EXPECT_EQ(formatServerMutexName(sidHash),
              std::string(R"(Local\mokz-server-mutex-v1-)") + sidHash);
    EXPECT_EQ(formatServerReadyEventName(sidHash),
              std::string(R"(Local\mokz-server-ready-v1-)") + sidHash);

    // SDDL 完全一致検証（Protected DACL + 0x0012019B [FILE_CREATE_PIPE_INSTANCE 除外] + AC + LPAC + Low IL SACL）
    EXPECT_EQ(kPipeAppContainerAccessMask & 0x0004u, 0u); // FILE_CREATE_PIPE_INSTANCE (0x0004) が含まれないこと
    EXPECT_EQ(kPipeAppContainerAccessMask, 0x0012019Bu);

    const std::string expectedSddl =
        "D:P(A;;GA;;;" + sid + ")(A;;0x0012019B;;;AC)(A;;0x0012019B;;;S-1-15-2-2)S:(ML;;NW;;;LW)";
    EXPECT_EQ(buildPipeSddl(sid), expectedSddl);
    EXPECT_EQ(buildPipeSddl("S-1-5-21-1000)(A;;GA;;;WD)"), std::string(""));

    EXPECT_EQ(buildOwnerOnlySddl(sid), "D:P(A;;GA;;;" + sid + ")");
    EXPECT_EQ(buildReadyEventSddl(sid),
              "D:P(A;;GA;;;" + sid + ")(A;;0x00100000;;;AC)(A;;0x00100000;;;S-1-15-2-2)S:(ML;;NW;;;LW)");
}

MOKZ_TEST_MAIN()
