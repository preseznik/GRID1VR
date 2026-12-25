#include "code_check.h"
#include "common.h"
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace grid1vr::code_check {
namespace {

constexpr uintptr_t kPage = 4096;
std::mutex lock;
std::vector<uint64_t> taken; // a hash of each page

uint64_t Hash(const BYTE* from, size_t count) {
    uint64_t hash = 14695981039346656037ull;
    for(; count >= 8; from += 8, count -= 8) {
        uint64_t word;
        memcpy(&word, from, sizeof word);
        hash = (hash ^ word) * 1099511628211ull;
        hash ^= hash >> 29;
    }
    for(; count; ++from, --count) hash = (hash ^ *from) * 1099511628211ull;
    return hash;
}

template <class F> void EachPage(F&& page) {
    const Host& host = GetHost();
    for(uintptr_t at = host.textBegin; at < host.textEnd; at += kPage) page(at, Hash(reinterpret_cast<const BYTE*>(at), size_t(at + kPage < host.textEnd ? kPage : host.textEnd - at)));
}

} // namespace

void Take() noexcept {
    if(!GetHost().supported) return; // another program is left alone, and parts of it may be closed
    std::lock_guard guard(lock);
    taken.clear();
    EachPage([](uintptr_t, uint64_t hash) { taken.push_back(hash); });
}

void Compare(const char* when, bool always) noexcept {
    std::lock_guard guard(lock);
    if(taken.empty()) return;
    static int told = -1; // how many pages differed then
    int changed = 0;
    size_t index = 0;
    char where[200]{};
    EachPage([&](uintptr_t at, uint64_t hash) {
        if(hash == taken[index++]) return;
        if(++changed <= 12) sprintf_s(where + strlen(where), sizeof where - strlen(where), " %08x", unsigned(at));
    });
    if(changed == told && !always) return;
    told = changed;
    if(changed) Log("GRID's program code: CHANGED in %d of %zu pages (%s):%s", changed, taken.size(), when, where);
    else Log("GRID's program code: unchanged (%s)", when);
}

} // namespace grid1vr::code_check
