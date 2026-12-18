#pragma once
// Turns engine results into CSV / readable text. Pure logic, no game dependencies.
#include "counter.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <numeric>
#include <string>
#include <vector>

namespace fwc {

inline std::string fmtMs(double framerate, int frames) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f", frames * 1000.0 / framerate);
    return buf;
}

inline const char* inputKind(Input const& in) {
    if (in.button == 2) return in.down ? "left press" : "left release";
    if (in.button == 3) return in.down ? "right press" : "right release";
    return in.down ? "click" : "release";
}

inline std::string makeCsv(Engine const& e) {
    auto const& m = e.macro();
    std::string out = "index,frame,time_s,player,type,status,early,late,window_frames,window_ms,early_capped,late_capped\n";
    char buf[256];
    for (size_t i = 0; i < m.inputs.size(); i++) {
        if (!e.isCounted(i)) continue;
        auto const& in = m.inputs[i];
        auto const& r = e.results()[i];
        const char* status = r.status == InputResult::Status::Ok ? "ok"
            : r.status == InputResult::Status::MacroFails ? "macro_fails" : "pending";
        bool ok = r.status == InputResult::Status::Ok;
        std::snprintf(buf, sizeof buf, "%zu,%llu,%.4f,%d,%s,%s,", i, (unsigned long long)in.frame,
            in.frame / m.framerate, in.player2 ? 2 : 1, inputKind(in), status);
        out += buf;
        if (ok) {
            std::snprintf(buf, sizeof buf, "%d,%d,%d,%s,%d,%d\n", r.early, r.late, r.total(),
                fmtMs(m.framerate, r.total()).c_str(), r.earlyCapped ? 1 : 0, r.lateCapped ? 1 : 0);
        } else {
            std::snprintf(buf, sizeof buf, ",,,,,\n");
        }
        out += buf;
    }
    return out;
}

// Markdown-ish text for the in-game popup (Geode MD subset: bold, colour tags, lists).
inline std::string makeSummary(Engine const& e, size_t showTightest = 40) {
    auto const& m = e.macro();
    std::vector<size_t> ok, bad;
    for (size_t i = 0; i < m.inputs.size(); i++) {
        if (!e.isCounted(i)) continue;
        (e.results()[i].status == InputResult::Status::Ok ? ok : bad).push_back(i);
    }
    std::string out;
    char buf[768];
    std::snprintf(buf, sizeof buf, "**Level:** %s (%llu)  \n**Macro:** %zu inputs @ %.0f TPS  \n",
        m.levelName.empty() ? "?" : m.levelName.c_str(), (unsigned long long)m.levelId, m.inputs.size(), m.framerate);
    out += buf;
    if (!e.baselineCompleted()) {
        std::snprintf(buf, sizeof buf,
            "<cr>The unmodified macro died at frame %llu while being replayed.</c> Inputs after that point cannot be counted. "
            "This usually means the macro does not replay exactly in this engine (physics bypass / different TPS, "
            "frame offset, random triggers) or it is not a full completion.  \n",
            (unsigned long long)e.baselineDeathFrame());
        out += buf;
    }
    std::snprintf(buf, sizeof buf, "**Counted:** %zu inputs, %zu could not be validated  \n\n", ok.size(), bad.size());
    out += buf;
    if (ok.empty()) return out;

    std::vector<int> totals;
    for (size_t i : ok) totals.push_back(e.results()[i].total());
    std::vector<int> sorted = totals;
    std::sort(sorted.begin(), sorted.end());
    double avg = std::accumulate(sorted.begin(), sorted.end(), 0.0) / sorted.size();
    std::snprintf(buf, sizeof buf, "**Tightest:** %df (%s ms)  \n**Median:** %df  \n**Average:** %.1ff  \n**Loosest:** %df  \n\n",
        sorted.front(), fmtMs(m.framerate, sorted.front()).c_str(), sorted[sorted.size() / 2], avg, sorted.back());
    out += buf;

    std::map<int, int> hist;
    for (int t : totals) hist[std::min(t, 20)]++;
    out += "**Windows:**  \n";
    for (auto const& [w, n] : hist) {
        std::snprintf(buf, sizeof buf, "- %d%sf: %d input%s\n", w, w >= 20 ? "+" : "", n, n == 1 ? "" : "s");
        out += buf;
    }

    std::vector<size_t> order = ok;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return e.results()[a].total() < e.results()[b].total();
    });
    out += "\n**Tightest inputs:**  \n";
    for (size_t k = 0; k < order.size() && k < showTightest; k++) {
        size_t i = order[k];
        auto const& r = e.results()[i];
        auto const& in = m.inputs[i];
        std::snprintf(buf, sizeof buf, "- #%zu frame %llu P%d %s: <cy>-%d%s / +%d%s</c> = <cg>%df</c>\n",
            i, (unsigned long long)in.frame, in.player2 ? 2 : 1, inputKind(in),
            r.early, r.earlyCapped ? "+" : "", r.late, r.lateCapped ? "+" : "", r.total());
        out += buf;
    }
    if (order.size() > showTightest) out += "\n*(full list in the exported CSV)*\n";
    out += "\n*A `+` means the search stopped at a neighbouring input or the max-window setting, not at a death.*\n";
    return out;
}

} // namespace fwc
