#pragma once
// Frame-window counting engine. Pure logic: it never touches the game.
// A Backend runs simulations ("runs") of the macro with one input shifted; the Engine decides
// which runs to ask for and turns the outcomes into per-input windows.

#include "gdr2.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fwc {

struct Settings {
    int maxWindow = 30;        // never test more than this many frames to either side
    int lookahead = 1;         // must survive until the Nth next press of the same player
    int tailFrames = 120;      // for the last inputs: frames to survive after the final input
    bool countReleases = false;
    bool countPlayer2 = true;
};

constexpr uint64_t kNever = std::numeric_limits<uint64_t>::max();

// One simulation request.
struct Plan {
    std::vector<Input> inputs;       // full input schedule for this run, sorted by frame
    uint64_t firstChanged = kNever;  // earliest frame where this differs from the unmodified macro
    uint64_t limit = 0;              // the run succeeds once this frame is reached
    bool baseline = false;           // true for the unmodified full-macro run
};

enum class Outcome { Reached, Completed, Died };

struct RunResult {
    Outcome outcome = Outcome::Died;
    uint64_t frame = 0; // frame at which the run ended
};

class Backend {
public:
    virtual ~Backend() = default;
    virtual void begin(Plan const& plan) = 0;
    // Advance at most maxSteps physics steps. Returns the result once the run has ended.
    virtual std::optional<RunResult> advance(int maxSteps) = 0;
};

struct InputResult {
    enum class Status { Pending, Ok, MacroFails } status = Status::Pending;
    int early = 0;            // frames the input can be moved earlier and still pass
    int late = 0;             // frames the input can be moved later and still pass
    bool earlyCapped = false; // search stopped at a neighbouring input / maxWindow, not at a death
    bool lateCapped = false;
    int total() const { return early + late + 1; }
};

class Engine {
public:
    Engine(Macro macro, Settings settings) : m_macro(std::move(macro)), m_s(settings) {
        auto& in = m_macro.inputs;
        std::stable_sort(in.begin(), in.end(), [](Input const& a, Input const& b) { return a.frame < b.frame; });
        m_results.resize(in.size());
        for (size_t i = 0; i < in.size(); i++) {
            bool counted = (in[i].down || m_s.countReleases) && (!in[i].player2 || m_s.countPlayer2);
            m_counted.push_back(counted);
        }
        m_macroEnd = in.empty() ? 0 : in.back().frame;
        m_state = State::StartBaseline;
    }

    Macro const& macro() const { return m_macro; }
    Settings const& settings() const { return m_s; }
    std::vector<InputResult> const& results() const { return m_results; }
    bool isCounted(size_t i) const { return m_counted[i]; }
    bool finished() const { return m_state == State::Done; }
    bool baselineCompleted() const { return m_baselineCompleted; }
    uint64_t baselineDeathFrame() const { return m_baselineDeath; }
    size_t doneCount() const { return m_nextEvent - m_skipped; }
    size_t totalCount() const { return m_totalCounted; }
    size_t currentEvent() const { return m_nextEvent; }

    // Frame at which a trial for input i must still be alive. Public so tests/UI can inspect it.
    uint64_t limitFor(size_t i) const {
        auto const& in = m_macro.inputs;
        int need = std::max(1, m_s.lookahead);
        for (size_t j = i + 1; j < in.size(); j++) {
            if (in[j].down && in[j].player2 == in[i].player2 && in[j].frame > in[i].frame) {
                if (--need == 0) return in[j].frame;
            }
        }
        return std::max(m_macroEnd, in[i].frame) + uint64_t(m_s.tailFrames);
    }

