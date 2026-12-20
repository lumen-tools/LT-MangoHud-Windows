// System-wide frame tracking via ETW (no injection into games), built on
// PresentMon's PresentData library (app/presentmon, MIT).
//
// Like MangoHud on SteamOS, the frame rate counts the frames that reach the
// screen: gamescope reports the frames it shows, PresentMon works out from
// Windows' display events when each frame was shown. Where Windows does not
// tell (no display information for a program), the presents are counted
// instead, as before.
#include "lt_etw.h"
#include <evntrace.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

#include "presentmon/PresentData/PresentMonTraceConsumer.hpp"
#include "presentmon/PresentData/PresentMonTraceSession.hpp"

static const wchar_t* kSession = L"LTMangoHudWindowsTrace";

namespace {
struct chain_t {
    uint64_t last_screen = 0;           // QPC of the last frame shown on screen
    uint64_t last_present = 0;          // QPC of the last present
    std::deque<uint64_t> shown;         // ns between frames shown, waiting to be drained
    std::deque<uint64_t> presented;     // ns between presents, waiting to be drained
    std::deque<ULONGLONG> shown_ticks;  // when frames were shown (ms) during the last second
    std::deque<ULONGLONG> present_ticks;
    ULONGLONG last_tick = 0;
};

struct proc_t {
    std::unordered_map<uint64_t, chain_t> chains;   // by swap chain
    std::deque<ULONGLONG> ticks;                    // presents (ms) during the last second
    ULONGLONG last_tick = 0;
};

std::mutex g_mtx;
std::unordered_map<DWORD, proc_t> g_procs;
std::unique_ptr<PMTraceConsumer> g_consumer;
std::unique_ptr<PMTraceSession> g_pm;
std::thread g_thread;
std::thread g_pump_thread;
std::atomic<bool> g_running{false};
double g_ns_per_tick = 0;

void trim(std::deque<ULONGLONG>& d, ULONGLONG now)
{
    while (!d.empty() && now - d.front() > 1000) d.pop_front();
}

void push(std::deque<uint64_t>& d, uint64_t ft)
{
    d.push_back(ft);
    if (d.size() > 2000) d.pop_front();
}

uint64_t to_ns(uint64_t from, uint64_t to)
{
    return (uint64_t)((double)(to - from) * g_ns_per_tick);
}

// One completed present from PresentData: record its frame times.
void add_present(const PresentEvent& p, ULONGLONG now)
{
    if (p.IsLost || p.PresentStartTime == 0) return;
    proc_t& pr = g_procs[p.ProcessId];
    pr.last_tick = now;
    pr.ticks.push_back(now);
    trim(pr.ticks, now);

    chain_t& c = pr.chains[p.SwapChainAddress];
    c.last_tick = now;
    if (p.PresentStartTime > c.last_present) {
        if (c.last_present) {
            uint64_t ft = to_ns(c.last_present, p.PresentStartTime);
            if (ft < 5000000000ull) push(c.presented, ft);
        }
        c.last_present = p.PresentStartTime;
        c.present_ticks.push_back(now);
    }
    trim(c.present_ticks, now);

    // Every time the frame was shown (more than once with frame generation
    // in the driver): the time since the previous frame on screen, as
    // PresentMon's MsBetweenDisplayChange.
    if (p.FinalState == PresentResult::Presented) {
        for (const auto& d : p.Displayed) {
            uint64_t t = d.second;
            if (t <= c.last_screen) continue;
            if (c.last_screen) {
                uint64_t ft = to_ns(c.last_screen, t);
                if (ft < 5000000000ull) push(c.shown, ft);
            }
            c.last_screen = t;
            c.shown_ticks.push_back(now);
        }
    }
    trim(c.shown_ticks, now);
}

void pump()
{
    std::vector<std::shared_ptr<PresentEvent>> presents;
    std::vector<ProcessEvent> processes;
    g_consumer->DequeuePresentEvents(presents);
    g_consumer->DequeueProcessEvents(processes);   // not used; keeps the queue empty
    if (presents.empty()) return;
    ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lk(g_mtx);
    for (const auto& p : presents)
        if (p) add_present(*p, now);
}
} // namespace

