#pragma once
#include "common.h"
#include <MinHook.h>

namespace grid1vr {

// Hooks the game's function at a site of the running build, once the bytes there are as expected.
// Logs what came of it, with `what` naming the part of the mod and the function.
template <class T> bool HookSite(const build::Site* site, const char* what, void* detour, T* original) noexcept {
    if(!site || !build::Matches(*site)) {
        Log("%s: the game's bytes at %08x are not as expected; not hooked", what, site ? unsigned(site->at) : 0u);
        return false;
    }
    void* target = reinterpret_cast<void*>(site->at);
    MH_STATUS status = MH_CreateHook(target, detour, reinterpret_cast<void**>(original));
    if(status == MH_OK) status = MH_EnableHook(target);
    Log("%s hook at %08x: %s", what, unsigned(site->at), MH_StatusToString(status));
    return status == MH_OK;
}

} // namespace grid1vr
