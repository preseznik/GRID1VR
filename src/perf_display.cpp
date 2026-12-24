#include "perf_display.h"
#include "common.h"
#include "letters.h"
#include <cwchar>
#include <algorithm>
#include <iterator>
#include <pdh.h>
#include <pdhmsg.h>
#include <tlhelp32.h>
#include <string>
#include <atomic>
#include <vector>

namespace grid1vr::perf {
namespace {
ULONG_PTR gdiplusToken{};
bool gdiplusReady{};

std::atomic<ULONGLONG> shownTick{0};
std::atomic<double> gpuPercent{-1}, gpuMs{-1};
std::atomic<double> gpuParts[kParts]{-1, -1, -1, -1};
std::atomic<double> cpuPercent{-1}, cpuThreadPercent{-1}; // the game's CPU: all cores' share, its busiest thread's of one core
std::atomic<bool> always{false}; // the VR session's performance summary keeps the GPU load sampled
bool Shown() noexcept { return GetTickCount64() - shownTick.load() < 2000; }

// The GPU's load: Windows' "GPU Engine" counters of the 3D engines (one instance per process and
// engine), summed per adapter; the busiest adapter's sum, at most 100 %.
ULONGLONG FileTimeValue(const FILETIME& t) { return (ULONGLONG(t.dwHighDateTime) << 32) | t.dwLowDateTime; }

// The game's CPU load over the last second: the process's time over all cores, and its busiest
// thread's share of one core (a game held back by its render thread shows that near 100 %).
void SampleCpu() {
    static ULONGLONG lastWall = 0, lastProcess = 0;
    static std::vector<std::pair<DWORD, ULONGLONG>> lastThreads;
    static const DWORD cores = [] { SYSTEM_INFO info{}; GetSystemInfo(&info); return info.dwNumberOfProcessors ? info.dwNumberOfProcessors : 1; }();
    FILETIME created, exited, kernel, user, now;
    GetSystemTimeAsFileTime(&now);
    const ULONGLONG wall = FileTimeValue(now);
    if(!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return;
    const ULONGLONG process = FileTimeValue(kernel) + FileTimeValue(user);
    std::vector<std::pair<DWORD, ULONGLONG>> threads;
    if(HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{sizeof entry};
        for(BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
            if(entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
            if(HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID)) {
                if(GetThreadTimes(thread, &created, &exited, &kernel, &user))
                    threads.emplace_back(entry.th32ThreadID, FileTimeValue(kernel) + FileTimeValue(user));
                CloseHandle(thread);
            }
            entry.dwSize = sizeof entry;
        }
        CloseHandle(snapshot);
    }
    if(lastWall && wall > lastWall) {
        const double span = double(wall - lastWall);
        cpuPercent = (std::min)(100.0, double(process - lastProcess) * 100.0 / (span * cores));
        double busiest = 0;
        for(const auto& [id, time] : threads)
            for(const auto& [lastId, lastTime] : lastThreads)
                if(id == lastId && time >= lastTime) busiest = (std::max)(busiest, double(time - lastTime) * 100.0 / span);
        cpuThreadPercent = (std::min)(100.0, busiest);
    }
    lastWall = wall;
    lastProcess = process;
    lastThreads = std::move(threads);
}

DWORD WINAPI GpuWatch(void*) {
    PDH_HQUERY query{};
    PDH_HCOUNTER counter{};
    bool gpu = true;
    if(const PDH_STATUS status = PdhOpenQueryW(nullptr, 0, &query); status != ERROR_SUCCESS) {
        Log("frame rate display: no GPU load (PDH query %08lx)", static_cast<unsigned long>(status));
        gpu = false;
    } else if(const PDH_STATUS added = PdhAddEnglishCounterW(query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &counter);
       added != ERROR_SUCCESS) {
        Log("frame rate display: no GPU load (GPU Engine counters %08lx)", static_cast<unsigned long>(added));
        PdhCloseQuery(query);
        gpu = false;
    }
    if(gpu) PdhCollectQueryData(query);
    std::vector<BYTE> buffer;
    for(;;) {
        Sleep(1000);
        if(!Shown() && !always) { gpuPercent = cpuPercent = cpuThreadPercent = -1; continue; }
        SampleCpu();
        if(!gpu || PdhCollectQueryData(query) != ERROR_SUCCESS) continue;
        DWORD size = 0, count = 0;
        if(PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr) != PDH_MORE_DATA) continue;
        buffer.resize(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if(PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) != ERROR_SUCCESS) continue;
        // Instance names: pid_<n>_luid_<hi>_<lo>_phys_<n>_eng_<n>_engtype_3D: sum per adapter (luid).
        std::vector<std::pair<std::wstring, double>> adapters;
        for(DWORD i = 0; i < count; ++i) {
            if(items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && items[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA) continue;
            const std::wstring name = items[i].szName ? items[i].szName : L"";
            const size_t at = name.find(L"luid_"), end = name.find(L"_phys");
            const std::wstring luid = at == std::wstring::npos ? L"" : name.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
            auto known = std::find_if(adapters.begin(), adapters.end(), [&](const auto& a) { return a.first == luid; });
            if(known == adapters.end()) adapters.emplace_back(luid, items[i].FmtValue.doubleValue);
            else known->second += items[i].FmtValue.doubleValue;
        }
        double busiest = 0;
        for(const auto& a : adapters) busiest = (std::max)(busiest, a.second);
        gpuPercent = (std::min)(busiest, 100.0);
        static unsigned samples = 0;
        if(++samples % 30 == 1)
            Log("frame rate display: GPU %.0f %% busy (%zu adapters), %.1f ms a frame; CPU %.0f %% (busiest thread %.0f %%)", gpuPercent.load(),
                adapters.size(), gpuMs.load(), cpuPercent.load(), cpuThreadPercent.load());
    }
}

// Timestamp queries: a frame's start and end, read a few frames later (never waited for).
struct FrameQueries {
    IDirect3DQuery9* disjoint{};
    IDirect3DQuery9* frequency{};
    IDirect3DQuery9* start{};
    IDirect3DQuery9* end{};
    IDirect3DQuery9* parts[kParts - 1]{}; // the starts of the parts after the first
    bool started{}, ended{};
    int part{}; // the one the frame has got to
};
constexpr int kFrames = 4;
FrameQueries frames[kFrames];
int frameIndex = 0;
IDirect3DDevice9* queryDevice{};
bool queriesFailed{};
double gpuMsSum{}, partsSum[kParts]{};
int gpuMsCount{}, partsCount{};
ULONGLONG gpuMsTick{};

void ReleaseQueries() {
    for(auto& f : frames) {
        for(IDirect3DQuery9** q : {&f.disjoint, &f.frequency, &f.start, &f.end, &f.parts[0], &f.parts[1], &f.parts[2]})
            if(*q) { (*q)->Release(); *q = nullptr; }
        f.started = f.ended = false;
    }
}
bool MakeQueries(IDirect3DDevice9* device) {
    if(queryDevice == device) return true;
    ReleaseQueries();
    queryDevice = device;
    for(auto& f : frames) {
        if(FAILED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &f.disjoint)) ||
           FAILED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &f.frequency)) ||
           FAILED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &f.start)) ||
           FAILED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &f.end)) ||
           std::any_of(std::begin(f.parts), std::end(f.parts), [&](IDirect3DQuery9*& q) { return FAILED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q)); })) {
            ReleaseQueries();
            queriesFailed = true;
            return false;
        }
    }
    return true;
}
// The oldest frame's result, when its queries are done.
void Collect(FrameQueries& f) {
    if(!f.ended) return;
    BOOL disjoint = TRUE;
    UINT64 frequency = 0, start = 0, end = 0;
    if(f.disjoint->GetData(&disjoint, sizeof disjoint, 0) != S_OK || f.frequency->GetData(&frequency, sizeof frequency, 0) != S_OK ||
       f.start->GetData(&start, sizeof start, 0) != S_OK || f.end->GetData(&end, sizeof end, 0) != S_OK) {
        f.started = f.ended = false; // not done yet: dropped (the next frames are measured)
        return;
    }
    f.started = f.ended = false;
    if(disjoint || !frequency || !start || end < start) return; // the very first frame's start is not told
    const double ms = 1000.0 * double(end - start) / double(frequency);
    if(ms > 1000) return;
    gpuMsSum += ms;
    ++gpuMsCount;
    UINT64 at[kParts + 1]{start, 0, 0, 0, end};
    bool whole = f.part == After;
    for(int i = 1; i < kParts && whole; ++i) whole = f.parts[i - 1]->GetData(&at[i], sizeof at[i], 0) == S_OK && at[i] >= at[i - 1];
    if(whole && end >= at[After]) {
        for(int i = 0; i < kParts; ++i) partsSum[i] += 1000.0 * double(at[i + 1] - at[i]) / double(frequency);
        ++partsCount;
    }
    if(GetTickCount64() - gpuMsTick >= 500) {
        gpuMs = gpuMsSum / gpuMsCount;
        gpuMsSum = 0;
        gpuMsCount = 0;
        for(int i = 0; i < kParts; ++i) {
            gpuParts[i] = partsCount ? partsSum[i] / partsCount : -1;
            partsSum[i] = 0;
        }
        partsCount = 0;
        gpuMsTick = GetTickCount64();
    }
}
}

