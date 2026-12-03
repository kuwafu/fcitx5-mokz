#pragma once

#include "tsf_compat.hpp"

namespace mokz::tsf::guids {

// 日本語 (ja-JP) 言語 ID
inline constexpr LANGID kLangIdJapanese = 0x0411;

// Mokz TSF Text Input Processor 固有 CLSID:
// {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1001}
inline constexpr CLSID kClsidTextService = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x01}
};

// Mokz 日本語入力プロファイル GUID:
// {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1002}
inline constexpr GUID kProfileJapanese = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x02}
};

// DisplayAttribute GUID × 3:
// 1. 入力中（点線下線）: {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1003}
inline constexpr GUID kDisplayAttrInput = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x03}
};

// 2. フォーカス文節（太実線下線）: {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1004}
inline constexpr GUID kDisplayAttrTargetConverted = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x04}
};

// 3. 非フォーカス文節（細実線下線）: {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1005}
inline constexpr GUID kDisplayAttrConverted = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x05}
};

// Windows TSF 標準カテゴリ GUID（MinGW / MSVC 双方で外部シンボル依存なく利用するため明示定義）
// GUID_TFCAT_TIPCAP_IMMERSIVEENABLED: {3A4259AC-640D-4AD4-89F7-1EB67E7C4EE8}
inline constexpr GUID kTfCatTipCapImmersiveEnabled = {
    0x3a4259ac, 0x640d, 0x4ad4, {0x89, 0xf7, 0x1e, 0xb6, 0x7e, 0x7c, 0x4e, 0xe8}
};

// GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT: {25504FB4-7BAB-4BC1-9C69-CF81890F0EF5}
inline constexpr GUID kTfCatTipCapSystraySupport = {
    0x25504fb4, 0x7bab, 0x4bc1, {0x9c, 0x69, 0xcf, 0x81, 0x89, 0x0f, 0x0e, 0xf5}
};

// GUID_TFCAT_TIPCAP_UIELEMENTENABLED: {49D2F9CE-1F5E-11D7-A6D3-00065B84435C}
inline constexpr GUID kTfCatTipCapUIElementEnabled = {
    0x49d2f9ce, 0x1f5e, 0x11d7, {0xa6, 0xd3, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}
};

// GUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT: {CCF05DD7-4A87-11D7-A6E2-00065B84435C}
inline constexpr GUID kTfCatTipCapInputModeCompartment = {
    0xccf05dd7, 0x4a87, 0x11d7, {0xa6, 0xe2, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}
};

// GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION: {CCF05DD8-4A87-11D7-A6E2-00065B84435C}
inline constexpr GUID kCompartmentInputModeConversion = {
    0xccf05dd8, 0x4a87, 0x11d7, {0xa6, 0xe2, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}
};

// GUID_LBI_INPUTMODE: {2C77A81E-41CC-4178-A3A7-5F8A987568E6}
inline constexpr GUID kGuidLbiInputMode = {
    0x2c77a81e, 0x41cc, 0x4178, {0xa3, 0xa7, 0x5f, 0x8a, 0x98, 0x75, 0x68, 0xe6}
};

// PreservedKey GUID × 5 (ITfKeystrokeMgr::PreserveKey / OnPreservedKey 用):
// 1. VK_OEM_AUTO (0xF3, Mod=0): {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1010}
inline constexpr GUID kPreservedKeyOemAuto = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x10}
};

// 2. VK_OEM_ENLW (0xF4, Mod=0): {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1011}
inline constexpr GUID kPreservedKeyOemEnlw = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x11}
};

// 3. VK_KANJI (0x19, Mod=0): {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1012}
inline constexpr GUID kPreservedKeyKanji = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x12}
};

// 4. Alt + VK_OEM_3 (0xC0, Mod=TF_MOD_ALT): {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1013}
inline constexpr GUID kPreservedKeyAltOem3 = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x13}
};

// 5. Alt + VK_KANJI (0x19, Mod=TF_MOD_ALT): {7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1014}
inline constexpr GUID kPreservedKeyAltKanji = {
    0x7e4a6f10, 0x3c8b, 0x4d2e, {0x9a, 0x51, 0x8f, 0x2c, 0x4d, 0x7e, 0x10, 0x14}
};

inline constexpr wchar_t kTextServiceDescription[] = L"Mokz Japanese IME";
inline constexpr wchar_t kClsidRegistryGuidStr[]   = L"{7E4A6F10-3C8B-4D2E-9A51-8F2C4D7E1001}";

} // namespace mokz::tsf::guids
