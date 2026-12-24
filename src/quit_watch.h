#pragma once

// Says in the log when GRID is about to quit by itself. It does so when its own program code has changed,
// and when one of the programs open on the PC is a cheating tool: every ten seconds it looks through the
// windows and the programs that run. Without a line here such a session looks like a crash of the mod.
// GRID's checks stay as they are.
//
// And it lets GRID end. That look asks every window for its title. GRID's own window belongs to the thread that
// draws; as GRID ends, this one waits for work that no longer comes, the main thread waits for the look to be
// over, and the look for that window's title. When a look falls into this moment, GRID stays for ever. Here its
// drawing thread answers what other threads ask its window, while it waits. It ends the headset's session first:
// GRID draws nothing any more, and the last picture would stand still before the player's eyes for seconds.
namespace grid1vr::quit_watch {

void Install() noexcept; // at game code ready
void Poll() noexcept;    // now and then, from any thread; and as GRID ends
bool Ending() noexcept;  // GRID's main loop has ended: it puts everything away
bool Answering() noexcept; // on this thread, now

} // namespace grid1vr::quit_watch