std::atomic<bool> watching{false};
void Watch() {
    if(!watching.exchange(true))
        if(HANDLE thread = CreateThread(nullptr, 0, &GpuWatch, nullptr, 0, nullptr)) CloseHandle(thread);
}
void Touch() noexcept {
    shownTick = GetTickCount64();
    Watch();
}
void KeepWatching() noexcept {
    always = true;
    Watch();
}
double GpuPercent() noexcept { return gpuPercent.load(); }
double CpuPercent() noexcept { return cpuPercent.load(); }
double CpuThreadPercent() noexcept { return cpuThreadPercent.load(); }
double GpuMs() noexcept { return Shown() ? gpuMs.load() : -1; }
bool GpuParts(double (&ms)[kParts]) noexcept {
    for(int i = 0; i < kParts; ++i) ms[i] = Shown() ? gpuParts[i].load() : -1;
    return ms[0] >= 0;
}

void OnFrameStart(IDirect3DDevice9* device) noexcept {
    static const bool off = [] { char v[4]{}; return GetEnvironmentVariableA("GRID1VR_GPU_TIMER", v, 4) && v[0] == '0'; }();
    if(off || !Shown() || queriesFailed || !MakeQueries(device)) return;
    frameIndex = (frameIndex + 1) % kFrames;
    FrameQueries& f = frames[frameIndex];
    Collect(f); // the frame measured kFrames frames ago
    f.disjoint->Issue(D3DISSUE_BEGIN);
    f.start->Issue(D3DISSUE_END);
    f.started = true;
    f.part = Shared;
}
void Begin(Part part) noexcept {
    FrameQueries& f = frames[frameIndex];
    if(!f.started || f.ended || part != f.part + 1) return;
    f.parts[part - 1]->Issue(D3DISSUE_END);
    f.part = part;
}
void OnFrameEnd(IDirect3DDevice9* device) noexcept {
    if(device != queryDevice) return;
    FrameQueries& f = frames[frameIndex];
    if(!f.started || f.ended) return;
    f.end->Issue(D3DISSUE_END);
    f.frequency->Issue(D3DISSUE_END);
    f.disjoint->Issue(D3DISSUE_END);
    f.ended = true;
}

