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
#include <tlhelp32.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <cstdarg>
#include <cstdio>

#include "presentmon/PresentData/PresentMonTraceConsumer.hpp"
#include "presentmon/PresentData/PresentMonTraceSession.hpp"

extern void (*lt_log_hook)(const char*);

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
    std::deque<ULONGLONG> ticks_3d;                 // those not painted by the CPU
    ULONGLONG last_tick = 0;
};

std::mutex g_mtx;
std::unordered_map<DWORD, proc_t> g_procs;

// One trace session with its threads. The threads hold it too: one that hangs can be left behind while a new session
// takes over (see watch()).
struct trace_t {
    PMTraceConsumer consumer;
    PMTraceSession pm;
    std::atomic<bool> run{true};
    std::atomic<bool> pump_done{false}, trace_done{false};
    std::atomic<DWORD> trace_tid{0};
    std::atomic<ULONGLONG> last_present{0};   // when the last present came through (ms)
};
std::shared_ptr<trace_t> g_trace;             // under g_ctl
std::mutex g_ctl;                             // start, stop and restart
std::thread g_watch_thread;
std::atomic<bool> g_running{false};
std::atomic<ULONGLONG> g_trouble_until{0};
std::atomic<unsigned long> g_lost_before{0};  // events lost by earlier sessions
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
    // Direct3D says so itself; OpenGL and Vulkan come as "other", and so does what the CPU has painted (GDI).
    if (p.Runtime != Runtime::Other || p.PresentMode != PresentMode::Composed_Copy_CPU_GDI) pr.ticks_3d.push_back(now);
    trim(pr.ticks_3d, now);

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

void pump(trace_t& t)
{
    std::vector<std::shared_ptr<PresentEvent>> presents;
    std::vector<ProcessEvent> processes;
    t.consumer.DequeuePresentEvents(presents);
    t.consumer.DequeueProcessEvents(processes);   // not used; keeps the queue empty
    if (presents.empty()) return;
    ULONGLONG now = GetTickCount64();
    t.last_present = now;
    std::lock_guard<std::mutex> lk(g_mtx);
    for (const auto& p : presents)
        if (p) add_present(*p, now);
}

void say(const char* fmt, ...)
{
    if (!lt_log_hook) return;
    char b[256];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    lt_log_hook(b);
}

bool hwinfo_runs()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true;   // unknown: leave its session alone
    bool found = false;
    PROCESSENTRY32W pe = { sizeof(pe) };
    if (Process32FirstW(snap, &pe))
        do found = _wcsnicmp(pe.szExeFile, L"hwinfo", 6) == 0;
        while (!found && Process32NextW(snap, &pe));
    CloseHandle(snap);
    return found;
}

// HWiNFO counts frames too (PresentMon), in an ETW session of its own. If HWiNFO is killed, that session stays in
// Windows with nobody reading it. It fills its backing file in less than a minute, and from then on our session loses
// its events as well. Such a session is ended here, only while no HWiNFO runs.
// With `list`, the sessions that lose events go into the log.
void end_orphans(bool list)
{
    struct props_t { EVENT_TRACE_PROPERTIES p; wchar_t name[1024]; wchar_t file[1024]; };
    std::vector<props_t> all(64);
    std::vector<EVENT_TRACE_PROPERTIES*> ptr;
    for (auto& a : all) {
        memset(&a, 0, sizeof(a));
        a.p.Wnode.BufferSize = sizeof(a);
        a.p.LoggerNameOffset = offsetof(props_t, name);
        a.p.LogFileNameOffset = offsetof(props_t, file);
        ptr.push_back(&a.p);
    }
    ULONG n = 0;
    ULONG st = QueryAllTracesW(ptr.data(), (ULONG)ptr.size(), &n);
    if (st != ERROR_SUCCESS && st != ERROR_MORE_DATA) return;
    for (ULONG i = 0; i < n && i < all.size(); i++) {
        const wchar_t* name = all[i].name;
        ULONG lost = all[i].p.EventsLost, rt = all[i].p.RealTimeBuffersLost;
        if (list && (lost || rt))
            say("ETW session \"%ls\": %lu events, %lu real-time buffers lost", name, (unsigned long)lost, (unsigned long)rt);
        if (_wcsnicmp(name, L"hwinfo", 6) != 0 || hwinfo_runs()) continue;
        ULONG r = StopNamedTraceSession(name);
        say("ETW: session \"%ls\" was left behind by a killed HWiNFO, ended (%lu)", name, (unsigned long)r);
    }
}

