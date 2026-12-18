#include "CounterPopup.hpp"

#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/MDPopup.hpp>

#include "Session.hpp"

using namespace geode::prelude;

namespace fwc {

CounterPopup* CounterPopup::create() {
    auto ret = new CounterPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CounterPopup::init() {
    if (!Popup::init(320.f, 190.f, "square01_001.png")) return false;
    this->setTitle("Frame Window Counter");

    m_status = Label::create("", "chatFont.fnt");
    m_status->setScale(0.7f);
    m_status->setMaxWidth(m_mainLayer->getContentWidth() / 0.7f - 30.f);
    m_status->setAlignment(Label::Alignment::Center);
    m_mainLayer->addChildAtPosition(m_status, Anchor::Center, {0.f, 40.f});

    auto addBtn = [this](char const* text, ccColor3B const*, CCPoint pos, auto cb) {
        auto b = Button::createWithNode(ButtonSprite::create(text, "goldFont.fnt", "GJ_button_01.png", 0.7f), cb);
        b->setScaleMultiplier(1.1f);
        m_mainLayer->addChildAtPosition(b, Anchor::Center, pos);
    };

    addBtn("Load .gdr2", nullptr, {-75.f, -5.f}, [this](Button*) { this->onLoad(); });
    addBtn("Count", nullptr, {75.f, -5.f}, [this](Button*) { this->onCount(); });
    addBtn("Last results", nullptr, {-75.f, -45.f}, [this](Button*) {
        auto& s = Session::get();
        if (s.lastReport.empty()) {
            FLAlertLayer::create("Window Counter", "No results yet. Load a macro and press Count.", "OK")->show();
            return;
        }
        MDPopup::create("Window Counter - Results", s.lastReport, "OK")->show();
    });
    addBtn("Settings", nullptr, {75.f, -45.f}, [](Button*) { openSettingsPopup(Mod::get()); });

    this->refreshStatus();
    return true;
}

void CounterPopup::refreshStatus() {
    auto& s = Session::get();
    if (!s.macro) {
        m_status->setText("No macro loaded.\nLoad a .gdr2 macro recorded on this level.");
        return;
    }
    auto const& m = *s.macro;
    m_status->setText(fmt::format("{}\n{} inputs, {} TPS{}", s.macroName, m.inputs.size(), m.framerate,
        m.levelName.empty() ? "" : fmt::format(", level: {}", m.levelName)));
}

void CounterPopup::onLoad() {
    file::FilePickOptions opts;
    opts.filters.push_back({"GDR2 macros", {"*.gdr2"}});
    m_pick.spawn(file::pick(file::PickMode::OpenFile, std::move(opts)), [this](file::PickResult res) {
        if (!res.isOk()) {
            FLAlertLayer::create("Window Counter", "Could not open the file picker.", "OK")->show();
            return;
        }
        auto path = std::move(res).unwrap();
        if (!path) return; // cancelled
        auto bytes = utils::file::readBinary(*path);
        if (!bytes) {
            FLAlertLayer::create("Window Counter", "Could not read that file.", "OK")->show();
            return;
        }
        std::string err;
        std::string name = std::string{path->filename().value_or("macro.gdr2")};
        if (!Session::get().loadMacro(bytes.unwrap(), name, err)) {
            FLAlertLayer::create("Window Counter", fmt::format("Could not load macro:\n{}", err), "OK")->show();
            return;
        }
        this->refreshStatus();
    });
}

void CounterPopup::onCount() {
    auto* pl = PlayLayer::get();
    std::string err;
    if (!Session::get().start(pl, err)) {
        FLAlertLayer::create("Window Counter", err, "OK")->show();
        return;
    }
    // Close this popup and resume the level; counting is driven from PlayLayer::update.
    this->onClose(nullptr);
    if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
        if (auto pause = scene->getChildByType<PauseLayer>(0)) pause->onResume(nullptr);
    }
}

} // namespace fwc
