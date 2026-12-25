#pragma once
// How busy the headset's graphics card is, from Windows' "GPU Engine" counters: one instance per program
// and engine, on every adapter. A PC can have two cards, and a program that draws in software shows up as
// another one: only the headset's counts.
#include <windows.h>
#include <algorithm>
#include <cwchar>
#include <utility>
#include <vector>

namespace grid1vr::gpu_load {

inline ULONGLONG AdapterId(const LUID& luid) noexcept { return ULONGLONG(DWORD(luid.HighPart)) << 32 | luid.LowPart; }

// The adapter an instance is about, "pid_<n>_luid_0x<high>_0x<low>_phys_<n>_eng_<n>_engtype_3D"; 0: none named.
inline ULONGLONG AdapterOf(const wchar_t* instance) noexcept {
    unsigned high = 0, low = 0;
    const wchar_t* at = instance ? wcsstr(instance, L"luid_") : nullptr;
    return at && swscanf_s(at, L"luid_%x_%x", &high, &low) == 2 ? ULONGLONG(high) << 32 | low : 0;
}

// Each adapter's load, all programs together.
using Loads = std::vector<std::pair<ULONGLONG, double>>;
inline void Add(Loads& loads, ULONGLONG adapter, double percent) {
    const auto known = std::find_if(loads.begin(), loads.end(), [&](const auto& load) { return load.first == adapter; });
    if(known == loads.end()) loads.emplace_back(adapter, percent);
    else known->second += percent;
}

// The headset's card, at most 100 %; the busiest one while the headset's is not known (0).
inline double Busy(const Loads& loads, ULONGLONG headset) noexcept {
    double busy = 0;
    for(const auto& [adapter, percent] : loads)
        if(!headset || adapter == headset) busy = (std::max)(busy, percent);
    return (std::min)(busy, 100.0);
}

} // namespace grid1vr::gpu_load