    // Drive the engine. Call repeatedly until it returns true.
    bool pump(Backend& be, int maxSteps) {
        for (;;) {
            switch (m_state) {
                case State::StartBaseline: {
                    Plan p;
                    p.inputs = m_macro.inputs;
                    p.limit = m_macroEnd + uint64_t(m_s.tailFrames);
                    p.baseline = true;
                    be.begin(p);
                    m_state = State::RunBaseline;
                    continue;
                }
                case State::RunBaseline: {
                    auto r = be.advance(maxSteps);
                    if (!r) return false;
                    m_baselineCompleted = r->outcome != Outcome::Died;
                    m_baselineDeath = m_baselineCompleted ? kNever : r->frame;
                    m_totalCounted = 0;
                    for (size_t i = 0; i < m_counted.size(); i++) m_totalCounted += m_counted[i];
                    m_state = State::NextEvent;
                    continue;
                }
                case State::NextEvent: {
                    while (m_nextEvent < m_macro.inputs.size() && !m_counted[m_nextEvent]) {
                        m_nextEvent++;
                        m_skipped++;
                    }
                    if (m_nextEvent >= m_macro.inputs.size()) {
                        m_state = State::Done;
                        return true;
                    }
                    size_t i = m_nextEvent;
                    m_limit = limitFor(i);
                    if (m_baselineDeath <= m_limit) {
                        // The unmodified macro already dies before this input's test would finish.
                        m_results[i].status = InputResult::Status::MacroFails;
                        m_nextEvent++;
                        continue;
                    }
                    computeBounds(i);
                    m_dir = -1;
                    m_step = 0;
                    m_state = State::StartTrial;
                    continue;
                }
                case State::StartTrial: {
                    size_t i = m_nextEvent;
                    int64_t d = int64_t(m_dir) * int64_t(m_step + 1);
                    int64_t nf = int64_t(m_macro.inputs[i].frame) + d;
                    bool capped = false;
                    if (m_step >= m_s.maxWindow) capped = true;
                    if (nf <= m_lowExclusive || nf >= m_highExclusive) capped = true;
                    if (capped) {
                        finishDirection(true);
                        continue;
                    }
                    Plan p;
                    p.inputs = m_macro.inputs;
                    p.inputs[i].frame = uint64_t(nf);
                    std::stable_sort(p.inputs.begin(), p.inputs.end(),
                        [](Input const& a, Input const& b) { return a.frame < b.frame; });
                    p.firstChanged = std::min<uint64_t>(m_macro.inputs[i].frame, uint64_t(nf));
                    p.limit = m_limit;
                    be.begin(p);
                    m_state = State::RunTrial;
                    continue;
                }
                case State::RunTrial: {
                    auto r = be.advance(maxSteps);
                    if (!r) return false;
                    if (r->outcome == Outcome::Died) {
                        finishDirection(false);
                    } else {
                        m_step++;
                        m_state = State::StartTrial;
                    }
                    continue;
                }
                case State::Done:
                    return true;
            }
        }
    }

private:
    enum class State { StartBaseline, RunBaseline, NextEvent, StartTrial, RunTrial, Done };

    // Moving an input onto/over the previous or next input of the same player+button would
    // reorder the macro, so those frames end the search.
    void computeBounds(size_t i) {
        auto const& in = m_macro.inputs;
        m_lowExclusive = -1;
        m_highExclusive = std::numeric_limits<int64_t>::max();
        for (size_t j = i; j-- > 0;) {
            if (in[j].player2 == in[i].player2 && in[j].button == in[i].button) {
                m_lowExclusive = int64_t(in[j].frame);
                break;
            }
        }
        for (size_t j = i + 1; j < in.size(); j++) {
            if (in[j].player2 == in[i].player2 && in[j].button == in[i].button) {
                m_highExclusive = int64_t(in[j].frame);
                break;
            }
        }
    }

    void finishDirection(bool capped) {
        auto& res = m_results[m_nextEvent];
        res.status = InputResult::Status::Ok;
        if (m_dir < 0) {
            res.early = m_step;
            res.earlyCapped = capped;
            m_dir = +1;
            m_step = 0;
            m_state = State::StartTrial;
        } else {
            res.late = m_step;
            res.lateCapped = capped;
            m_nextEvent++;
            m_state = State::NextEvent;
        }
    }

    Macro m_macro;
    Settings m_s;
    std::vector<InputResult> m_results;
    std::vector<bool> m_counted;
    State m_state = State::Done;
    uint64_t m_macroEnd = 0;
    bool m_baselineCompleted = false;
    uint64_t m_baselineDeath = kNever;
    size_t m_nextEvent = 0;
    size_t m_skipped = 0;
    size_t m_totalCounted = 0;
    uint64_t m_limit = 0;
    int m_dir = -1;
    int m_step = 0;
    int64_t m_lowExclusive = -1;
    int64_t m_highExclusive = 0;
};

} // namespace fwc
