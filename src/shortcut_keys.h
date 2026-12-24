#pragma once
#include <algorithm>
#include <atomic>
#include <iterator>
#include <windows.h>

// The keys of the mod's own shortcuts. GRID has actions on some of the same keys: Delete looks to the left, and
// Ctrl+Delete recentres. So a key that is pressed as one of the shortcuts is kept from the game until it is let go.
namespace grid1vr::input {

constexpr unsigned kCtrl = 1, kAlt = 2, kShift = 4; // held with a key, as the launcher counts them

// Where a key (Windows' code) is on this keyboard, as DirectInput counts the places. 0: nowhere.
inline unsigned DikOf(unsigned vk) noexcept {
    // Windows gives the numpad's place for these unless it is told which of the two keys was meant.
    constexpr unsigned kTwice[] = {VK_INSERT, VK_DELETE, VK_HOME, VK_END, VK_PRIOR, VK_NEXT, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_DIVIDE, VK_RCONTROL, VK_RMENU};
    const UINT scan = vk ? MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX) : 0;
    if(!scan) return 0;
    const bool second = (scan & 0xFF00) == 0xE000 || std::find(std::begin(kTwice), std::end(kTwice), vk) != std::end(kTwice);
    return (scan & 0x7F) | (second ? 0x80 : 0);
}

struct Shortcut {
    unsigned dik, held; // the key's place, and exactly these held with it
};
constexpr BYTE kSeatKeys[] = {0x48, 0x50, 0x4B, 0x4D, 0x49, 0x51, 0x4C}; // the numpad's 8 2 4 6 9 3 5: with Ctrl they move the seat

template <size_t N> bool IsShortcut(const Shortcut (&all)[N], unsigned dik, unsigned held) noexcept {
    for(const Shortcut& one : all)
        if(dik && one.dik == dik && one.held == held) return true;
    return held == kCtrl && std::find(std::begin(kSeatKeys), std::end(kSeatKeys), dik) != std::end(kSeatKeys);
}

// The keys pressed as shortcuts and not let go yet.
class TakenKeys {
public:
    // Told that a key is down or up: is this to be kept from the game? A key the game saw go down before it became
    // a shortcut (Ctrl came later) is up for the game from then on; its letting go is not kept.
    bool Take(unsigned dik, bool down, bool shortcut) noexcept {
        if(dik >= std::size(keys)) return false;
        const bool was = keys[dik], is = down && (was || shortcut);
        keys[dik] = is;
        return down ? is : was;
    }

private:
    std::atomic<bool> keys[256]{};
};

} // namespace grid1vr::input
