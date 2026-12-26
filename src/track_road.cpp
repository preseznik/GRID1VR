#include "track_road.h"
#include "common.h"
#include "game_files.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

// GRID opens ai_track.xml in the folder of a track as it loads it. The mod reads the same file and the ground beside it, once a replay
// needs them.
namespace grid1vr::track_road {
namespace {

// GRID's binary XML is made of chunks: a byte for the kind, "Rr, the size, then what it holds, in some more chunks. One has the
// strings, one where each begins; one the elements, six numbers each: name, text, how many attributes and which is the first, how many
// elements below it and which is the first; one the attributes: name and value. Names, texts and values are numbers of strings.
class BinaryXml {
public:
    struct Element {
        uint32_t name, text, attributes, attribute, children, child;
    };

    explicit BinaryXml(const std::vector<char>& from) : file(from) { Look(0, file.size()); }

    bool Get(uint32_t number, Element& element) const { return Numbers(kElements, number, element); }
    const char* String(uint32_t number) const {
        uint32_t at;
        const Chunk strings = chunks[kStrings];
        if(!Numbers(kOffsets, number, at) || at >= strings.size) return "";
        const char* text = file.data() + strings.at + at;
        return memchr(text, 0, strings.size - at) ? text : "";
    }
    const char* Attribute(const Element& of, const char* name) const {
        for(uint32_t i = 0; i < of.attributes; ++i) {
            uint32_t pair[2];
            if(!Numbers(kAttributes, of.attribute + i, pair)) break;
            if(!strcmp(String(pair[0]), name)) return String(pair[1]);
        }
        return "";
    }
    // The next element of that name below another one, from the child `from` on.
    bool Below(const Element& of, const char* name, Element& found, uint32_t& from) const {
        while(from < of.children)
            if(!Get(of.child + from++, found)) return false;
            else if(!strcmp(String(found.name), name)) return true;
        return false;
    }
    bool First(const Element& of, const char* name, Element& found) const {
        uint32_t from = 0;
        return Below(of, name, found, from);
    }

private:
    enum : uint8_t { kFile = 0x1A, kText = 0x17, kStrings = 0x1D, kOffsets = 0x1E, kElements = 0x1B, kAttributes = 0x1C };
    struct Chunk {
        size_t at, size;
    };
    void Look(size_t at, size_t end, int depth = 0) {
        while(at + 8 <= end && !memcmp(file.data() + at + 1, "\"Rr", 3)) {
            const uint8_t kind = uint8_t(file[at]);
            uint32_t size;
            memcpy(&size, file.data() + at + 4, sizeof size);
            at += 8;
            if(size > end - at) return;
            if(kind < std::size(chunks)) chunks[kind] = {at, size};
            if((kind == kFile || kind == kText) && depth < 4) Look(at, at + size, depth + 1); // GRID's have two
            at += size;
        }
    }
    template <typename T>
    bool Numbers(uint8_t kind, uint32_t which, T& out) const {
        const Chunk& chunk = chunks[kind];
        if(which >= chunk.size / sizeof(T)) return false;
        memcpy(&out, file.data() + chunk.at + which * sizeof(T), sizeof(T));
        return true;
    }
    const std::vector<char>& file;
    Chunk chunks[0x20]{};
};

SRWLOCK lock = SRWLOCK_INIT;
wchar_t path[MAX_PATH]{};   // of the last track's file
volatile LONG opened = 0;   // so many times GRID has opened one
DWORD reading = 0;          // the thread on which the mod itself reads it

void OnOpened(const wchar_t* name) {
    if(GetCurrentThreadId() == reading) return;
    AcquireSRWLockExclusive(&lock);
    wcscpy_s(path, name);
    ReleaseSRWLockExclusive(&lock);
    InterlockedIncrement(&opened);
}

std::vector<char> Whole(const wchar_t* name) {
    constexpr long kMost = 32 << 20; // the largest has 3 MB
    std::vector<char> file;
    if(FILE* from = _wfopen(name, L"rb")) {
        const long size = fseek(from, 0, SEEK_END) ? 0 : ftell(from);
        if(size > 0 && size < kMost && !fseek(from, 0, SEEK_SET)) {
            file.resize(size);
            if(fread(file.data(), 1, file.size(), from) != file.size()) file.clear();
        }
        fclose(from);
    }
    return file;
}

} // namespace

bool Parse(const std::vector<char>& file, Road& road) {
    const BinaryXml xml(file);
    BinaryXml::Element root, track, all, gate, part, point;
    std::vector<Road::Gate> gates;
    // The first track: a second one is the same road the other way round.
    if(!xml.Get(0, root) || !xml.First(root, "track", track) || !xml.First(track, "gates", all)) return false;
    for(uint32_t i = 0; xml.Below(all, "gate", gate, i);) {
        Road::Gate made{};
        made.lines[0] = 1e9f;
        made.lines[1] = -1e9f;
        if(!xml.First(gate, "position", part) || sscanf_s(xml.String(part.text), "%f %f %f", &made.at[0], &made.at[1], &made.at[2]) != 3) return false;
        if(!xml.First(gate, "normal", part) || sscanf_s(xml.String(part.text), "%f %*f %f", &made.across[0], &made.across[1]) != 2) return false;
        if(!xml.First(gate, "waypoints", part)) return false;
        for(uint32_t n = 0; xml.Below(part, "waypoint", point, n);) {
            const char* type = xml.Attribute(point, "type");
            const float at = float(atof(xml.Attribute(point, "length")));
            if(!strcmp(type, "left_track_limit")) made.left = at;
            else if(!strcmp(type, "right_track_limit")) made.right = at;
            else if(!strcmp(type, "racing_line")) made.lines[0] = (std::min)(made.lines[0], at), made.lines[1] = (std::max)(made.lines[1], at);
        }
        if(made.lines[0] > made.lines[1]) return false;
        gates.push_back(made);
    }
    return road.Set(std::move(gates));
}

#ifdef GRID1VR_TEST_HOOKS
std::wstring Name() noexcept {
    AcquireSRWLockShared(&lock);
    std::wstring name = path;
    ReleaseSRWLockShared(&lock);
    name.erase((std::min)(name.find_last_of(L"\\/"), name.size()));
    if(const size_t at = name.rfind(L"tracks\\"); at != name.npos) name.erase(0, at + 7);
    std::replace(name.begin(), name.end(), L'\\', L'_');
    return name;
}
#endif

void Install() noexcept { game_files::Watch(L"ai_track.xml", &OnOpened); }

const Track* Now() noexcept {
    static Track track;
    static bool good = false;
    static LONG seen = 0;
    const LONG now = opened;
    if(now == seen) return good ? &track : nullptr;
    seen = now;
    wchar_t name[MAX_PATH + 16], jpk[MAX_PATH + 16];
    AcquireSRWLockShared(&lock);
    wcscpy_s(name, path);
    ReleaseSRWLockShared(&lock);
    wcscpy_s(jpk, name);
    if(wchar_t* file = wcsrchr(jpk, L'\\')) wcscpy_s(file + 1, 16, L"track.jpk");
    LARGE_INTEGER from{}, to{}, second{};
    QueryPerformanceFrequency(&second);
    QueryPerformanceCounter(&from);
    reading = GetCurrentThreadId();
    try {
        track = {};
        good = Parse(Whole(name), track.road);
        if(good) track.ground.Set(Whole(jpk));
    } catch(const std::bad_alloc&) { // GRID has little memory left
        good = false;
    }
    reading = 0;
    QueryPerformanceCounter(&to);
    const wchar_t* tracks = wcsstr(name, L"tracks\\");
    Log(good ? "the track's road: %ls, %zu gates, %.0f m, its ground has %zu triangles (read in %.1f ms)" : "the track's road: %ls is not as expected", tracks ? tracks : name, track.road.Gates().size(),
        track.road.Length(), track.ground.Triangles(), double(to.QuadPart - from.QuadPart) * 1000 / double(second.QuadPart));
    return good ? &track : nullptr;
}

} // namespace grid1vr::track_road
