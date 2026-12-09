#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using Time = std::int64_t;
using Span = std::pair<Time, Time>;
struct Worker { Time tier; std::vector<Span> blocked; Time free = 0; };
struct Pass {
    Time tier, release, duration, deadline;
    std::vector<std::string> deps;
    std::string worker;
    Time start = 0, end = 0;
    std::string status, reason;
};
[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

std::vector<std::string> split(const std::string& s, char delimiter) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (true) {
        const auto at = s.find(delimiter, start);
        out.push_back(s.substr(start, at == std::string::npos ? at : at - start));
        if (at == std::string::npos) return out;
        start = at + 1;
    }
}
bool valid_id(const std::string& s) {
    return !s.empty() && s != "-" && s.size() <= 64 &&
        std::all_of(s.begin(), s.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_';
        });
}
Time number(const std::string& s) {
    if (s.empty() || s.size() > 10) fail("invalid time or tier");
    Time value = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') fail("invalid time or tier");
        value = value * 10 + (c - '0');
    }
    if (value > 1000000000) fail("time or tier exceeds 1000000000");
    return value;
}
Time fit(const Worker& w, Time start, const Time duration) {
    start = std::max(start, w.free);
    // Disjoint blocks have been normalized, so find the first with end > start.
    auto it = std::upper_bound(w.blocked.begin(), w.blocked.end(), start,
        [](Time t, const Span& b) { return t < b.second; });
    for (; it != w.blocked.end(); ++it) {
        if (start + duration <= it->first) break;
        start = std::max(start, it->second);
    }
    return start;
}