ULONG open_trace(std::shared_ptr<trace_t>& out)
{
    end_orphans(false);
    StopNamedTraceSession(kSession);   // stale session of an earlier run
    std::shared_ptr<trace_t> t;
    ULONG st = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 2; attempt++) {
        t = std::make_shared<trace_t>();
        t->consumer.mTrackDisplay = true;
        t->pm.mPMConsumer = &t->consumer;
        st = t->pm.Start(nullptr, kSession);
        if (st != ERROR_ALREADY_EXISTS) break;
        StopNamedTraceSession(kSession);
    }
    if (st != ERROR_SUCCESS) return st;
    g_ns_per_tick = 1e9 / (double)t->pm.mTimestampFrequency.QuadPart;
    t->last_present = GetTickCount64();

    std::thread([t] {
        lt_reserve_crash_stack();
        t->trace_tid = GetCurrentThreadId();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        TRACEHANDLE h = t->pm.mTraceHandle;
        ProcessTrace(&h, 1, nullptr, nullptr);
        t->trace_done = true;
    }).detach();

    // ETW delivers real-time events in batches (about once per second), which
    // makes the frame-time graph jump. Flush often and hand the finished
    // presents over right away - but not too often: every flush hands over one
    // buffer per CPU core, and with thousands of them per second Windows runs
    // out of buffers and drops events ("ETW: events lost", wrong frame rates).
    std::thread([t] {
        lt_reserve_crash_stack();
        const TRACEHANDLE s = t->pm.mSessionHandle;
        while (t->run) {
            std::vector<char> buf(sizeof(EVENT_TRACE_PROPERTIES) + 1024, 0);
            auto* p = (EVENT_TRACE_PROPERTIES*)buf.data();
            p->Wnode.BufferSize = (ULONG)buf.size();
            p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
            ControlTraceW(s, nullptr, p, EVENT_TRACE_CONTROL_FLUSH);
            pump(*t);
            Sleep(20);
        }
        t->pump_done = true;
    }).detach();
    out = t;
    return ERROR_SUCCESS;
}

bool wait_for(const std::atomic<bool>& done, int ms)
{
    for (; !done && ms > 0; ms -= 10) Sleep(10);
    return done;
}

// Ends a session. Never waits for a thread that hangs: it is left behind (at idle priority, so it takes no time from
// the game) with the objects it uses.
void close_trace(const std::shared_ptr<trace_t>& t)
{
    t->run = false;
    bool pump_ok = wait_for(t->pump_done, 1000);
    t->pm.Stop();
    bool trace_ok = wait_for(t->trace_done, 2000);
    if (!trace_ok)
        if (HANDLE h = OpenThread(THREAD_SET_INFORMATION, FALSE, t->trace_tid)) {
            SetThreadPriority(h, THREAD_PRIORITY_IDLE);
            CloseHandle(h);
        }
    if (!pump_ok || !trace_ok)
        say("ETW: reader thread hangs (%s)", trace_ok ? "pump" : "trace");
}

