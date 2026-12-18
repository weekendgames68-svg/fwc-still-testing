#pragma once
#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>

namespace fwc {

class CounterPopup : public geode::Popup {
protected:
    geode::Label* m_status = nullptr;
    geode::async::TaskHolder<geode::utils::file::PickResult> m_pick;

    bool init();
    void refreshStatus();
    void onLoad();
    void onCount();

public:
    static CounterPopup* create();
};

} // namespace fwc
