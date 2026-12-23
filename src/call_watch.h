#pragma once
#include "common.h"

// Development tool (test builds only, GRID1VR_PROBE=1): who calls a function of the game, how often, on
// which thread and with what, for any address and while the game runs.
//
// <log folder>\watch.txt names functions, one per line: "ADDRESS NAME [ARGUMENTS]" (hex; the number of
// stack arguments to show, 2 if left out). It is taken and deleted; more can be added at any time.
// <log folder>\watch.request writes watch-<n>.txt: the calls since the last one. During a frame trace
// (game_probe.h) every watched call is a line of the trace. It changes nothing in the game.
namespace grid1vr::call_watch {

void OnPresent() noexcept;

} // namespace grid1vr::call_watch
