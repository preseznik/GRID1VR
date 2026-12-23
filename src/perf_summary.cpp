#include "common.h"
#include "perf_display.h"
#include "vr_screen.h"
#include <algorithm>
#include <cstdio>
#include <vector>

// The VR session's performance summary for the launcher (its last-session report and "Recommend for
// this PC"; DIRT3VR's and GRID2VR's performance-summary.json, schema 1): the frame rate of each
// second while the headset showed the race in stereo, against the headset's own rate, the GPU's load
// in those seconds, how long the render thread waited for the headset, and what most likely limited
// the frame rate. Written into the session's log folder every 10 seconds of driving, so a crash or a
// closed game still leaves it.
namespace grid1vr::perf_summary {
namespace {

struct Second {
    double fps, gpu, blockedMs;
};
std::vector<Second> seconds;
LARGE_INTEGER windowStart{}, frequency{};
unsigned frames = 0, stereo = 0;
double blockedSum = 0, targetFps = 0;
unsigned eyeWidth = 0, eyeHeight = 0;
size_t written = 0;

double Percentile(std::vector<double> values, double share) {
    if(values.empty()) return 0;
    std::sort(values.begin(), values.end());
    return values[size_t(share * double(values.size() - 1) + 0.5)];
}

// gpu: at or over 90 % busy; cpu: the GPU had room (under 75 %); else mixed.
const char* LimitOf(double gpu) { return gpu < 0 ? "unknown" : gpu >= 90 ? "gpu" : gpu < 75 ? "cpu" : "mixed"; }

void Write() {
    std::vector<double> fps, gpu, blocked, dipGpu;
    unsigned dips = 0;
    for(const Second& s : seconds) {
        fps.push_back(s.fps);
        if(s.gpu >= 0) gpu.push_back(s.gpu);
        blocked.push_back(s.blockedMs);
        if(s.fps < targetFps * 0.95) {
            ++dips;
            if(s.gpu >= 0) dipGpu.push_back(s.gpu);
        }
    }
    const double median = Percentile(fps, 0.5), low = Percentile(fps, 0.05);
    const double gpuMedian = gpu.empty() ? -1 : Percentile(gpu, 0.5);
    const char* limit = seconds.size() < 10 ? "insufficient" : median >= targetFps * 0.95 ? "at_target" : LimitOf(gpuMedian);
    const char* dipLimit = dips == 0 ? "none" : dipGpu.empty() ? "unknown" : LimitOf(Percentile(dipGpu, 0.5));
    DISPLAY_DEVICEW adapter{};
    adapter.cb = sizeof adapter;
    char adapterName[128]{};
    // The card VR rendered on; the primary display's only without it (on a laptop that is often
    // the built-in graphics, not the card that drew the game).
    if(*vr::AdapterName())
        WideCharToMultiByte(CP_UTF8, 0, vr::AdapterName(), -1, adapterName, sizeof adapterName - 1, nullptr, nullptr);
    else
    for(DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &adapter, 0); ++i)
        if(adapter.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) {
            WideCharToMultiByte(CP_UTF8, 0, adapter.DeviceString, -1, adapterName, sizeof adapterName - 1, nullptr, nullptr);
            break;
        }
    for(char* c = adapterName; *c; ++c)
        if(*c == '"' || *c == '\\' || static_cast<unsigned char>(*c) < 32) *c = ' ';
    char quality[128]{};
    GetEnvironmentVariableA("GRID1VR_QUALITY_KEY", quality, sizeof quality - 1);
    for(char* c = quality; *c; ++c)
        if(*c == '"' || *c == '\\' || static_cast<unsigned char>(*c) < 32) *c = ' ';

    wchar_t path[MAX_PATH], temporary[MAX_PATH];
    swprintf_s(path, L"%s\\performance-summary.json", GetConfig().logDir);
    swprintf_s(temporary, L"%s\\performance-summary.json.tmp", GetConfig().logDir);
    FILE* file{};
    if(_wfopen_s(&file, temporary, L"wb") || !file) return;
    fprintf(file,
            "{\n  \"schema\": 1,\n  \"targetFps\": %.2f,\n  \"fps\": { \"p50\": %.2f, \"p5\": %.2f, \"windows\": %zu },\n"
            "  \"gpuPercent\": %s,\n  \"blockedMs\": { \"p50\": %.2f },\n  \"limit\": \"%s\",\n"
            "  \"dips\": { \"share\": %.3f, \"limit\": \"%s\" },\n"
            "  \"headset\": { \"width\": %u, \"height\": %u, \"scale\": %u },\n  \"adapter\": { \"name\": \"%s\" },\n  \"quality\": \"%s\"\n}\n",
            targetFps, median, low, seconds.size(), gpuMedian < 0 ? "null" : [&] {
                static char text[48];
                snprintf(text, sizeof text, "{ \"p50\": %.1f }", gpuMedian);
                return text;
            }(),
            Percentile(blocked, 0.5), limit, seconds.empty() ? 0.0 : double(dips) / double(seconds.size()), dipLimit, eyeWidth, eyeHeight,
            GetConfig().eyePercent, adapterName, quality);
    fclose(file);
    if(MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING) && !written)
        Log("performance: summary written after %zu seconds in stereo (%.0f FPS median of %.0f, %s)", seconds.size(), median, targetFps, limit);
    written = seconds.size();
}

} // namespace

// Each XR frame (after xrWaitFrame): the runtime's frame period, whether the last frame was shown in
// stereo, and how long the render thread waited in xrWaitFrame.
void OnXrFrame(long long periodNs, bool stereoFrame, double waitedMs, unsigned width, unsigned height) noexcept {
    if(!frequency.QuadPart) {
        QueryPerformanceFrequency(&frequency);
        perf::KeepWatching();
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if(!windowStart.QuadPart) windowStart = now;
    ++frames;
    stereo += stereoFrame;
    blockedSum += waitedMs;
    const double elapsed = double(now.QuadPart - windowStart.QuadPart) / double(frequency.QuadPart);
    if(elapsed < 1.0) return;
    if(periodNs > 0) targetFps = 1e9 / double(periodNs);
    // A second counts only when the race was in stereo the whole time (menus and loading are not).
    if(stereo == frames && frames > 1 && targetFps > 0) {
        seconds.push_back({double(frames) / elapsed, perf::GpuPercent(), blockedSum / frames});
        eyeWidth = width;
        eyeHeight = height;
        if(seconds.size() >= 10 && seconds.size() - written >= 10) Write();
    }
    windowStart = now;
    frames = stereo = 0;
    blockedSum = 0;
}

} // namespace grid1vr::perf_summary
