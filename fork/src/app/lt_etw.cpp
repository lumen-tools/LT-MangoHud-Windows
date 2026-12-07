#include "lt_etw.h"
#include <evntrace.h>
#include <evntcons.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <unordered_map>

// Microsoft-Windows-DXGI      {CA11C036-0102-4A2D-A6AD-F03CFED5D3C9}  Present_Start = 42
// Microsoft-Windows-D3D9      {783ACA0A-790E-4D7F-8451-AA850511C6B9}  Present_Start = 1
// Microsoft-Windows-DxgKrnl   {802EC45A-1E99-4B83-9920-87C98277BA9D}  Present_Info  = 184
static const GUID kDXGI    = { 0xCA11C036, 0x0102, 0x4A2D, { 0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9 } };
static const GUID kD3D9    = { 0x783ACA0A, 0x790E, 0x4D7F, { 0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9 } };
static const GUID kDxgKrnl = { 0x802EC45A, 0x1E99, 0x4B83, { 0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D } };

static const wchar_t* kSession = L"LTMangoHudWindowsTrace";

namespace {
enum source { SRC_RUNTIME = 0, SRC_KERNEL = 1 };

struct proc_t {
    int64_t   last_qpc[2] = { 0, 0 };
    ULONGLONG last_tick[2] = { 0, 0 };
    std::deque<ULONGLONG> ticks;         // present times (ms) of the last second
    std::deque<uint64_t>  frametimes;    // ns, waiting to be drained
};

std::mutex g_mtx;
std::unordered_map<DWORD, proc_t> g_procs;
TRACEHANDLE g_session = 0;
TRACEHANDLE g_trace = INVALID_PROCESSTRACE_HANDLE;
std::thread g_thread;
std::thread g_flush_thread;
std::atomic<bool> g_running{false};
LARGE_INTEGER g_freq;
} // namespace

static void WINAPI on_event(PEVENT_RECORD ev)
{
    const EVENT_HEADER& h = ev->EventHeader;
    int src;
    if (IsEqualGUID(h.ProviderId, kDXGI) && h.EventDescriptor.Id == 42) src = SRC_RUNTIME;
    else if (IsEqualGUID(h.ProviderId, kD3D9) && h.EventDescriptor.Id == 1) src = SRC_RUNTIME;
    else if (IsEqualGUID(h.ProviderId, kDxgKrnl) && h.EventDescriptor.Id == 184) src = SRC_KERNEL;
    else return;

    DWORD pid = h.ProcessId;
    int64_t qpc = h.TimeStamp.QuadPart;
    ULONGLONG now = GetTickCount64();

    std::lock_guard<std::mutex> lk(g_mtx);
    proc_t& p = g_procs[pid];
    p.last_tick[src] = now;
    // A DXGI/D3D9 app also produces kernel events: count each frame once by
    // preferring the runtime event when it is present.
    if (src == SRC_KERNEL && now - p.last_tick[SRC_RUNTIME] < 2000) {
        p.last_qpc[src] = qpc;
        return;
    }
    if (p.last_qpc[src] && qpc > p.last_qpc[src]) {
        uint64_t ft = (uint64_t)((double)(qpc - p.last_qpc[src]) * 1e9 / (double)g_freq.QuadPart);
        if (ft < 5000000000ull) {
            p.frametimes.push_back(ft);
            if (p.frametimes.size() > 2000) p.frametimes.pop_front();
        }
    }
    p.last_qpc[src] = qpc;
    p.ticks.push_back(now);
    while (!p.ticks.empty() && now - p.ticks.front() > 1000) p.ticks.pop_front();
}

static void trace_thread()
{
    lt_reserve_crash_stack();
    EVENT_TRACE_LOGFILEW lf = {};
    lf.LoggerName = (LPWSTR)kSession;
    lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    lf.EventRecordCallback = on_event;
    g_trace = OpenTraceW(&lf);
    if (g_trace == INVALID_PROCESSTRACE_HANDLE) return;
    ProcessTrace(&g_trace, 1, nullptr, nullptr);
    CloseTrace(g_trace);
    g_trace = INVALID_PROCESSTRACE_HANDLE;
}

static EVENT_TRACE_PROPERTIES* make_props(std::vector<char>& buf)
{
    buf.assign(sizeof(EVENT_TRACE_PROPERTIES) + 512, 0);
    auto* p = (EVENT_TRACE_PROPERTIES*)buf.data();
    p->Wnode.BufferSize = (ULONG)buf.size();
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1; // QPC timestamps
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    // The flush thread delivers events quickly, so buffers can be larger.
    // Small buffers (4 KB x 8) overflowed while Lossless Scaling was
    // scaling a game: many more GPU events, events got lost and the overlay
    // froze for seconds.
    p->BufferSize = 64;      // KB
    p->MinimumBuffers = 16;
    p->MaximumBuffers = 128;
    p->FlushTimer = 1;       // seconds (the minimum); we flush more often ourselves
    return p;
}

