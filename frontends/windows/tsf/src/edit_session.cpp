#include "edit_session.hpp"
#include "globals.hpp"

#include <utility>

namespace mokz::tsf {

CEditSession::CEditSession(Callback cb) noexcept
    : callback_(std::move(cb)) {
    dllAddRef();
}

CEditSession::~CEditSession() noexcept {
    dllRelease();
}

STDMETHODIMP CEditSession::QueryInterface(REFIID riid, void** ppvObj) {
    if (ppvObj == nullptr) return E_POINTER;
    *ppvObj = nullptr;

    if (::IsEqualIID(riid, IID_IUnknown) || ::IsEqualIID(riid, IID_ITfEditSession)) {
        *ppvObj = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CEditSession::AddRef() {
    return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
}

STDMETHODIMP_(ULONG) CEditSession::Release() {
    const LONG count = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (count == 0) {
        delete this;
    }
    return static_cast<ULONG>(count);
}

STDMETHODIMP CEditSession::DoEditSession(TfEditCookie ec) {
    try {
        if (!callback_) return S_OK;
        return callback_(ec);
    } catch (...) {
        return E_UNEXPECTED;
    }
}

} // namespace mokz::tsf
