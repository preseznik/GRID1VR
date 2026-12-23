#pragma once
#include <string>

// Game files read from a changed copy: the game folder is never written. GRID opens the copy in the
// file's place. A copy has the file's size, because GRID asks for that before it opens a file.
namespace grid1vr::game_files {

// A copy of <game folder>\name in the log folder, its text edited by change() (false: not the text it
// knows). A text that became longer or shorter gets its size back in its first comment. Empty when the
// copy could not be made.
std::wstring Changed(const wchar_t* name, bool (*change)(std::string& text)) noexcept;
// An XML text made `size` characters long: blanks in the place of its first comment (unchanged when it
// has that size). False when there is no room in it.
bool Fit(std::string& text, size_t size) noexcept;
// From now on GRID reads `copy` for <game folder>\name.
bool Serve(const wchar_t* name, const std::wstring& copy) noexcept;

} // namespace grid1vr::game_files
