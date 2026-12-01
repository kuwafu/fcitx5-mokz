#include "text_service.hpp"
#include "display_attribute.hpp"
#include "edit_session.hpp"
#include "globals.hpp"
#include "guids.hpp"
#include "mokz/ipc/pipe_security.hpp"

#include <new>
#include <string>
#include <utility>
#include <vector>

namespace mokz::tsf {

namespace {

std::string currentProcessFileNameUtf8() {
    std::wstring buf(1024, L'\0');
    const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) return "tsf_host";
    buf.resize(len);
    const std::size_t slash = buf.find_last_of(L"\\/");
    const std::wstring_view name = (slash != std::wstring::npos)
                                       ? std::wstring_view(buf).substr(slash + 1)
                                       : std::wstring_view(buf);
    std::string utf8 = ipc::wideToUtf8(name);
    if (utf8.empty()) return "tsf_host";
    if (utf8.size() > ipc::kMaxClientNameBytes) {
        utf8.resize(ipc::kMaxClientNameBytes);
    }
    return utf8;
}

bool getCompartmentDword(ITfCompartmentMgr* mgr, REFGUID guid, LONG& outValue) noexcept {
    outValue = 0;
    if (mgr == nullptr) return false;
    ComPtr<ITfCompartment> comp;
    if (FAILED(mgr->GetCompartment(guid, comp.put())) || !comp) return false;

    VARIANT var{};
    ::VariantInit(&var);
    const HRESULT hr = comp->GetValue(&var);
    if (FAILED(hr)) return false;

    bool ok = false;
    if (var.vt == VT_I4) {
        outValue = var.lVal;
        ok       = true;
    }
    ::VariantClear(&var);
    return ok;
}

void setCompartmentDword(ITfCompartmentMgr* mgr, TfClientId tid, REFGUID guid, LONG value) noexcept {
    if (mgr == nullptr || tid == TF_CLIENTID_NULL) return;
    ComPtr<ITfCompartment> comp;
    if (FAILED(mgr->GetCompartment(guid, comp.put())) || !comp) return;

    VARIANT var{};
    ::VariantInit(&var);
    var.vt   = VT_I4;
    var.lVal = value;
    (void)comp->SetValue(tid, &var);
    ::VariantClear(&var);
}

void setCaretToEndOfRange(ITfContext* pic, TfEditCookie ec, ITfRange* range) noexcept {
    if (pic == nullptr || range == nullptr) return;
    ComPtr<ITfRange> caret;
    if (FAILED(range->Clone(caret.put())) || !caret) return;
    if (FAILED(caret->Collapse(ec, TF_ANCHOR_END))) return;

    TF_SELECTION sel{};
    sel.range              = caret.get();
    sel.style.ase          = TF_AE_NONE;
    sel.style.fInterimChar = FALSE;
    (void)pic->SetSelection(ec, 1, &sel);
}

} // namespace

CTextService::CTextService() noexcept {
    dllAddRef();
}

CTextService::~CTextService() noexcept {
    try {
        Deactivate();
    } catch (...) {}
    dllRelease();
}

