#include "common.h"
#include "player_files.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <io.h>

namespace grid1vr::player_files {
namespace {

// The launcher or a virus scanner may hold a file for a moment.
template<class Act> bool Patiently(Act&& act) {
    for(int tries = 0; !act(); ++tries) {
        if(tries == 5) return false;
        Sleep(10);
    }
    return true;
}

} // namespace

bool Write(const wchar_t* path, const std::string& text) {
    const std::wstring temporary = std::wstring(path) + L".tmp";
    FILE* file{};
    if(_wfopen_s(&file, temporary.c_str(), L"w") || !file) return false;
    const bool written = fwrite(text.data(), 1, text.size(), file) == text.size() && fflush(file) == 0 && _commit(_fileno(file)) == 0;
    fclose(file);
    if(written && Patiently([&] { return MoveFileExW(temporary.c_str(), path, MOVEFILE_REPLACE_EXISTING) != 0; })) return true;
    DeleteFileW(temporary.c_str());
    return false;
}

bool ReadSeats(const wchar_t* path, const wchar_t* older, std::vector<Seat>& seats) {
    seats.clear();
    const auto add = [&](Seat seat) {
        for(float& v : seat.cm) v = std::isfinite(v) ? std::clamp(v, -100.0f, 100.0f) : 0;
        seats.push_back(seat);
    };
    FILE* file{};
    if(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        if(const DWORD error = GetLastError(); error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
        if(_wfopen_s(&file, older, L"r") || !file) return true;
        Seat seat{"*", {}};
        if(fscanf_s(file, "%f %f %f", &seat.cm[0], &seat.cm[1], &seat.cm[2]) == 3) add(seat);
        fclose(file);
        return true;
    }
    if(!Patiently([&] { return !_wfopen_s(&file, path, L"r") && file; })) return false;
    char line[160];
    while(fgets(line, sizeof line, file)) {
        Seat seat{};
        if(line[0] != '#' && sscanf_s(line, "%15s %f %f %f", seat.car, unsigned(sizeof seat.car), &seat.cm[0], &seat.cm[1], &seat.cm[2]) == 4) add(seat);
    }
    const bool whole = !ferror(file);
    fclose(file);
    return whole;
}

bool WriteSeats(const wchar_t* path, const std::vector<Seat>& seats) {
    std::string text = "# GRID 1 VR seat positions: car, then cm right, up, back of the game's camera. Car * is for all cars.\n";
    for(const Seat& seat : seats) {
        char line[80];
        sprintf_s(line, "%s %.1f %.1f %.1f\n", seat.car, seat.cm[0], seat.cm[1], seat.cm[2]);
        text += line;
    }
    return Write(path, text);
}

const Seat* SeatOf(const std::vector<Seat>& seats, const char* car) {
    const auto of = [&](const char* name) {
        const auto found = std::find_if(seats.begin(), seats.end(), [&](const Seat& seat) { return _stricmp(seat.car, name) == 0; });
        return found == seats.end() ? nullptr : &*found;
    };
    const Seat* own = of(car);
    return own ? own : of("*");
}

void SetSeat(std::vector<Seat>& seats, const char* car, const float (&cm)[3]) {
    auto own = std::find_if(seats.begin(), seats.end(), [&](const Seat& seat) { return _stricmp(seat.car, car) == 0; });
    if(Differ(cm, {0, 0, 0}) || (strcmp(car, "*") && SeatOf(seats, "*"))) {
        if(own == seats.end()) {
            own = seats.insert(own, Seat{});
            strncpy_s(own->car, car, _TRUNCATE);
        }
        memcpy(own->cm, cm, sizeof cm);
    } else if(own != seats.end()) seats.erase(own);
}

bool Differ(const float (&a)[3], const float (&b)[3]) {
    return std::fabs(a[0] - b[0]) >= 0.05f || std::fabs(a[1] - b[1]) >= 0.05f || std::fabs(a[2] - b[2]) >= 0.05f;
}

} // namespace grid1vr::player_files
