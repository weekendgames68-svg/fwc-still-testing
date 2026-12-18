#include "Session.hpp"

#include <Geode/ui/MDPopup.hpp>
#include <Geode/utils/file.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>

namespace fwc {

// A hair over 1/240 so the game's own step accumulator always yields (at least) one step.
static constexpr float kStepDt = (1.f / 240.f) * 1.0005f;

// ---------------------------------------------------------------------------------------------
// GameBackend
// ---------------------------------------------------------------------------------------------

uint64_t GameBackend::frameNow() const {
    int64_t p = int64_t(pl->m_gameState.m_currentProgress) - m_base;
    return p < 0 ? 0 : uint64_t(p);
}

bool GameBackend::anyHeld() const {
    for (auto const& p : m_held) for (int c : p) if (c) return true;
    return false;
}

void GameBackend::trackHeld(Input const& in) {
    m_held[in.player2 ? 1 : 0][in.button & 3] = in.down ? 1 : 0;
}

void GameBackend::recordTrace() {
    uint64_t f = frameNow();
    if (m_trace.size() <= f) m_trace.resize(f + 1);
    m_trace[f] = {
        pl->m_player1->getPositionX(), pl->m_player1->getPositionY(),
        pl->m_player2->getPositionX(), pl->m_player2->getPositionY(),
    };
}

bool GameBackend::traceMatches() const {
    uint64_t f = frameNow();
    if (f >= m_trace.size()) return false;
    auto const& t = m_trace[f];
    auto close = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    return close(t[0], pl->m_player1->getPositionX()) && close(t[1], pl->m_player1->getPositionY())
        && close(t[2], pl->m_player2->getPositionX()) && close(t[3], pl->m_player2->getPositionY());
}

void GameBackend::startFromReset() {
    m_phase = Phase::Trial;
    m_dead = false;
    m_completed = false;
    m_held = {};
    m_stalled = 0;
    m_nextInput = 0;
    pl->resetLevel();
    m_base = int64_t(pl->m_gameState.m_currentProgress);
    m_lastCpFrame = 0;
}

void GameBackend::loadCheckpoint(size_t idx, std::vector<Input> const& inputs) {
    auto& c = m_cps[idx];
    m_dead = false;
    m_completed = false;
    m_held = {};
    m_stalled = 0;
    pl->loadFromCheckpoint(c.obj);
    // Keep our frame numbering independent of whether the game restores its own progress counter.
    m_base = int64_t(pl->m_gameState.m_currentProgress) - int64_t(c.frame);
    m_nextInput = 0;
    while (m_nextInput < inputs.size() && inputs[m_nextInput].frame < c.frame) m_nextInput++;
    m_phase = Phase::Trial;
}

void GameBackend::startFromBest(uint64_t firstChanged) {
    uint64_t lastTraceFrame = m_trace.size() >= 2 ? m_trace.size() - 2 : 0;
    for (size_t i = m_cps.size(); i-- > 0;) {
        auto& c = m_cps[i];
        if (c.bad || c.frame > firstChanged) continue;
        if (c.verified) {
            loadCheckpoint(i, m_plan.inputs);
            return;
        }
        // First use: replay the unmodified macro from this checkpoint and compare it with the
        // baseline run. If the game's checkpoint restore is not exact, we never use it.
        if (c.frame >= lastTraceFrame) {
            c.bad = true;
            continue;
        }
        m_verifyIdx = i;
        m_verifyEnd = std::min<uint64_t>(c.frame + 2 * uint64_t(std::max(1, checkpointInterval)), lastTraceFrame);
        loadCheckpoint(i, m_baselineInputs);
        m_phase = Phase::Verify;
        return;
    }
    startFromReset();
}

void GameBackend::begin(Plan const& plan) {
    m_plan = plan;
    if (plan.baseline) {
        m_baselineInputs = plan.inputs;
        m_cps.clear();
        m_trace.clear();
        m_buildCps = checkpointInterval > 0;
        startFromReset();
        recordTrace();
    } else {
        m_buildCps = false;
        startFromBest(plan.firstChanged);
    }
}

void GameBackend::onProcessCommands(GJBaseGameLayer* layer) {
    if (m_dead || m_completed) return;
    auto const& inputs = m_phase == Phase::Verify ? m_baselineInputs : m_plan.inputs;
    uint64_t f = frameNow();
    while (m_nextInput < inputs.size() && inputs[m_nextInput].frame <= f) {
        auto const& in = inputs[m_nextInput++];
        trackHeld(in);
        injecting = true;
        layer->handleButton(in.down, in.button, !in.player2);
        injecting = false;
    }
}

void GameBackend::onDeath() {
    if (m_dead) return;
    m_dead = true;
    m_deathFrame = frameNow();
}

void GameBackend::onComplete() {
    m_completed = true;
}

void GameBackend::doStep() {
    auto before = pl->m_gameState.m_currentProgress;
    pl->m_extraDelta = 0.0;
    pl->m_resumeTimer = 0;
    stepFn();
    if (pl->m_gameState.m_currentProgress == before) {
        if (++m_stalled >= 5000) {
            error = "The game stopped advancing physics steps. Is the level paused or still counting down?";
        }
    } else {
        m_stalled = 0;
    }
}

void GameBackend::maybeCheckpoint() {
    if (!m_buildCps || m_dead || m_completed || anyHeld()) return;
    uint64_t f = frameNow();
    if (f < m_lastCpFrame + uint64_t(checkpointInterval)) return;
    CheckpointObject* obj = pl->createCheckpoint();
    if (!obj) return;
    SavedCheckpoint c;
    c.frame = f;
    c.obj = obj;
    m_cps.push_back(std::move(c));
    m_lastCpFrame = f;
}

std::optional<RunResult> GameBackend::stepTrial() {
    if (m_completed) return RunResult{Outcome::Completed, frameNow()};
    if (m_dead) return RunResult{Outcome::Died, m_deathFrame};
    if (frameNow() >= m_plan.limit) return RunResult{Outcome::Reached, frameNow()};
    doStep();
    if (m_plan.baseline) {
        recordTrace();
        maybeCheckpoint();
    }
    return std::nullopt;
}

std::optional<RunResult> GameBackend::stepVerify() {
    auto finishVerify = [this](bool ok) {
        m_cps[m_verifyIdx].verified = ok;
        m_cps[m_verifyIdx].bad = !ok;
        startFromBest(m_plan.firstChanged);
    };
    if (m_dead || m_completed) {
        finishVerify(false);
        return std::nullopt;
    }
    if (frameNow() >= m_verifyEnd) {
        finishVerify(true);
        return std::nullopt;
    }
    doStep();
    if (!traceMatches()) finishVerify(false);
    return std::nullopt;
}

std::optional<RunResult> GameBackend::advance(int maxSteps) {
    for (int n = 0; n < maxSteps; n++) {
        if (!error.empty()) return RunResult{Outcome::Died, 0};
        auto r = m_phase == Phase::Verify ? stepVerify() : stepTrial();
        if (r) return r;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------------------------

static std::string fmtDuration(double seconds) {
    long s = long(seconds + 0.5);
    if (s >= 3600) return fmt::format("{}h {:02}m", s / 3600, (s % 3600) / 60);
    if (s >= 60) return fmt::format("{}m {:02}s", s / 60, s % 60);
    return fmt::format("{}s", s);
}

static std::string safeStem(std::string name) {
    auto dot = name.rfind('.');
    if (dot != std::string::npos) name.erase(dot);
    for (auto& c : name) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.')) c = '_';
    }
    return name.empty() ? "macro" : name;
}

bool Session::loadMacro(std::vector<uint8_t> const& bytes, std::string name, std::string& err) {
    Macro m;
    if (!parseGdr2(bytes, m, err)) return false;
    if (m.inputs.empty()) {
        err = "The macro contains no inputs.";
        return false;
    }
    macro = std::move(m);
    macroName = std::move(name);
    return true;
}

bool Session::start(PlayLayer* pl, std::string& err) {
    if (counting) { err = "Already counting."; return false; }
    if (!macro) { err = "Load a macro first."; return false; }
    if (!pl) { err = "Open this from the pause menu inside a level."; return false; }

    auto* mod = Mod::get();
    Settings s;
    s.maxWindow = int(mod->getSettingValue<int64_t>("max-window"));
    s.lookahead = int(mod->getSettingValue<int64_t>("lookahead"));
    s.tailFrames = int(mod->getSettingValue<int64_t>("tail-frames"));
    s.countReleases = mod->getSettingValue<bool>("count-releases");
    s.countPlayer2 = mod->getSettingValue<bool>("count-player-2");
    int cpInterval = int(mod->getSettingValue<int64_t>("checkpoint-interval"));
    m_budgetMs = int(mod->getSettingValue<int64_t>("time-slice-ms"));

    if (std::fabs(macro->framerate - 240.0) > 0.5) {
        err = fmt::format("This macro was recorded at {} TPS. Only 240 TPS macros are supported for now.", macro->framerate);
        return false;
    }
    if (macro->platformer != pl->m_isPlatformer) {
        err = macro->platformer ? "This is a platformer macro but the current level is classic."
                                : "This is a classic macro but the current level is a platformer.";
        return false;
    }
    if (macro->levelId != 0 && pl->m_level && pl->m_level->m_levelID.value() != 0
        && uint64_t(pl->m_level->m_levelID.value()) != macro->levelId) {
        err = fmt::format("This macro is for level ID {} but you are playing level ID {}.",
            macro->levelId, pl->m_level->m_levelID.value());
        return false;
    }

    engine = std::make_unique<Engine>(*macro, s);
    backend = GameBackend();
    backend.pl = pl;
    backend.checkpointInterval = cpInterval;

    if (pl->m_isPracticeMode) pl->togglePracticeMode(false);

    auto* fmod = FMODAudioEngine::sharedEngine();
    m_savedMusic = fmod->m_musicVolume;
    m_savedSfx = fmod->m_sfxVolume;
    fmod->setBackgroundMusicVolume(0.f);
    fmod->setEffectsVolume(0.f);

    layer = pl;
    counting = true;
    m_started = Clock::now();
    m_lastHud = m_started - std::chrono::seconds(1);

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    m_hud = CCLabelBMFont::create("Starting...", "bigFont.fnt");
    m_hud->setScale(0.4f);
    m_hud->setPosition({winSize.width / 2, winSize.height - 45.f});
    m_hud->setZOrder(1000);
    pl->m_uiLayer->addChild(m_hud);

    log::info("Counting started: {} inputs, checkpoint interval {}", macro->inputs.size(), cpInterval);
    return true;
}

void Session::updateHud() {
    auto now = Clock::now();
    if (now - m_lastHud < std::chrono::milliseconds(200) || !m_hud) return;
    m_lastHud = now;
    double elapsed = std::chrono::duration<double>(now - m_started).count();
    size_t done = engine->doneCount(), total = engine->totalCount();
    std::string text;
    if (total == 0) {
        text = "Counting: replaying the macro...\n(pause to cancel)";
    } else {
        std::string eta = "...";
        if (done > 0 && total > done) eta = fmtDuration(elapsed / done * double(total - done));
        text = fmt::format("Counting inputs {}/{}\nElapsed {}   ETA {}\nFast checkpoints: {}/{}\n(pause to cancel)",
            done, total, fmtDuration(elapsed), eta, backend.usableCheckpoints(), backend.checkpointCount());
    }
    m_hud->setString(text.c_str());
}

void Session::tick(PlayLayer* pl, std::function<void()> stepOnce) {
    backend.pl = pl;
    backend.stepFn = std::move(stepOnce);
    updateHud();
    log::info("tick: progress={}", pl->m_gameState.m_currentProgress);
    auto t0 = Clock::now();
    for (;;) {
        bool done = engine->pump(backend, 300);
        if (!backend.error.empty()) {
            std::string msg = backend.error;
            cancel(true);
            FLAlertLayer::create("Window Counter", msg, "OK")->show();
            return;
        }
        if (done) {
            finish();
            return;
        }
        if (Clock::now() - t0 > std::chrono::milliseconds(m_budgetMs)) break;
    }
    updateHud();
}

void Session::teardown() {
    counting = false;
    if (m_hud) {
        m_hud->removeFromParent();
        m_hud = nullptr;
    }
    auto* fmod = FMODAudioEngine::sharedEngine();
    fmod->setBackgroundMusicVolume(m_savedMusic);
    fmod->setEffectsVolume(m_savedSfx);
    backend.release();
    layer = nullptr;
}

void Session::cancel(bool resetLevel) {
    if (!counting) return;
    auto* pl = layer;
    teardown();
    if (resetLevel && pl) {
        queueInMainThread([pl] {
            if (PlayLayer::get() == pl) pl->resetLevel();
        });
    }
    log::info("Counting cancelled");
}

void Session::finish() {
    auto* pl = layer;
    double elapsed = std::chrono::duration<double>(Clock::now() - m_started).count();

    lastReport = makeSummary(*engine);
    auto dir = Mod::get()->getSaveDir();
    (void)utils::file::createDirectoryAll(dir);
    auto path = dir / (safeStem(macroName) + "-windows.csv");
    auto written = utils::file::writeString(path, makeCsv(*engine));
    lastExportPath = path.string();
    lastReport += fmt::format("\n**Time taken:** {}  \n", fmtDuration(elapsed));
    if (written) lastReport += fmt::format("**Exported:** `{}`  \n", lastExportPath);
    else lastReport += "*(could not write the CSV export)*  \n";

    teardown();
    log::info("Counting finished in {:.1f}s", elapsed);

    queueInMainThread([pl] {
        if (PlayLayer::get() == pl) {
            pl->resetLevel();
            pl->pauseGame(false);
        }
        MDPopup::create("Window Counter - Results", Session::get().lastReport, "OK")->show();
    });
}

} // namespace fwc
