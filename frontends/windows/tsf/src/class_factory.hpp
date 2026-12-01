#pragma once

#include "tsf_compat.hpp"

#include <atomic>

namespace mokz::tsf {

class CClassFactory final : public IClassFactory {
public:
    CClassFactory() noexcept;
    ~CClassFactory() noexcept;

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IClassFactory
    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppvObj) override;
    STDMETHODIMP LockServer(BOOL fLock) override;

private:
    std::atomic<LONG> refCount_{1};
};

} // namespace mokz::tsf