// Only the one event we use from each provider: everything else would only
// fill the buffers. Falls back to no filter where Windows refuses it.
struct event_id_filter {
    BOOLEAN FilterIn;
    UCHAR   Reserved;
    USHORT  Count;
    USHORT  Events[1];
};

static ULONG enable_provider(const GUID* guid, ULONGLONG keywords, USHORT event_id)
{
    event_id_filter f = {};
    f.FilterIn = TRUE;
    f.Count = 1;
    f.Events[0] = event_id;
    EVENT_FILTER_DESCRIPTOR d = {};
    d.Ptr = (ULONGLONG)(ULONG_PTR)&f;
    d.Size = sizeof(f);
    d.Type = 0x80000200;   // EVENT_FILTER_TYPE_EVENT_ID
    ENABLE_TRACE_PARAMETERS tp = {};
    tp.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
    tp.EnableFilterDesc = &d;
    tp.FilterDescCount = 1;
    ULONG r = EnableTraceEx2(g_session, guid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                             TRACE_LEVEL_INFORMATION, keywords, 0, 0, &tp);
    if (r != ERROR_SUCCESS)
        r = EnableTraceEx2(g_session, guid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                           TRACE_LEVEL_INFORMATION, keywords, 0, 0, nullptr);
    return r;
}

namespace lt_etw {

unsigned long events_lost()
{
    if (!g_running) return 0;
    std::vector<char> buf;
    EVENT_TRACE_PROPERTIES* p = make_props(buf);
    if (ControlTraceW(g_session, nullptr, p, EVENT_TRACE_CONTROL_QUERY) != ERROR_SUCCESS) return 0;
    return p->EventsLost + p->RealTimeBuffersLost;
}

start_result start()
{
    if (g_running) return start_result::ok;
    QueryPerformanceFrequency(&g_freq);
    std::vector<char> buf;
    ControlTraceW(0, kSession, make_props(buf), EVENT_TRACE_CONTROL_STOP); // stale session
    ULONG st = StartTraceW(&g_session, kSession, make_props(buf));
    if (st == ERROR_ACCESS_DENIED) return start_result::access_denied;
    if (st != ERROR_SUCCESS) return start_result::failed;

    ULONG a = enable_provider(&kDxgKrnl, 0x8000001 /* Base | Present */, 184);
    ULONG b = enable_provider(&kDXGI, 0, 42);
    ULONG c = enable_provider(&kD3D9, 0, 1);
    if (a != ERROR_SUCCESS && b != ERROR_SUCCESS && c != ERROR_SUCCESS) {
        ControlTraceW(g_session, nullptr, make_props(buf), EVENT_TRACE_CONTROL_STOP);
        g_session = 0;
        return (a == ERROR_ACCESS_DENIED) ? start_result::access_denied : start_result::failed;
    }
    g_running = true;
    g_thread = std::thread(trace_thread);
    // ETW delivers real-time events in batches (about once per second), which
    // makes the frame-time graph jump. Flush every few ms for a smooth graph.
    g_flush_thread = std::thread([] {
        lt_reserve_crash_stack();
        std::vector<char> b;
        while (g_running) {
            ControlTraceW(g_session, nullptr, make_props(b), EVENT_TRACE_CONTROL_FLUSH);
            Sleep(8);
        }
    });
    return start_result::ok;
}

void stop()
{
    if (!g_running) return;
    g_running = false;
    if (g_flush_thread.joinable()) g_flush_thread.join();
    std::vector<char> buf;
    ControlTraceW(g_session, nullptr, make_props(buf), EVENT_TRACE_CONTROL_STOP);
    if (g_thread.joinable()) g_thread.join();
    g_session = 0;
}

int presents_last_second(DWORD pid)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_procs.find(pid);
    if (it == g_procs.end()) return 0;
    ULONGLONG now = GetTickCount64();
    auto& t = it->second.ticks;
    while (!t.empty() && now - t.front() > 1000) t.pop_front();
    return (int)t.size();
}

std::vector<uint64_t> drain(DWORD pid)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    std::vector<uint64_t> out;
    ULONGLONG now = GetTickCount64();
    for (auto it = g_procs.begin(); it != g_procs.end(); ) {
        proc_t& p = it->second;
        if (it->first == pid) {
            out.assign(p.frametimes.begin(), p.frametimes.end());
            p.frametimes.clear();
        } else {
            while (p.frametimes.size() > 8) p.frametimes.pop_front();
        }
        // forget processes that stopped presenting a while ago
        if (now - p.last_tick[0] > 30000 && now - p.last_tick[1] > 30000 && it->first != pid)
            it = g_procs.erase(it);
        else
            ++it;
    }
    return out;
}

} // namespace lt_etw