namespace lt_etw {

unsigned long events_lost()
{
    if (!g_running || !g_pm) return 0;
    EtwStatus st = {};
    if (!g_pm->QueryEtwStatus(&st)) return 0;
    return st.mEtwEventsLost + st.mEtwBuffersLost;
}

start_result start()
{
    if (g_running) return start_result::ok;
    StopNamedTraceSession(kSession);   // stale session of an earlier run

    g_consumer = std::make_unique<PMTraceConsumer>();
    g_consumer->mTrackDisplay = true;
    g_pm = std::make_unique<PMTraceSession>();
    g_pm->mPMConsumer = g_consumer.get();
    ULONG st = g_pm->Start(nullptr, kSession);
    if (st == ERROR_ALREADY_EXISTS) {
        StopNamedTraceSession(kSession);
        st = g_pm->Start(nullptr, kSession);
    }
    if (st != ERROR_SUCCESS) {
        g_pm.reset();
        g_consumer.reset();
        return st == ERROR_ACCESS_DENIED ? start_result::access_denied : start_result::failed;
    }
    g_ns_per_tick = 1e9 / (double)g_pm->mTimestampFrequency.QuadPart;
    g_running = true;

    TRACEHANDLE th = g_pm->mTraceHandle;
    g_thread = std::thread([th] {
        lt_reserve_crash_stack();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        TRACEHANDLE h = th;
        ProcessTrace(&h, 1, nullptr, nullptr);
    });

    // ETW delivers real-time events in batches (about once per second), which
    // makes the frame-time graph jump. Flush often and hand the finished
    // presents over right away - but not too often: every flush hands over one
    // buffer per CPU core, and with thousands of them per second Windows runs
    // out of buffers and drops events ("ETW: events lost", wrong frame rates).
    g_pump_thread = std::thread([] {
        lt_reserve_crash_stack();
        while (g_running) {
            TRACEHANDLE s = g_pm->mSessionHandle;
            if (s) {
                std::vector<char> buf(sizeof(EVENT_TRACE_PROPERTIES) + 1024, 0);
                auto* p = (EVENT_TRACE_PROPERTIES*)buf.data();
                p->Wnode.BufferSize = (ULONG)buf.size();
                p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
                ControlTraceW(s, nullptr, p, EVENT_TRACE_CONTROL_FLUSH);
            }
            pump();
            Sleep(20);
        }
    });
    return start_result::ok;
}

void stop()
{
    if (!g_running) return;
    g_running = false;
    if (g_pump_thread.joinable()) g_pump_thread.join();
    g_pm->Stop();
    if (g_thread.joinable()) g_thread.join();
    g_pm.reset();
    g_consumer.reset();
}

int presents_last_second(DWORD pid)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_procs.find(pid);
    if (it == g_procs.end()) return 0;
    trim(it->second.ticks, GetTickCount64());
    return (int)it->second.ticks.size();
}

std::vector<uint64_t> drain(DWORD pid, bool* shown)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    std::vector<uint64_t> out;
    if (shown) *shown = false;
    ULONGLONG now = GetTickCount64();
    for (auto it = g_procs.begin(); it != g_procs.end(); ) {
        proc_t& p = it->second;
        if (it->first == pid) {
            // A program can have several swap chains (launcher, video, game):
            // use the one that shows the most frames, as gamescope shows one
            // window. Without display information: the one presenting most.
            chain_t* best = nullptr;
            size_t best_n = 0;
            bool best_shown = false;
            for (auto& kv : p.chains) {
                chain_t& c = kv.second;
                trim(c.shown_ticks, now);
                trim(c.present_ticks, now);
                if (c.shown_ticks.size() > best_n || (!best_shown && !c.shown_ticks.empty())) {
                    best = &c; best_n = c.shown_ticks.size(); best_shown = true;
                } else if (!best_shown && c.present_ticks.size() > best_n) {
                    best = &c; best_n = c.present_ticks.size();
                }
            }
            if (best) {
                std::deque<uint64_t>& src = best_shown ? best->shown : best->presented;
                out.assign(src.begin(), src.end());
                if (shown) *shown = best_shown;
            }
            for (auto& kv : p.chains) {
                kv.second.shown.clear();
                kv.second.presented.clear();
            }
        } else {
            for (auto& kv : p.chains) {
                while (kv.second.shown.size() > 8) kv.second.shown.pop_front();
                while (kv.second.presented.size() > 8) kv.second.presented.pop_front();
            }
        }
        // forget swap chains and processes that stopped presenting a while ago
        for (auto c = p.chains.begin(); c != p.chains.end(); )
            c = (now - c->second.last_tick > 30000) ? p.chains.erase(c) : std::next(c);
        if (now - p.last_tick > 30000 && it->first != pid)
            it = g_procs.erase(it);
        else
            ++it;
    }
    return out;
}

} // namespace lt_etw