int run(const std::string& path, bool strict) {
    std::ifstream input(path);
    if (!input) fail("cannot open input");
    std::map<std::string, Worker> workers;
    std::map<std::string, Pass> passes;
    std::vector<std::tuple<std::string, Time, Time>> blocks;
    std::string line;
    std::size_t record = 0;
    while (std::getline(input, line)) {
        if (++record > 15000 || line.size() > 8192) fail("input limit exceeded");
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        const auto f = split(line, '\t');
        try {
            if (f.size() < 2 || !valid_id(f[1])) fail("invalid record ID");
            if (f[0] == "worker" && f.size() == 3) {
                if (!workers.emplace(f[1], Worker{number(f[2]), {}, 0}).second)
                    fail("duplicate worker");
            } else if (f[0] == "block" && f.size() == 4) {
                const auto start = number(f[2]), end = number(f[3]);
                if (end <= start) fail("invalid block");
                blocks.emplace_back(f[1], start, end);
            } else if (f[0] == "pass" && f.size() == 7) {
                Pass p{number(f[2]), number(f[3]), number(f[4]), number(f[5]),
                    {}, {}, 0, 0, {}, {}};
                if (p.duration == 0) fail("zero duration");
                if (f[6] != "-") {
                    p.deps = split(f[6], ',');
                    if (p.deps.size() > 32) fail("too many prerequisites");
                    std::sort(p.deps.begin(), p.deps.end());
                    if (std::adjacent_find(p.deps.begin(), p.deps.end()) != p.deps.end())
                        fail("duplicate prerequisite");
                    for (const auto& id : p.deps)
                        if (!valid_id(id)) fail("invalid prerequisite ID");
                }
                if (!passes.emplace(f[1], std::move(p)).second) fail("duplicate pass");
            } else fail("invalid record type or field count");
            if (workers.size() > 32 || passes.size() > 1000 || blocks.size() > 3000)
                fail("record type limit exceeded");
        } catch (const std::exception& e) {
            fail("line " + std::to_string(record) + ": " + e.what());
        }
    }
    if (input.bad()) fail("read failure");
    if (workers.empty() || passes.empty()) fail("expected at least one worker and one pass");
    for (const auto& [id, start, end] : blocks) {
        auto w = workers.find(id);
        if (w == workers.end()) fail("unknown blocked worker: " + id);
        w->second.blocked.emplace_back(start, end);
    }
    for (auto& [id, w] : workers) {
        std::sort(w.blocked.begin(), w.blocked.end());
        std::vector<Span> merged;
        for (const auto& b : w.blocked) {
            if (!merged.empty() && b.first <= merged.back().second) {
                merged.back().second = std::max(b.second, merged.back().second);
            } else merged.push_back(b);
        }
        w.blocked.swap(merged);
    }
    // Validate the entire graph before emitting a report. Nodes may appear in any order.
    std::map<std::string, std::vector<std::string>> children;
    std::map<std::string, std::size_t> unresolved;
    std::set<std::string> ready;
    for (const auto& [id, p] : passes) {
        unresolved[id] = p.deps.size();
        if (p.deps.empty()) ready.insert(id);
        for (const auto& d : p.deps) {
            if (!passes.count(d)) fail("unknown prerequisite " + d + " for " + id);
            children[d].push_back(id);
        }
    }
    {
        auto degree = unresolved;
        auto pending = ready;
        std::size_t seen = 0;
        while (!pending.empty()) {
            const auto node = *pending.begin();
            pending.erase(pending.begin());
            ++seen;
            for (const auto& c : children[node])
                if (--degree.at(c) == 0) pending.insert(c);
        }
        if (seen != passes.size()) fail("prerequisite cycle");
    }

    std::vector<std::string> sequence;
    // First feasible start, then most urgent deadline, smallest duration,
    // pass ID, lowest sufficient hardware tier, and worker ID.
    using Candidate = std::tuple<Time, Time, Time, std::string, Time, std::string>;
    while (!ready.empty()) {
        Candidate best;
        bool found = false;
        std::string blocked_pass, blocked_reason;
        for (const auto& id : ready) {
            const auto& p = passes.at(id);
            auto at = p.release;
            std::string missing;
            for (const auto& d : p.deps) {
                const auto& first = passes.at(d);
                if (first.status == "unscheduled") { missing = d; break; }
                at = std::max(at, first.end);
            }
            bool capable = false;
            if (missing.empty()) {
                for (const auto& [name, w] : workers) {
                    if (w.tier < p.tier) continue;
                    capable = true;
                    Candidate next{fit(w, at, p.duration), p.deadline, p.duration, id, w.tier, name};
                    if (!found || next < best) { best = std::move(next); found = true; }
                }
            }
            if (!capable) {
                blocked_pass = id;
                blocked_reason = missing.empty() ? "no-worker-tier" : "prerequisite:" + missing;
                break;
            }
        }
        const auto pick = blocked_pass.empty() ? std::get<3>(best) : blocked_pass;
        if (blocked_pass.empty() && !found) fail("internal scheduling error");
        auto& p = passes.at(pick);
        if (!blocked_pass.empty()) {
            p.status = "unscheduled";
            p.reason = blocked_reason;
        } else {
            p.start = std::get<0>(best);
            p.end = p.start + p.duration;
            p.worker = std::get<5>(best);
            workers.at(p.worker).free = p.end;
            p.status = p.end > p.deadline ? "late" : "on-time";
            if (p.start > p.release) {
                for (const auto& d : p.deps)
                    if (passes.at(d).end == p.start) { p.reason = "prerequisite:" + d; break; }
                if (p.reason.empty()) p.reason = "worker-availability";
            } else p.reason = "release";
        }
        sequence.push_back(pick);
        ready.erase(pick);
        for (const auto& c : children[pick])
            if (--unresolved.at(c) == 0) ready.insert(c);
    }
    bool findings = false;
    std::cout << "pass\tworker\tstart\tfinish\tdeadline\tlate_by\tstatus\tstart_constraint\n";
    for (const auto& id : sequence) {
        const auto& p = passes.at(id);
        findings = findings || p.status != "on-time";
        std::cout << id << '\t';
        if (p.status == "unscheduled")
            std::cout << "-\t-\t-\t" << p.deadline << "\t-\t";
        else std::cout << p.worker << '\t' << p.start << '\t' << p.end << '\t'
                       << p.deadline << '\t' << std::max<Time>(0, p.end - p.deadline) << '\t';
        std::cout << p.status << '\t' << p.reason << '\n';
    }
    return strict && findings ? 1 : 0;
}

int main(int argc, char** argv) {
    try {
        if (argc < 2 || argc > 3 || (argc == 3 && std::string(argv[2]) != "--strict"))
            fail("usage: render-queue-deadline plan.tsv [--strict]");
        return run(argv[1], argc == 3);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 2;
    }
}
