#pragma once

#include "tsf_compat.hpp"

#include <atomic>

namespace mokz::tsf {

enum class DisplayAttrKind : int {
    Input           = 0, // 入力中（点線下線）
    TargetConverted = 1, // フォーカス文節（太実線下線）
    Converted       = 2, // 非フォーカス文節（細実線下線）
};

class CDisplayAttributeInfo final : public ITfDisplayAttributeInfo {
public:
    explicit CDisplayAttributeInfo(DisplayAttrKind kind) noexcept;
    ~CDisplayAttributeInfo() noexcept;

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfDisplayAttributeInfo
    STDMETHODIMP GetGUID(GUID* pguid) override;
    STDMETHODIMP GetDescription(BSTR* pbstrDesc) override;
    STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) override;
    STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE* pda) override;
    STDMETHODIMP Reset() override;

    static TF_DISPLAYATTRIBUTE defaultAttribute(DisplayAttrKind kind) noexcept;
    static const GUID& guidForKind(DisplayAttrKind kind) noexcept;
    static const wchar_t* descriptionForKind(DisplayAttrKind kind) noexcept;

private:
    std::atomic<LONG>   refCount_{1};
    DisplayAttrKind     kind_;
    TF_DISPLAYATTRIBUTE attr_;
};

class CEnumDisplayAttributeInfo final : public IEnumTfDisplayAttributeInfo {
public:
    explicit CEnumDisplayAttributeInfo(ULONG index = 0) noexcept;
    ~CEnumDisplayAttributeInfo() noexcept;

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IEnumTfDisplayAttributeInfo
    STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo, ULONG* pcFetched) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Skip(ULONG ulCount) override;

private:
    static constexpr ULONG kTotalKinds = 3;

    std::atomic<LONG> refCount_{1};
    ULONG             index_ = 0;
};

} // namespace mokz::tsf
