#pragma once
// Game-side glue: replays the loaded macro inside PlayLayer with one input shifted, and feeds the
// outcomes to the (pure) counting engine in core/.
#include <Geode/Geode.hpp>

#include "counter.hpp"
#include "report.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace fwc {

struct SavedCheckpoint {
    uint64_t frame = 0;
    Ref<CheckpointObject> obj;
    bool verified = false;
    bool bad = false;
};

class GameBackend final : public Backend {
public:
    PlayLayer* pl = nullptr;
    std::function<void()> stepFn;   // performs exactly one fixed-size PlayLayer::update
    int checkpointInterval = 240;   // 0 disables checkpoints (every run restarts the level)
    bool injecting = false;         // true while we call handleButton ourselves
    std::string error;              // set if the engine could not step the game

    void begin(Plan const& plan) override;
    std::optional<RunResult> advance(int maxSteps) override;

    // called from the hooks
    void onProcessCommands(GJBaseGameLayer* layer);
    void onDeath();
    void onComplete();

    size_t checkpointCount() const { return m_cps.size(); }
    size_t usableCheckpoints() const {
        size_t n = 0;
        for (auto const& c : m_cps) n += c.verified && !c.bad;
        return n;
    }
    void release() { m_cps.clear(); m_trace.clear(); }

private:
    enum class Phase { Trial, Verify };

    uint64_t frameNow() const;
    void startFromReset();
    void startFromBest(uint64_t firstChanged);
    void loadCheckpoint(size_t idx, std::vector<Input> const& inputs);
    bool anyHeld() const;
    void trackHeld(Input const& in);
    void recordTrace();
    void doStep();
    bool traceMatches() const;
    std::optional<RunResult> stepTrial();
    std::optional<RunResult> stepVerify();
    void maybeCheckpoint();

    Plan m_plan;
    std::vector<Input> m_baselineInputs;
    Phase m_phase = Phase::Trial;
    size_t m_nextInput = 0;
    int64_t m_base = 0;
    bool m_dead = false;
    bool m_completed = false;
    uint64_t m_deathFrame = 0;
    std::array<std::array<int, 4>, 2> m_held{};
    int m_stalled = 0;

    // checkpoints + the baseline position trace used to verify them
    std::vector<SavedCheckpoint> m_cps;
    std::vector<std::array<float, 4>> m_trace;
    uint64_t m_lastCpFrame = 0;
    bool m_buildCps = false;
    size_t m_verifyIdx = 0;
    uint64_t m_verifyEnd = 0;
};

class Session {
public:
    static Session& get() {
        static Session s;
        return s;
    }

    // loaded macro
    std::optional<Macro> macro;
    std::string macroName;
    std::string lastReport;     // markdown for the results popup
    std::string lastExportPath;

    // counting state
    bool counting = false;
    PlayLayer* layer = nullptr;
    std::unique_ptr<Engine> engine;
    GameBackend backend;

    bool loadMacro(std::vector<uint8_t> const& bytes, std::string name, std::string& err);
    bool start(PlayLayer* pl, std::string& err);
    void tick(PlayLayer* pl, std::function<void()> stepOnce);
    void cancel(bool resetLevel);

private:
    void finish();
    void updateHud();
    void teardown();

    using Clock = std::chrono::steady_clock;
    Clock::time_point m_started;
    Clock::time_point m_lastHud;
    int m_budgetMs = 25;
    float m_savedMusic = 1.f, m_savedSfx = 1.f;
    Ref<CCLabelBMFont> m_hud;
};

} // namespace fwc
