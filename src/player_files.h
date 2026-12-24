#pragma once
#include <string>
#include <vector>

// What the renderer writes for the player into %LOCALAPPDATA%\GRID1VR: a seat for each car (seats.txt) and what
// the settings panel saved (panel.txt).
namespace grid1vr::player_files {

struct Seat {
    char car[16]; // GRID's folder of the car; "*" is the seat for all cars
    float cm[3];  // right, up, back of the game's camera
};

// The new text takes the old one's place once it is on the disk: a full disk or a power cut leaves the one or the other.
bool Write(const wchar_t* path, const std::string& text);

// seats.txt has a line for each car, "<car> <right> <up> <back>"; the launcher lists and resets them. Without
// one, an older seat.txt with a single seat for all cars. False when seats.txt is there and cannot be read
// now, because another program has it: nothing may be written over it then.
bool ReadSeats(const wchar_t* path, const wchar_t* older, std::vector<Seat>& seats);
bool WriteSeats(const wchar_t* path, const std::vector<Seat>& seats);

// The seat for a car: its own, else the one for all cars, else null, which is GRID's own place.
const Seat* SeatOf(const std::vector<Seat>& seats, const char* car);
// The car (or "*") gets this one. GRID's own place needs no line, unless the seat for all cars is another.
void SetSeat(std::vector<Seat>& seats, const char* car, const float (&cm)[3]);
// Whether two seats differ in what is written.
bool Differ(const float (&a)[3], const float (&b)[3]);

} // namespace grid1vr::player_files