bool Paint(BYTE* pixels, const Stats& stats) noexcept {
    using namespace Gdiplus;
    if(!gdiplusReady) {
        GdiplusStartupInput startup;
        if(GdiplusStartup(&gdiplusToken, &startup, nullptr) != Ok) return false;
        gdiplusReady = true;
    }
    Bitmap bitmap(INT(kWidth), INT(kHeight), INT(kWidth * 4), PixelFormat32bppPARGB, pixels);
    if(bitmap.GetLastStatus() != Ok) return false;
    Graphics g(&bitmap);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.Clear(Color(200, 16, 18, 22));
    const Color white(255, 236, 240, 246), grey(255, 160, 166, 176);
    const auto row = [&](const wchar_t* text, float base, const Color& color) {
        const float width = letters::Width(text, 28, letters::Face::Body);
        letters::Draw(g, text, 27, base, 28 * (std::min)(1.0f, 460 / width), letters::Face::Body, color);
    };
    wchar_t line[96];
    const double fps = stats.frameMs > 0 ? 1000.0 / stats.frameMs : 0;
    swprintf_s(line, L"%.0f fps", fps);
    letters::Draw(g, line, 27, 68, 56, letters::Face::Bold, Color(255, 240, 150, 40));
    swprintf_s(line, L"%.1f ms a frame, worst %.1f ms", stats.frameMs, stats.worstMs);
    row(line, 110, white);
    if(stats.cockpit)
        swprintf_s(line, L"game + mod %.1f ms, both eyes %.1f ms", stats.workMs, stats.eyePassMs);
    else
        swprintf_s(line, L"game + mod %.1f ms (flat screen)", stats.workMs);
    row(line, 150, grey);
    if(stats.gpuPercent >= 0 && stats.gpuMs >= 0)
        swprintf_s(line, L"GPU %.0f %% busy, %.1f ms a frame", stats.gpuPercent, stats.gpuMs);
    else if(stats.gpuPercent >= 0)
        swprintf_s(line, L"GPU %.0f %% busy", stats.gpuPercent);
    else if(stats.gpuMs >= 0)
        swprintf_s(line, L"GPU %.1f ms a frame", stats.gpuMs);
    else
        swprintf_s(line, L"GPU: measuring");
    row(line, 190, white);
    if(stats.cpuPercent >= 0)
        swprintf_s(line, L"CPU %.0f %%, busiest thread %.0f %%", stats.cpuPercent, stats.cpuThreadPercent);
    else
        swprintf_s(line, L"CPU: measuring");
    row(line, 230, grey);
    return g.GetLastStatus() == Ok;
}

} // namespace grid1vr::perf
