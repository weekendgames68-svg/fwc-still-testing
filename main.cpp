#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include "Session.hpp"
#include "CounterPopup.hpp"

using namespace geode::prelude;

// Inject the (possibly shifted) macro inputs at the start of every physics step, and swallow real
// player input while a count is running.
class $modify(FwcGameLayer, GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto& s = fwc::Session::get();
        if (s.counting && static_cast<GJBaseGameLayer*>(s.layer) == this) {
            s.backend.onProcessCommands(this);
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        auto& s = fwc::Session::get();
        if (s.counting && static_cast<GJBaseGameLayer*>(s.layer) == this && !s.backend.injecting) return;
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

class $modify(FwcPlayLayer, PlayLayer) {
    // One fixed-size physics step through the game's own update loop.
    void fwcStep() {
        PlayLayer::update(1.f / 240.f * 1.0005f);
    }

    void update(float dt) {
        auto& s = fwc::Session::get();
        if (!s.counting || s.layer != this) {
            PlayLayer::update(dt);
            return;
        }
        // Counting: ignore real time, drive the simulation ourselves.
        s.tick(this, [this] { static_cast<FwcPlayLayer*>(this)->fwcStep(); });
    }

    // Deaths and completions are recorded instead of played out.
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        auto& s = fwc::Session::get();
        if (s.counting && s.layer == this) {
            s.backend.onDeath();
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        auto& s = fwc::Session::get();
        if (s.counting && s.layer == this) {
            s.backend.onComplete();
            return;
        }
        PlayLayer::levelComplete();
    }

    // Pausing (pause button / Esc / Android back) cancels a running count.
    void pauseGame(bool unfocused) {
        auto& s = fwc::Session::get();
        if (s.counting && s.layer == this) {
            s.cancel(true);
            return;
        }
        PlayLayer::pauseGame(unfocused);
    }

    void onQuit() {
        fwc::Session::get().cancel(false);
        PlayLayer::onQuit();
    }
};

class $modify(FwcPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto spr = ButtonSprite::create("Windows", "goldFont.fnt", "GJ_button_01.png", 0.6f);
        auto btn = Button::createWithNode(spr, [](Button*) {
            fwc::CounterPopup::create()->show();
        });
        btn->setID("window-counter-button"_spr);

        if (auto menu = this->getChildByIDRecursive("right-button-menu")) {
            menu->addChild(btn);
            menu->updateLayout();
        } else {
            auto winSize = CCDirector::sharedDirector()->getWinSize();
            auto fallbackMenu = CCMenu::create();
            fallbackMenu->setPosition({winSize.width - 50.f, 40.f});
            fallbackMenu->addChild(btn);
            this->addChild(fallbackMenu);
        }
    }
};