// ---------------------------------------------------------------------------
// IUnknown
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::QueryInterface(REFIID riid, void** ppvObj) {
    if (ppvObj == nullptr) return E_POINTER;
    *ppvObj = nullptr;

    if (::IsEqualIID(riid, IID_IUnknown) ||
        ::IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        ::IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
        *ppvObj = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (::IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppvObj = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (::IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *ppvObj = static_cast<ITfKeyEventSink*>(this);
    } else if (::IsEqualIID(riid, IID_ITfCompositionSink)) {
        *ppvObj = static_cast<ITfCompositionSink*>(this);
    } else if (::IsEqualIID(riid, IID_ITfDisplayAttributeProvider)) {
        *ppvObj = static_cast<ITfDisplayAttributeProvider*>(this);
    } else if (::IsEqualIID(riid, IID_ITfCompartmentEventSink)) {
        *ppvObj = static_cast<ITfCompartmentEventSink*>(this);
    } else {
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CTextService::AddRef() {
    return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
}

STDMETHODIMP_(ULONG) CTextService::Release() {
    const LONG count = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (count == 0) {
        delete this;
    }
    return static_cast<ULONG>(count);
}

// ---------------------------------------------------------------------------
// ITfTextInputProcessor / ITfTextInputProcessorEx
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::Activate(ITfThreadMgr* ptim, TfClientId tid) {
    return ActivateEx(ptim, tid, 0);
}

STDMETHODIMP CTextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) {
    if (ptim == nullptr) return E_INVALIDARG;

    try {
        if (active_) {
            Deactivate();
        }

        threadMgr_     = ComPtr<ITfThreadMgr>(ptim, true);
        clientId_      = tid;
        activateFlags_ = dwFlags;

        (void)initDisplayAttributeAtoms();

        if (!initThreadMgrEventSink() || !initKeyEventSink()) {
            Deactivate();
            return E_FAIL;
        }
        (void)initCompartmentSink();

        // 初期 ON/OFF 状態をコンパートメントと同期する（未設定時は日本語入力 ON で開始）
        bool open = true;
        if (!readKeyboardOpenClose(open)) {
            open = true;
            writeKeyboardOpenClose(open);
        } else {
            syncConversionModeCompartment(open);
        }
        mirror_.imeOpen = open;
        mirror_.clearComposition();

        // 現在のフォーカスコンテキストを把握
        ComPtr<ITfDocumentMgr> focusDoc;
        if (SUCCEEDED(threadMgr_->GetFocus(focusDoc.put())) && focusDoc) {
            (void)focusDoc->GetTop(focusedContext_.put());
        }

        // IPC クライアントを遅延初期化（実パイプ接続は最初のキー入力まで行わない）
        ipc::PipeClientConfig cfg;
        cfg.connectTimeoutMs       = 100;
        cfg.rpcTimeoutMs           = 150;
        cfg.enableAutoStart        = true;
        cfg.allowElevatedAutoStart = false; // 本番 TSF DLL は Medium IL 限定自動起動
        cfg.autoStartReadyWaitMs   = 100;   // UI スレッドのブロック上限を厳守
        pipeClient_ = std::make_unique<ipc::PipeClient>(std::move(cfg));

        candidateWindow_.setSelectCallback([this](std::uint32_t globalIdx) {
            this->onCandidateClicked(globalIdx);
        });

        active_ = true;
        return S_OK;
    } catch (...) {
        Deactivate();
        return E_UNEXPECTED;
    }
}

STDMETHODIMP CTextService::Deactivate() {
    try {
        active_ = false;
        candidateWindow_.destroy();

        if (pipeClient_) {
            if (sessionId_ != 0 && pipeClient_->isConnected()) {
                (void)pipeClient_->destroySession(sessionId_);
            }
            pipeClient_->disconnect();
            pipeClient_.reset();
        }
        sessionId_ = 0;
        mirror_.clearComposition();

        composition_.reset();
        focusedContext_.reset();

        uninitCompartmentSink();
        uninitKeyEventSink();
        uninitThreadMgrEventSink();

        threadMgr_.reset();
        clientId_      = TF_CLIENTID_NULL;
        activateFlags_ = 0;
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

// ---------------------------------------------------------------------------
// 内部 Sink / Atom / Compartment 管理
// ---------------------------------------------------------------------------

bool CTextService::initDisplayAttributeAtoms() noexcept {
    ComPtr<ITfCategoryMgr> catMgr;
    if (FAILED(::CoCreateInstance(
            CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
            IID_ITfCategoryMgr, catMgr.putVoid())) || !catMgr) {
        return false;
    }
    (void)catMgr->RegisterGUID(guids::kDisplayAttrInput, &atomInput_);
    (void)catMgr->RegisterGUID(guids::kDisplayAttrTargetConverted, &atomTargetConverted_);
    (void)catMgr->RegisterGUID(guids::kDisplayAttrConverted, &atomConverted_);
    return true;
}

bool CTextService::initThreadMgrEventSink() noexcept {
    ComPtr<ITfSource> source;
    if (FAILED(threadMgr_.queryInterface(IID_ITfSource, source)) || !source) {
        return false;
    }
    return SUCCEEDED(source->AdviseSink(
        IID_ITfThreadMgrEventSink,
        static_cast<ITfThreadMgrEventSink*>(this),
        &threadMgrSinkCookie_));
}

void CTextService::uninitThreadMgrEventSink() noexcept {
    if (threadMgrSinkCookie_ == TF_INVALID_COOKIE || !threadMgr_) return;
    ComPtr<ITfSource> source;
    if (SUCCEEDED(threadMgr_.queryInterface(IID_ITfSource, source)) && source) {
        (void)source->UnadviseSink(threadMgrSinkCookie_);
    }
    threadMgrSinkCookie_ = TF_INVALID_COOKIE;
}

bool CTextService::initKeyEventSink() noexcept {
    ComPtr<ITfKeystrokeMgr> ksMgr;
    if (FAILED(threadMgr_.queryInterface(IID_ITfKeystrokeMgr, ksMgr)) || !ksMgr) {
        return false;
    }
    if (FAILED(ksMgr->AdviseKeyEventSink(clientId_, static_cast<ITfKeyEventSink*>(this), TRUE))) {
        return false;
    }
    keyEventSinkAdvised_ = true;
    return true;
}

void CTextService::uninitKeyEventSink() noexcept {
    if (!keyEventSinkAdvised_ || !threadMgr_) return;
    ComPtr<ITfKeystrokeMgr> ksMgr;
    if (SUCCEEDED(threadMgr_.queryInterface(IID_ITfKeystrokeMgr, ksMgr)) && ksMgr) {
        (void)ksMgr->UnadviseKeyEventSink(clientId_);
    }
    keyEventSinkAdvised_ = false;
}

bool CTextService::initCompartmentSink() noexcept {
    ComPtr<ITfCompartmentMgr> compMgr;
    if (FAILED(threadMgr_.queryInterface(IID_ITfCompartmentMgr, compMgr)) || !compMgr) {
        return false;
    }
    if (FAILED(compMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openCloseCompartment_.put())) ||
        !openCloseCompartment_) {
        return false;
    }
    ComPtr<ITfSource> source;
    if (FAILED(openCloseCompartment_.queryInterface(IID_ITfSource, source)) || !source) {
        return false;
    }
    return SUCCEEDED(source->AdviseSink(
        IID_ITfCompartmentEventSink,
        static_cast<ITfCompartmentEventSink*>(this),
        &openCloseSinkCookie_));
}

void CTextService::uninitCompartmentSink() noexcept {
    if (openCloseSinkCookie_ != TF_INVALID_COOKIE && openCloseCompartment_) {
        ComPtr<ITfSource> source;
        if (SUCCEEDED(openCloseCompartment_.queryInterface(IID_ITfSource, source)) && source) {
            (void)source->UnadviseSink(openCloseSinkCookie_);
        }
    }
    openCloseSinkCookie_ = TF_INVALID_COOKIE;
    openCloseCompartment_.reset();
}

bool CTextService::readKeyboardOpenClose(bool& outOpen) const noexcept {
    outOpen = false;
    if (!threadMgr_) return false;
    ComPtr<ITfCompartmentMgr> compMgr;
    if (FAILED(threadMgr_.queryInterface(IID_ITfCompartmentMgr, compMgr)) || !compMgr) {
        return false;
    }
    LONG val = 0;
    if (!getCompartmentDword(compMgr.get(), GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, val)) {
        return false;
    }
    outOpen = (val != 0);
    return true;
}

void CTextService::writeKeyboardOpenClose(bool open) noexcept {
    if (!threadMgr_) return;
    ComPtr<ITfCompartmentMgr> compMgr;
    if (FAILED(threadMgr_.queryInterface(IID_ITfCompartmentMgr, compMgr)) || !compMgr) {
        return;
    }
    setCompartmentDword(compMgr.get(), clientId_, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, open ? 1 : 0);
    syncConversionModeCompartment(open);
}

void CTextService::syncConversionModeCompartment(bool open) noexcept {
    if (!threadMgr_) return;
    ComPtr<ITfCompartmentMgr> compMgr;
    if (FAILED(threadMgr_.queryInterface(IID_ITfCompartmentMgr, compMgr)) || !compMgr) {
        return;
    }
    const LONG convMode = open
                              ? (TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_FULLSHAPE | TF_CONVERSIONMODE_ROMAN)
                              : TF_CONVERSIONMODE_ALPHANUMERIC;
    setCompartmentDword(compMgr.get(), clientId_, guids::kCompartmentInputModeConversion, convMode);
}

bool CTextService::isContextKeyboardDisabled(ITfContext* pic) const noexcept {
    if (pic == nullptr) return true;
    ComPtr<ITfCompartmentMgr> compMgr;
    if (FAILED(pic->QueryInterface(IID_ITfCompartmentMgr, compMgr.putVoid())) || !compMgr) {
        return false;
    }
    LONG val = 0;
    if (getCompartmentDword(compMgr.get(), GUID_COMPARTMENT_KEYBOARD_DISABLED, val) && val != 0) {
        return true;
    }
    if (getCompartmentDword(compMgr.get(), GUID_COMPARTMENT_EMPTYCONTEXT, val) && val != 0) {
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// ITfThreadMgrEventSink
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::OnInitDocumentMgr(ITfDocumentMgr*) {
    return S_OK;
}

STDMETHODIMP CTextService::OnUninitDocumentMgr(ITfDocumentMgr*) {
    return S_OK;
}

STDMETHODIMP CTextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) {
    try {
        if (pdimPrevFocus != nullptr && pdimPrevFocus != pdimFocus) {
            ComPtr<ITfContext> prevCtx;
            if (SUCCEEDED(pdimPrevFocus->GetTop(prevCtx.put())) && prevCtx) {
                commitOnFocusLoss(prevCtx.get());
            } else {
                candidateWindow_.hide();
            }
        }

        focusedContext_.reset();
        if (pdimFocus != nullptr) {
            (void)pdimFocus->GetTop(focusedContext_.put());
        } else {
            candidateWindow_.hide();
        }
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

STDMETHODIMP CTextService::OnPushContext(ITfContext* pic) {
    try {
        if (pic != nullptr) {
            focusedContext_ = ComPtr<ITfContext>(pic, true);
        }
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

STDMETHODIMP CTextService::OnPopContext(ITfContext* pic) {
    try {
        if (pic != nullptr && focusedContext_.get() == pic) {
            commitOnFocusLoss(pic);
            focusedContext_.reset();
        }
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

// ---------------------------------------------------------------------------
// ITfCompartmentEventSink
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::OnChange(REFGUID rguid) {
    try {
        if (::IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) {
            bool open = false;
            if (readKeyboardOpenClose(open)) {
                if (!open && mirror_.hasComposition && focusedContext_) {
                    commitOnFocusLoss(focusedContext_.get());
                }
                mirror_.imeOpen = open;
                syncConversionModeCompartment(open);
            }
        }
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

// ---------------------------------------------------------------------------
// ITfCompositionSink
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::OnCompositionTerminated(TfEditCookie, ITfComposition* pComposition) {
    try {
        if (composition_ && (pComposition == nullptr || composition_.get() == pComposition)) {
            composition_.reset();
        }
        candidateWindow_.hide();
        mirror_.clearComposition();

        // ホストアプリが外部から Composition を打ち切ったため、サーバー側状態も同期リセットする
        if (pipeClient_ && sessionId_ != 0 && pipeClient_->isConnected()) {
            (void)pipeClient_->commitAction(sessionId_, ipc::CommitActionKind::Cancel);
        }
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

// ---------------------------------------------------------------------------
// ITfDisplayAttributeProvider
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (ppEnum == nullptr) return E_INVALIDARG;
    *ppEnum = nullptr;
    try {
        auto* enumerator = new (std::nothrow) CEnumDisplayAttributeInfo(0);
        if (enumerator == nullptr) return E_OUTOFMEMORY;
        *ppEnum = enumerator;
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

STDMETHODIMP CTextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo) {
    if (ppInfo == nullptr) return E_INVALIDARG;
    *ppInfo = nullptr;
    try {
        DisplayAttrKind kind = DisplayAttrKind::Input;
        if (::IsEqualGUID(guid, guids::kDisplayAttrInput)) {
            kind = DisplayAttrKind::Input;
        } else if (::IsEqualGUID(guid, guids::kDisplayAttrTargetConverted)) {
            kind = DisplayAttrKind::TargetConverted;
        } else if (::IsEqualGUID(guid, guids::kDisplayAttrConverted)) {
            kind = DisplayAttrKind::Converted;
        } else {
            return E_INVALIDARG;
        }

        auto* info = new (std::nothrow) CDisplayAttributeInfo(kind);
        if (info == nullptr) return E_OUTOFMEMORY;
        *ppInfo = info;
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

// ---------------------------------------------------------------------------
// ITfKeyEventSink & IPC 変換連携
// ---------------------------------------------------------------------------

STDMETHODIMP CTextService::OnSetFocus(BOOL fForeground) {
    try {
        if (!fForeground) {
            candidateWindow_.hide();
        }
        return S_OK;
    } catch (...) {
        return E_UNEXPECTED;
    }
}

RawKeyInput CTextService::buildRawKeyInput(WPARAM wParam, LPARAM lParam) const noexcept {
    RawKeyInput raw;
    raw.vk = static_cast<std::uint16_t>(wParam & 0xFFFFu);

    BYTE keyState[256] = {};
    if (::GetKeyboardState(keyState)) {
        raw.shiftDown = (keyState[VK_SHIFT] & 0x80) != 0;
        raw.ctrlDown  = (keyState[VK_CONTROL] & 0x80) != 0;
        raw.altDown   = (keyState[VK_MENU] & 0x80) != 0;
        raw.winDown   = ((keyState[VK_LWIN] | keyState[VK_RWIN]) & 0x80) != 0;

        // ToUnicodeEx のフラグ 0x04 (Win10 1607+): キーボード内部状態（デッドキー等）を書き換えない
        const UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFFu);
        wchar_t wbuf[4]     = {};
        const HKL hkl       = ::GetKeyboardLayout(0);
        const int rc        = ::ToUnicodeEx(raw.vk, scanCode, keyState, wbuf, 4, 0x04u, hkl);
        if (rc == 1) {
            raw.unicodeChar = static_cast<std::uint32_t>(wbuf[0]);
        }
    }
    return raw;
}

bool CTextService::ensureRemoteSession() noexcept {
    if (!pipeClient_) return false;
    if (sessionId_ != 0 && pipeClient_->isConnected()) return true;

    try {
        ipc::CreateSessionRequest req;
        req.clientPid  = static_cast<std::uint32_t>(::GetCurrentProcessId());
        req.clientArch = ipc::currentClientArch();
        req.clientName = currentProcessFileNameUtf8();

        const auto res = pipeClient_->createSession(req);
        if (!res.ok() || res.value.status != ipc::Status::Ok || res.value.sessionId == 0) {
            sessionId_ = 0;
            return false;
        }
        sessionId_ = res.value.sessionId;
        return true;
    } catch (...) {
        sessionId_ = 0;
        return false;
    }
}

void CTextService::toggleImeOpenClose(ITfContext* pic) {
    if (mirror_.imeOpen && mirror_.hasComposition && pic != nullptr) {
        commitOnFocusLoss(pic);
    }
    const bool nextOpen = !mirror_.imeOpen;
    mirror_.imeOpen     = nextOpen;
    writeKeyboardOpenClose(nextOpen);
}

void CTextService::commitOnFocusLoss(ITfContext* prevContext) {
    candidateWindow_.hide();

    if (!mirror_.hasComposition && !composition_) {
        return;
    }

    if (pipeClient_ && sessionId_ != 0 && pipeClient_->isConnected()) {
        const auto res = pipeClient_->commitAction(sessionId_, ipc::CommitActionKind::Commit);
        if (res.ok() && res.value.status == ipc::Status::Ok) {
            mirror_.updateFromSnapshot(res.value.snapshot);
            if (prevContext != nullptr) {
                scheduleApplySnapshot(prevContext, res.value.snapshot);
            }
            return;
        }
    }

    // サーバー不在・切断時は既存テキストを残して安全に Composition を閉じる
    mirror_.clearComposition();
    if (prevContext != nullptr && composition_) {
        scheduleFailSafeEndComposition(prevContext);
    }
}

void CTextService::handleServerFailure(ITfContext* pic) noexcept {
    sessionId_ = 0;
    mirror_.clearComposition();
    candidateWindow_.hide();

    if (composition_ && pic != nullptr) {
        scheduleFailSafeEndComposition(pic);
    }
}

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (pfEaten == nullptr) return E_INVALIDARG;
    *pfEaten = FALSE;

    try {
        if (!active_ || pic == nullptr || isContextKeyboardDisabled(pic)) {
            return S_OK;
        }

        const RawKeyInput raw = buildRawKeyInput(wParam, lParam);
        ipc::KeyEvent     ipcKey;
        const KeyDecision decision = classifyKeyEvent(mirror_, raw, ipcKey);

        switch (decision) {
        case KeyDecision::PassThrough:
            // ASCII モード・未変換中の非対象キーは IPC 0 回で即通過
            *pfEaten = FALSE;
            return S_OK;

        case KeyDecision::ToggleImeOpenClose:
            *pfEaten = TRUE;
            return S_OK;

        case KeyDecision::EatLocallyThenKey:
            // サーキットブレーカー開放中は直接入力へ即パススルーしホストを止めない
            if (!pipeClient_ || pipeClient_->state() == ipc::ClientState::CircuitOpen) {
                if (pipeClient_) {
                    // 半開（プローブ可能）かどうかは OnKeyDown 側の接続試行に任せず、
                    // CircuitOpen 中は安全に透過する。プローブは connect() で時間経過後に自動実行。
                    if (pipeClient_->connect() != ipc::RpcError::Ok) {
                        *pfEaten = FALSE;
                        return S_OK;
                    }
                } else {
                    *pfEaten = FALSE;
                    return S_OK;
                }
            }
            *pfEaten = TRUE;
            return S_OK;

        case KeyDecision::QueryServerTestKey: {
            if (!ensureRemoteSession()) {
                handleServerFailure(pic);
                *pfEaten = FALSE;
                return S_OK;
            }
            const auto res = pipeClient_->testKeyEvent(sessionId_, ipcKey);
            if (!res.ok() || res.value.status != ipc::Status::Ok) {
                handleServerFailure(pic);
                *pfEaten = FALSE;
                return S_OK;
            }
            *pfEaten = res.value.snapshot.consumed ? TRUE : FALSE;
            return S_OK;
        }
        }
        return S_OK;
    } catch (...) {
        handleServerFailure(pic);
        *pfEaten = FALSE;
        return S_OK;
    }
}

STDMETHODIMP CTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (pfEaten == nullptr) return E_INVALIDARG;
    *pfEaten = FALSE;

    try {
        if (!active_ || pic == nullptr || isContextKeyboardDisabled(pic)) {
            return S_OK;
        }

        focusedContext_ = ComPtr<ITfContext>(pic, true);

        const RawKeyInput raw = buildRawKeyInput(wParam, lParam);
        ipc::KeyEvent     ipcKey;
        const KeyDecision decision = classifyKeyEvent(mirror_, raw, ipcKey);

        if (decision == KeyDecision::PassThrough) {
            *pfEaten = FALSE;
            return S_OK;
        }

        if (decision == KeyDecision::ToggleImeOpenClose) {
            toggleImeOpenClose(pic);
            *pfEaten = TRUE;
            return S_OK;
        }

        if (!ensureRemoteSession()) {
            handleServerFailure(pic);
            *pfEaten = FALSE;
            return S_OK;
        }

        auto res = pipeClient_->keyEvent(sessionId_, ipcKey);

        // アイドル TTL 回収やサーバー再起動による UnknownSession の場合、
        // 未変換中であれば透過的にセッションを再作成して 1 回だけリトライする
        if (res.ok() && res.value.status == ipc::Status::UnknownSession && !mirror_.hasComposition) {
            sessionId_ = 0;
            if (ensureRemoteSession()) {
                res = pipeClient_->keyEvent(sessionId_, ipcKey);
            }
        }

        if (!res.ok() || res.value.status != ipc::Status::Ok) {
            handleServerFailure(pic);
            *pfEaten = FALSE;
            return S_OK;
        }

        mirror_.updateFromSnapshot(res.value.snapshot);
        *pfEaten = res.value.snapshot.consumed ? TRUE : FALSE;

        if (res.value.snapshot.consumed) {
            scheduleApplySnapshot(pic, res.value.snapshot);
        }
        return S_OK;
    } catch (...) {
        handleServerFailure(pic);
        *pfEaten = FALSE;
        return S_OK;
    }
}

STDMETHODIMP CTextService::OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* pfEaten) {
    if (pfEaten == nullptr) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* pfEaten) {
    if (pfEaten == nullptr) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnPreservedKey(ITfContext*, REFGUID, BOOL* pfEaten) {
    if (pfEaten == nullptr) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

void CTextService::onCandidateClicked(std::uint32_t globalIndex) {
    try {
        if (!active_ || !focusedContext_ || !pipeClient_ || sessionId_ == 0) {
            candidateWindow_.hide();
            return;
        }

        const auto res = pipeClient_->selectCandidate(sessionId_, globalIndex);
        if (!res.ok() || res.value.status != ipc::Status::Ok) {
            handleServerFailure(focusedContext_.get());
            return;
        }

        mirror_.updateFromSnapshot(res.value.snapshot);
        if (res.value.snapshot.consumed) {
            scheduleApplySnapshot(focusedContext_.get(), res.value.snapshot);
        }
    } catch (...) {
        handleServerFailure(focusedContext_.get());
    }
}

// ---------------------------------------------------------------------------
// ITfEditSession (TF_ES_ASYNCDONTCARE | TF_ES_READWRITE)
// ---------------------------------------------------------------------------

void CTextService::scheduleApplySnapshot(ITfContext* pic, const ipc::SessionSnapshot& snap) {
    if (pic == nullptr || clientId_ == TF_CLIENTID_NULL) return;

    ComPtr<CTextService> selfRef(this, true);
    ComPtr<ITfContext>   ctxRef(pic, true);
    ipc::SessionSnapshot snapCopy = snap;

    auto* session = new (std::nothrow) CEditSession(
        [selfRef, ctxRef, snapCopy = std::move(snapCopy)](TfEditCookie ec) -> HRESULT {
            return selfRef->applySnapshotInEditSession(ctxRef.get(), ec, snapCopy);
        });
    if (session == nullptr) return;

    HRESULT hrSession = S_OK;
    (void)pic->RequestEditSession(
        clientId_,
        session,
        TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
        &hrSession);
    session->Release();
}

void CTextService::scheduleFailSafeEndComposition(ITfContext* pic) noexcept {
    if (pic == nullptr || clientId_ == TF_CLIENTID_NULL) return;

    try {
        ComPtr<CTextService> selfRef(this, true);
        ComPtr<ITfContext>   ctxRef(pic, true);

        auto* session = new (std::nothrow) CEditSession(
            [selfRef, ctxRef](TfEditCookie ec) -> HRESULT {
                return selfRef->failSafeEndCompositionInEditSession(ctxRef.get(), ec);
            });
        if (session == nullptr) return;

        HRESULT hrSession = S_OK;
        (void)pic->RequestEditSession(
            clientId_,
            session,
            TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
            &hrSession);
        session->Release();
    } catch (...) {}
}

void CTextService::clearDisplayAttribute(ITfContext* pic, TfEditCookie ec, ITfRange* range) const noexcept {
    if (pic == nullptr || range == nullptr) return;
    ComPtr<ITfProperty> prop;
    if (SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, prop.put())) && prop) {
        (void)prop->Clear(ec, range);
    }
}

void CTextService::applySegmentDisplayAttributes(ITfContext* pic,
                                                 TfEditCookie ec,
                                                 ITfRange* compRange,
                                                 ipc::ImeMode mode,
                                                 const std::vector<ipc::PreeditSegment>& segments,
                                                 ComPtr<ITfRange>& outAnchorRange) const noexcept {
    outAnchorRange.reset();
    if (pic == nullptr || compRange == nullptr) return;

    ComPtr<ITfProperty> prop;
    if (FAILED(pic->GetProperty(GUID_PROP_ATTRIBUTE, prop.put())) || !prop) {
        return;
    }

    (void)prop->Clear(ec, compRange);

    LONG offset = 0;
    for (const auto& seg : segments) {
        const std::wstring segW = ipc::utf8ToWide(seg.text);
        const LONG len          = static_cast<LONG>(segW.size());
        if (len <= 0) continue;

        TfGuidAtom atom = atomInput_;
        if (mode != ipc::ImeMode::Inputting) {
            atom = (seg.style == ipc::PreeditStyle::Highlight)
                       ? atomTargetConverted_
                       : atomConverted_;
        }

        ComPtr<ITfRange> segRange;
        if (SUCCEEDED(compRange->Clone(segRange.put())) && segRange) {
            LONG shifted = 0;
            if (SUCCEEDED(segRange->Collapse(ec, TF_ANCHOR_START)) &&
                SUCCEEDED(segRange->ShiftEnd(ec, offset + len, &shifted, nullptr)) &&
                SUCCEEDED(segRange->ShiftStart(ec, offset, &shifted, nullptr))) {
                if (atom != TF_INVALID_GUIDATOM) {
                    VARIANT var{};
                    ::VariantInit(&var);
                    var.vt   = VT_I4;
                    var.lVal = static_cast<LONG>(atom);
                    (void)prop->SetValue(ec, segRange.get(), &var);
                    ::VariantClear(&var);
                }
                if (seg.style == ipc::PreeditStyle::Highlight && !outAnchorRange) {
                    outAnchorRange = segRange;
                }
            }
        }
        offset += len;
    }
}

bool CTextService::queryTargetScreenRect(ITfContext* pic,
                                         TfEditCookie ec,
                                         ITfRange* anchorRange,
                                         RECT& outRect) const noexcept {
    outRect = RECT{};
    if (pic == nullptr) return false;

    ComPtr<ITfContextView> view;
    if (FAILED(pic->GetActiveView(view.put())) || !view) {
        return false;
    }

    if (anchorRange != nullptr) {
        BOOL clipped = FALSE;
        if (SUCCEEDED(view->GetTextExt(ec, anchorRange, &outRect, &clipped))) {
            if (outRect.left != 0 || outRect.top != 0 || outRect.right != 0 || outRect.bottom != 0) {
                return true;
            }
        }
    }

    // レイアウト未確定 (TS_E_NOLAYOUT) 等ではコンテキスト領域へフォールバック
    if (SUCCEEDED(view->GetScreenExt(&outRect))) {
        if (outRect.right > outRect.left && outRect.bottom > outRect.top) {
            outRect.bottom = outRect.top + 24;
            return true;
        }
    }
    return false;
}

HRESULT CTextService::applySnapshotInEditSession(ITfContext* pic,
                                                 TfEditCookie ec,
                                                 const ipc::SessionSnapshot& snap) {
    if (!active_ || pic == nullptr) return S_OK;

    // ステップ A: 確定文字列がある場合は先に確定して既存 Composition を閉じる
    if (!snap.committedText.empty()) {
        const std::wstring committedW = ipc::utf8ToWide(snap.committedText);
        if (composition_) {
            ComPtr<ITfRange> compRange;
            if (SUCCEEDED(composition_->GetRange(compRange.put())) && compRange) {
                clearDisplayAttribute(pic, ec, compRange.get());
                (void)compRange->SetText(ec, 0, committedW.c_str(), static_cast<LONG>(committedW.size()));
                setCaretToEndOfRange(pic, ec, compRange.get());
            }
            (void)composition_->EndComposition(ec);
            composition_.reset();
        } else {
            ComPtr<ITfInsertAtSelection> insertAtSel;
            if (SUCCEEDED(pic->QueryInterface(IID_ITfInsertAtSelection, insertAtSel.putVoid())) && insertAtSel) {
                ComPtr<ITfRange> insertedRange;
                if (SUCCEEDED(insertAtSel->InsertTextAtSelection(
                        ec, 0, committedW.c_str(), static_cast<LONG>(committedW.size()), insertedRange.put())) &&
                    insertedRange) {
                    setCaretToEndOfRange(pic, ec, insertedRange.get());
                }
            }
        }
    }

    // ステップ B: 未確定文字列がある場合は Composition を開始／更新し、文節ごとの下線属性を適用
    ComPtr<ITfRange> candidateAnchorRange;
    if (snap.hasComposition && !snap.preedit.empty()) {
        std::wstring fullPreeditW;
        for (const auto& seg : snap.preedit) {
            fullPreeditW += ipc::utf8ToWide(seg.text);
        }

        if (!composition_) {
            ComPtr<ITfRange> insertRange;
            ComPtr<ITfInsertAtSelection> insertAtSel;
            if (SUCCEEDED(pic->QueryInterface(IID_ITfInsertAtSelection, insertAtSel.putVoid())) && insertAtSel) {
                (void)insertAtSel->InsertTextAtSelection(
                    ec, TF_IAS_QUERYONLY, nullptr, 0, insertRange.put());
            }
            if (!insertRange) {
                TF_SELECTION sel{};
                ULONG fetched = 0;
                if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
                    fetched == 1 && sel.range != nullptr) {
                    insertRange = ComPtr<ITfRange>(sel.range, false);
                }
            }

            ComPtr<ITfContextComposition> ctxComp;
            if (insertRange &&
                SUCCEEDED(pic->QueryInterface(IID_ITfContextComposition, ctxComp.putVoid())) && ctxComp) {
                (void)ctxComp->StartComposition(
                    ec,
                    insertRange.get(),
                    static_cast<ITfCompositionSink*>(this),
                    composition_.put());
            }
        }

        if (composition_) {
            ComPtr<ITfRange> compRange;
            if (SUCCEEDED(composition_->GetRange(compRange.put())) && compRange) {
                clearDisplayAttribute(pic, ec, compRange.get());
                (void)compRange->SetText(
                    ec, 0, fullPreeditW.c_str(), static_cast<LONG>(fullPreeditW.size()));
                applySegmentDisplayAttributes(
                    pic, ec, compRange.get(), snap.mode, snap.preedit, candidateAnchorRange);
                if (!candidateAnchorRange) {
                    candidateAnchorRange = compRange;
                }
                setCaretToEndOfRange(pic, ec, compRange.get());
            }
        }
    } else if (composition_) {
        // ステップ C: 未確定文字列が空になった（Esc キャンセル・全削除等）場合は Composition を閉じる
        ComPtr<ITfRange> compRange;
        if (SUCCEEDED(composition_->GetRange(compRange.put())) && compRange) {
            clearDisplayAttribute(pic, ec, compRange.get());
            (void)compRange->SetText(ec, 0, L"", 0);
            setCaretToEndOfRange(pic, ec, compRange.get());
        }
        (void)composition_->EndComposition(ec);
        composition_.reset();
    }

    // ステップ D: 候補ウィンドウの更新・非表示
    if (snap.candidates.visible && !snap.candidates.items.empty()) {
        RECT targetRect{};
        if (queryTargetScreenRect(pic, ec, candidateAnchorRange.get(), targetRect)) {
            candidateWindow_.show(snap.candidates, targetRect, nullptr);
        } else {
            POINT pt{};
            ::GetCursorPos(&pt);
            targetRect = RECT{pt.x, pt.y, pt.x + 1, pt.y + 20};
            candidateWindow_.show(snap.candidates, targetRect, nullptr);
        }
    } else {
        candidateWindow_.hide();
    }

    return S_OK;
}

HRESULT CTextService::failSafeEndCompositionInEditSession(ITfContext* pic, TfEditCookie ec) noexcept {
    candidateWindow_.hide();
    if (!composition_) return S_OK;

    ComPtr<ITfRange> compRange;
    if (pic != nullptr && SUCCEEDED(composition_->GetRange(compRange.put())) && compRange) {
        // サーバー異常切断時は入力中の文字列をそのまま確定テキストとして残し、下線のみ消去して安全終了する
        clearDisplayAttribute(pic, ec, compRange.get());
        setCaretToEndOfRange(pic, ec, compRange.get());
    }
    (void)composition_->EndComposition(ec);
    composition_.reset();
    return S_OK;
}

} // namespace mokz::tsf
