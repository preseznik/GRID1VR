#pragma once
#include <string>

// Game files read from a changed copy: the game folder is never written. GRID finds and opens the copy
// in the file's place.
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
// The files in this folder and below it for GRID's own of the same names, and for files GRID does not
// have (GRID1VR_FILES: the launcher's controls).
void ServeFolder(const wchar_t* folder) noexcept;
// From now on `opened` hears of each file of that name that is opened to be read, with its path. One name only.
void Watch(const wchar_t* name, void (*opened)(const wchar_t* path)) noexcept;
#ifdef GRID1VR_TEST_HOOKS
// GRID1VR_FILE_TRACE=1: what GRID looks for, reads and writes, in <log folder>\files.txt. From DllMain.
void Trace() noexcept;
#endif

} // namespace grid1vr::game_files