// Once a second: is the session still read? If its reader hangs or cannot keep up, Windows drops the events from then
// on, no program seems to draw frames any more, and the overlay would stay hidden until LT MangoHud is restarted
// (seen with Red Dead Redemption 2 and Lossless Scaling). Then the session is started again.
void watch()
{
    unsigned long lost_before = 0;
    int losing = 0, unread = 0;
    ULONGLONG not_before = 0, pause = 15000;
    std::shared_ptr<trace_t> seen;
    while (g_running) {
        for (int i = 0; i < 10 && g_running; i++) Sleep(100);
        std::lock_guard<std::mutex> ctl(g_ctl);
        if (!g_running) break;
        ULONGLONG now = GetTickCount64();
        if (!g_trace) {   // the last restart failed
            if (now < not_before) continue;
        } else {
            EtwStatus st = {};
            if (!g_trace->pm.QueryEtwStatus(&st)) continue;
            unsigned long lost = st.mEtwEventsLost + st.mEtwBuffersLost;
            if (g_trace != seen) { seen = g_trace; lost_before = lost; losing = unread = 0; continue; }
            losing = lost - lost_before > 200 ? losing + 1 : 0;
            lost_before = lost;
            // Many full buffers while not one present comes through: the reader does not read.
            bool silent = now - g_trace->last_present > 2000;
            unread = (silent && st.mEtwBuffersInUse > 1000) || g_trace->trace_done ? unread + 1 : 0;
            if (losing || unread) g_trouble_until = now + 4000;
            if ((losing < 3 && unread < 2) || now < not_before) continue;
            say("ETW: %s (%lu events lost, %lu of %lu buffers waiting), starting it again",
                g_trace->trace_done ? "reader ended" : silent ? "nothing is read any more" : "reader cannot keep up",
                lost, (unsigned long)st.mEtwBuffersInUse, (unsigned long)st.mEtwTotalBuffers);
            g_lost_before += lost;
            g_trouble_until = now + 12000;
            end_orphans(true);
            auto old = g_trace;
            g_trace.reset();
            close_trace(old);
            std::lock_guard<std::mutex> lk(g_mtx);
            g_procs.clear();
        }
        ULONG st = open_trace(g_trace);
        say(st == ERROR_SUCCESS ? "ETW: started again" : "ETW: could not be started again (%lu)", (unsigned long)st);
        g_trouble_until = GetTickCount64() + 6000;
        not_before = GetTickCount64() + pause;
        pause = std::min<ULONGLONG>(pause * 2, 300000);   // never again and again in a row
    }
}
} // namespace

namespace lt_etw {

unsigned long events_lost()
{
    std::unique_lock<std::mutex> ctl(g_ctl, std::try_to_lock);
    if (!ctl || !g_running || !g_trace) return g_lost_before;
    EtwStatus st = {};
    if (!g_trace->pm.QueryEtwStatus(&st)) return g_lost_before;
    return g_lost_before + st.mEtwEventsLost + st.mEtwBuffersLost;
}

bool troubled() { return GetTickCount64() < g_trouble_until; }

start_result start()
{
    std::lock_guard<std::mutex> ctl(g_ctl);
    if (g_running) return start_result::ok;
    ULONG st = open_trace(g_trace);
    if (st != ERROR_SUCCESS)
        return st == ERROR_ACCESS_DENIED ? start_result::access_denied : start_result::failed;
    g_running = true;
    g_watch_thread = std::thread([] { lt_reserve_crash_stack(); watch(); });
    return start_result::ok;
}

void stop()
{
    if (!g_running) return;
    g_running = false;
    if (g_watch_thread.joinable()) g_watch_thread.join();
    std::lock_guard<std::mutex> ctl(g_ctl);
    if (g_trace) close_trace(g_trace);
    g_trace.reset();
}

int presents_last_second(DWORD pid)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_procs.find(pid);
    if (it == g_procs.end()) return 0;
    trim(it->second.ticks, GetTickCount64());
    return (int)it->second.ticks.size();
}

int frames_3d_last_second(DWORD pid)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_procs.find(pid);
    if (it == g_procs.end()) return 0;
    trim(it->second.ticks_3d, GetTickCount64());
    return (int)it->second.ticks_3d.size();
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
