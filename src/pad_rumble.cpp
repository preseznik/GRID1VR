#include "common.h"
#include "rumble_effects.h"
#include <MinHook.h>
#include <xinput.h>
#include <algorithm>

// Controller rumble (GRID1VR_RUMBLE=PERCENT, 0-400; unset or 100: GRID's own). GRID drives an Xbox
// controller's two motors itself, through XInputSetState (xinput1_3), from its force feedback effects
// (forcefeedback\effectsetup.xml: surfaces, impacts, gear changes, skids), mostly weak on a controller.
// No lock is held around XInput: the engine calls it under its own.
namespace grid1vr::pad_rumble {
namespace {

using SetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);
SetStateFn realSetState{};
WORD ownMost[2]{}, sentMost[2]{};
ULONGLONG loggedAt = 0;

DWORD WINAPI HookSetState(DWORD controller, XINPUT_VIBRATION* vibration) {
    if(!vibration) return realSetState(controller, vibration);
    XINPUT_VIBRATION sent{rumble::Level(vibration->wLeftMotorSpeed, GetConfig().rumble), rumble::Level(vibration->wRightMotorSpeed, GetConfig().rumble)};
    ownMost[0] = (std::max)(ownMost[0], vibration->wLeftMotorSpeed);
    ownMost[1] = (std::max)(ownMost[1], vibration->wRightMotorSpeed);
    sentMost[0] = (std::max)(sentMost[0], sent.wLeftMotorSpeed);
    sentMost[1] = (std::max)(sentMost[1], sent.wRightMotorSpeed);
    const ULONGLONG now = GetTickCount64();
    if(now - loggedAt >= 10000 && (ownMost[0] || ownMost[1])) {
        Log("rumble: strongest in the last 10 s: GRID %u/%u, sent %u/%u (heavy/light motor, of 65535)", ownMost[0], ownMost[1], sentMost[0], sentMost[1]);
        ownMost[0] = ownMost[1] = sentMost[0] = sentMost[1] = 0;
        loggedAt = now;
    }
    return realSetState(controller, &sent);
}

} // namespace

void Install() noexcept {
    if(GetConfig().rumble == 100) return;
    const HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
    void* target = xinput ? reinterpret_cast<void*>(GetProcAddress(xinput, "XInputSetState")) : nullptr;
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookSetState), reinterpret_cast<void**>(&realSetState)) : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    Log("rumble: controller rumble at %u%% of GRID's own (XInputSetState hook %s)", GetConfig().rumble, MH_StatusToString(status));
}

} // namespace grid1vr::pad_rumble
