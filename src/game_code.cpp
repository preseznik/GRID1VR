#include "game_code.h"
#include <windows.h>

namespace grid1vr::build {

const Code kCode[Count] = {
    {0x400000, 0x401000, 0xC883D5, 0xFB3074, {
     0x1E448DC9, 0x788170E0, 0x39D6EAE8, 0x4BAF3387, 0x72B7A015, 0xD78CC2BA, 0x0B21E60C, 0xDA32B070,
     0x4F820C85, 0xB0402159, 0x48F47BEA, 0x8C386649, 0x3F232E8D, 0xBB01861F, 0x4042FDBB, 0x865C8B07,
     0x410938DC, 0x0C8DDC82, 0x7ADE3E5A, 0xC9CC3285, 0x198CCD2A, 0xB3A83C95, 0x3BB2102A, 0x04C2AFA0,
     0x56B77ABD, 0xA6803A57, 0x3B6CFFDA, 0x14BD1949, 0xA8C0BF96, 0x6D79C5D6, 0xC236EA9A, 0x14612FF9,
     0x74785BA1, 0x5F25E8C4, 0x07049165, 0xB78D6FC7, 0x0F823106, 0x529A03AA, 0xDE1E1271, 0xDA709E8E,
     0x904EA8A4, 0x3FD040BC, 0x149408F7, 0xD70D7782, 0x518E94C3, 0x265CC4D9, 0x9262313B, 0x1DEC287D,
     0x86A89DCC, 0x09AF59BF, 0x08858B05, 0x6D78040F, 0x56116C92, 0xF5253F7B, 0xE4376963, 0x626547A8,
     0x54FC3858, 0x0F1A260E, 0xAFFBD1E4, 0xA170F043, 0x97CDE21E, 0xEC06AE07, 0x9253953D, 0x56873DBF}},
};
static_assert(0x401000 + (kSamples - 1) * kSampleStep + kSampleBytes <= 0xC883D5);

uint32_t Checksum(const unsigned char* sample) noexcept {
    uint32_t sum = 2166136261u;
    for(unsigned i = 0; i < kSampleBytes; ++i) sum = (sum ^ sample[i]) * 16777619u;
    return sum;
}

// Without touching it: a protection may keep parts of a program closed until they are needed.
static bool Readable(uintptr_t at, uintptr_t end) {
    constexpr DWORD kOpen = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    for(MEMORY_BASIC_INFORMATION region{}; at < end; at = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize)
        if(!VirtualQuery(reinterpret_cast<const void*>(at), &region, sizeof region) || region.State != MEM_COMMIT || !(region.Protect & kOpen) || (region.Protect & PAGE_GUARD)) return false;
    return true;
}

unsigned SameSamples(const Code& code, uintptr_t image, uintptr_t end) noexcept {
    if(image != code.image || end < code.dataEnd || !Readable(code.at, code.dataEnd)) return 0;
    unsigned same = 0;
    for(unsigned i = 0; i < kSamples; ++i) same += Checksum(reinterpret_cast<const unsigned char*>(code.at + i * kSampleStep)) == code.samples[i];
    return same;
}

} // namespace grid1vr::build
