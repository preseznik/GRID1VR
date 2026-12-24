#pragma once

// Says in the log whether GRID's program code has stayed as the game started with it: GRID quits when it
// has not (table_hook.h).
namespace grid1vr::code_check {

void Take() noexcept; // before the mod attaches to anything
void Compare(const char* when, bool always = false) noexcept; // tells the first time and when there is news, or always

} // namespace grid1vr::code_check
