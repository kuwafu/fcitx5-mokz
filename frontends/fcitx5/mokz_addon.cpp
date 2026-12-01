#include <fcitx/addonfactory.h>
#include <fcitx/addoninstance.h>
#include <fcitx/addonmanager.h>
#include <fcitx/event.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputpanel.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/log.h>
#include <exception>
#include <vector>

#include "mokz/engine_runtime.hpp"
#include "mokz/platform/storage_paths.hpp"
#include "mokz/session/mokz_session.hpp"
#include "preedit_renderer.hpp"

namespace {

mokz::KeyEvent translateFcitxKey(const fcitx::Key& rawKey) noexcept {
    mokz::KeyEvent ev;
    const auto sym    = rawKey.sym();
    const auto states = static_cast<unsigned long long>(rawKey.states());

    if ((states & static_cast<unsigned long long>(fcitx::KeyState::Shift)) != 0) {
        ev.modifiers |= mokz::KeyMod_Shift;
    }
    if ((states & static_cast<unsigned long long>(fcitx::KeyState::Ctrl)) != 0) {
        ev.modifiers |= mokz::KeyMod_Ctrl;
    }
    if ((states & static_cast<unsigned long long>(fcitx::KeyState::Alt)) != 0) {
        ev.modifiers |= mokz::KeyMod_Alt;
    }

    switch (sym) {
    case FcitxKey_space:
        ev.code = mokz::KeyCode::Space;
        return ev;
    case FcitxKey_Return:
    case FcitxKey_KP_Enter:
        ev.code = mokz::KeyCode::Enter;
        return ev;
    case FcitxKey_Tab:
        ev.code = mokz::KeyCode::Tab;
        return ev;
    case FcitxKey_ISO_Left_Tab:
        ev.code = mokz::KeyCode::Tab;
        ev.modifiers |= mokz::KeyMod_Shift;
        return ev;
    case FcitxKey_Escape:
        ev.code = mokz::KeyCode::Escape;
        return ev;
    case FcitxKey_BackSpace:
        ev.code = mokz::KeyCode::BackSpace;
        return ev;
    case FcitxKey_Delete:
    case FcitxKey_KP_Delete:
        ev.code = mokz::KeyCode::Delete;
        return ev;
    case FcitxKey_Left:
        ev.code = mokz::KeyCode::Left;
        return ev;
    case FcitxKey_Right:
        ev.code = mokz::KeyCode::Right;
        return ev;
    case FcitxKey_Up:
        ev.code = mokz::KeyCode::Up;
        return ev;
    case FcitxKey_Down:
        ev.code = mokz::KeyCode::Down;
        return ev;
    case FcitxKey_Page_Up:
    case FcitxKey_KP_Page_Up:
        ev.code = mokz::KeyCode::PageUp;
        return ev;
    case FcitxKey_Page_Down:
    case FcitxKey_KP_Page_Down:
        ev.code = mokz::KeyCode::PageDown;
        return ev;
    case FcitxKey_F6:
        ev.code = mokz::KeyCode::F6;
        return ev;
    case FcitxKey_F7:
        ev.code = mokz::KeyCode::F7;
        return ev;
    case FcitxKey_F8:
        ev.code = mokz::KeyCode::F8;
        return ev;
    case FcitxKey_F9:
        ev.code = mokz::KeyCode::F9;
        return ev;
    case FcitxKey_F10:
        ev.code = mokz::KeyCode::F10;
        return ev;
    default:
        break;
    }

    if (sym >= FcitxKey_KP_1 && sym <= FcitxKey_KP_9) {
        ev.code  = mokz::KeyCode::PrintableAscii;
        ev.ascii = static_cast<char>('1' + (sym - FcitxKey_KP_1));
        return ev;
    }

    if (sym >= 0x20 && sym <= 0x7E) {
        ev.code  = mokz::KeyCode::PrintableAscii;
        ev.ascii = static_cast<char>(sym);
        return ev;
    }

    return ev;
}

} // namespace

class MokzAddon : public fcitx::InputMethodEngineV2 {
public:
    explicit MokzAddon(fcitx::AddonManager*)
        : session_(runtime_) {
        if (!runtime_.init(mokz::platform::defaultSystemDataDir(),
                           mokz::platform::defaultUserDataDir())) {
            FCITX_ERROR() << "[MokzAddon] Failed to initialize hp-ime Stage1/Reranker engines";
        }
    }

    ~MokzAddon() override {
        runtime_.saveHistory();
    }

    std::vector<fcitx::InputMethodEntry> listInputMethods() override {
        std::vector<fcitx::InputMethodEntry> entries;
        entries.emplace_back("mokz", "Mokz", "ja", "mokz")
               .setLabel("あ")
               .setIcon("input-keyboard");
        return entries;
    }

    void activate(const fcitx::InputMethodEntry&, fcitx::InputContextEvent&) override {}

    void deactivate(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) override {
        auto* ic = event.inputContext();
        const auto out = session_.commitOnDeactivate();
        renderOutput(ic, out);
    }

    void reset(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) override {
        auto* ic = event.inputContext();
        const auto out = session_.reset();
        renderOutput(ic, out);
    }

    void keyEvent(const fcitx::InputMethodEntry&, fcitx::KeyEvent& event) override try {
        if (event.isRelease()) return;
        auto* ic = event.inputContext();
        if (!ic) return;

        // rawKey を参照し、Shift+英字を正規化前に確実に捕捉する
        const mokz::KeyEvent coreEv = translateFcitxKey(event.rawKey());
        if (coreEv.code == mokz::KeyCode::Unknown) return;

        const auto out = session_.handleKeyEvent(coreEv);
        if (out.consumed) {
            renderOutput(ic, out);
            event.filterAndAccept();
        }
    } catch (const std::exception& e) {
        FCITX_ERROR() << "[MokzAddon] Exception caught in keyEvent firewall: " << e.what();
    } catch (...) {
        FCITX_ERROR() << "[MokzAddon] Unknown exception caught in keyEvent firewall.";
    }

private:
    mokz::fcitx5_ui::SuggestWord::SelectCallback makeSelectCallback() {
        return [this](fcitx::InputContext* ic, int index) {
            const auto out = session_.selectCandidate(index);
            if (out.consumed) {
                renderOutput(ic, out);
            }
        };
    }

    void renderOutput(fcitx::InputContext* ic, const mokz::SessionOutput& out) {
        mokz::fcitx5_ui::PreeditRenderer::renderSessionOutput(ic, out, makeSelectCallback());
    }

    mokz::EngineRuntime  runtime_;
    mokz::MokzSession    session_;
};

class MokzAddonFactory : public fcitx::AddonFactory {
    fcitx::AddonInstance* create(fcitx::AddonManager* manager) override {
        return new MokzAddon(manager);
    }
};

FCITX_ADDON_FACTORY(MokzAddonFactory);
