#pragma once

// Windows SDK (MSVC) と MinGW-w64 の <msctf.h> 差異を吸収する互換ヘッダ。
// MinGW-w64 の msctf.h に未定義の ITfTextInputProcessorEx / ITfDisplayAttributeProvider
// および Win8/Win10+ TSF カテゴリ定数を公式 Windows SDK バイナリ互換で補完する。

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>
#include <olectl.h>
#include <oleauto.h>

#ifndef TF_CLIENTID_NULL
#define TF_CLIENTID_NULL ((TfClientId)0)
#endif

#ifndef TF_INVALID_EDIT_COOKIE
#define TF_INVALID_EDIT_COOKIE (0)
#endif

#ifndef TF_INVALID_GUIDATOM
#define TF_INVALID_GUIDATOM (0)
#endif

#ifndef TF_IAS_QUERYONLY
#define TF_IAS_QUERYONLY (0x2)
#endif

#ifndef TF_CONVERSIONMODE_ALPHANUMERIC
#define TF_CONVERSIONMODE_ALPHANUMERIC (0x0000)
#endif
#ifndef TF_CONVERSIONMODE_NATIVE
#define TF_CONVERSIONMODE_NATIVE (0x0001)
#endif
#ifndef TF_CONVERSIONMODE_FULLSHAPE
#define TF_CONVERSIONMODE_FULLSHAPE (0x0008)
#endif
#ifndef TF_CONVERSIONMODE_ROMAN
#define TF_CONVERSIONMODE_ROMAN (0x0010)
#endif

#ifndef __ITfTextInputProcessorEx_INTERFACE_DEFINED__
#define __ITfTextInputProcessorEx_INTERFACE_DEFINED__

// {6E4E2102-F9CD-433D-B496-303CE03A6507}
inline constexpr IID IID_ITfTextInputProcessorEx = {
    0x6e4e2102, 0xf9cd, 0x433d, {0xb4, 0x96, 0x30, 0x3c, 0xe0, 0x3a, 0x65, 0x07}
};

MIDL_INTERFACE("6e4e2102-f9cd-433d-b496-303ce03a6507")
ITfTextInputProcessorEx : public ITfTextInputProcessor {
public:
    virtual HRESULT STDMETHODCALLTYPE ActivateEx(
        ITfThreadMgr *ptim,
        TfClientId tid,
        DWORD dwFlags) = 0;
};

#endif // __ITfTextInputProcessorEx_INTERFACE_DEFINED__

#ifndef __ITfDisplayAttributeProvider_INTERFACE_DEFINED__
#define __ITfDisplayAttributeProvider_INTERFACE_DEFINED__

// {FEE47777-163C-4769-996A-6E9C50AD8F54}
inline constexpr IID IID_ITfDisplayAttributeProvider = {
    0xfee47777, 0x163c, 0x4769, {0x99, 0x6a, 0x6e, 0x9c, 0x50, 0xad, 0x8f, 0x54}
};

MIDL_INTERFACE("fee47777-163c-4769-996a-6e9c50ad8f54")
ITfDisplayAttributeProvider : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE EnumDisplayAttributeInfo(
        IEnumTfDisplayAttributeInfo **ppEnum) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDisplayAttributeInfo(
        REFGUID guid,
        ITfDisplayAttributeInfo **ppInfo) = 0;
};

#endif // __ITfDisplayAttributeProvider_INTERFACE_DEFINED__
