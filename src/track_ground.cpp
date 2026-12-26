#include "track_ground.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace grid1vr {
namespace {

constexpr double kSteep = 0.5;  // of a slope's upright, how much must point up for you to stand on it: up to 60 degrees
constexpr double kOver = 1e-6;  // so much a triangle is larger here, in parts of its sides: nothing falls between two

double Part(const uint8_t* bytes, int count) { // so many of them, the highest first: 0 to 1
    uint32_t value = 0;
    for(int i = 0; i < count; ++i) value = value << 8 | bytes[i];
    return double(value) / ((1u << count * 8) - 1);
}

} // namespace

// A JPAK archive: "JPAK", nothing, how many files, 16; from byte 32 on 32 bytes for each file: where its name is, its size, where it is,
// its size in here (none is packed), its time.
bool Ground::Set(std::vector<char> all) {
    file = std::move(all);
    tiles.clear();
    const auto* data = reinterpret_cast<const uint8_t*>(file.data());
    const size_t size = file.size();
    uint32_t count = 0;
    if(size >= 32 && !memcmp(data, "JPAK", 4)) memcpy(&count, data + 8, sizeof count);
    bool good = count > 0 && count <= (size - 32) / 32;
    for(uint32_t i = 0; good && i < count; ++i) {
        uint32_t entry[4];
        memcpy(entry, data + 32 + i * 32, sizeof entry);
        const auto [name, its, at, stored] = entry;
        good = name < size && memchr(data + name, 0, size - name) && its == stored && at <= size && its <= size - at && Read(file.data() + name, data + at, its);
    }
    if(!good) {
        tiles.clear();
        file = {};
    }
    return good;
}

// Such a file: the corners of the whole track, less than nothing by the number of triangles, vertices and materials, where the vertices, the
// tile's own tree, the triangles and the tree's lists begin; the materials' names, four letters each. Its name says which tile it is:
// "qt_01_10.vcqtc", in each step whether it is the farther half in x and in z.
// A vertex: x in 24 bits, y in 16, z in 24, from one corner to the other. A triangle: 12 bits its first vertex, 4 its material, then how
// many vertices farther the two others are, a byte each.
bool Ground::Read(const char* name, const uint8_t* from, uint32_t size) {
    constexpr uint32_t kHead = 52;
    if(size < kHead || strncmp(name, "qt", 2)) return false;
    Tile tile{0, 0, 1};
    for(name += 2; *name == '_'; name += 3) {
        const int x = name[1] - '0', z = x == 0 || x == 1 ? name[2] - '0' : -1;
        if(z != 0 && z != 1) return false;
        tile.wide /= 2;
        tile.x += tile.wide * float(x);
        tile.z += tile.wide * float(z);
    }
    float corners[6];
    int32_t less[3];
    uint32_t at[4];
    memcpy(corners, from, sizeof corners);
    memcpy(less, from + 24, sizeof less);
    memcpy(at, from + 36, sizeof at);
    if(tiles.empty()) {
        memcpy(low, corners, sizeof low);
        memcpy(high, corners + 3, sizeof high);
    }
    const uint32_t vertices = 0u - uint32_t(less[1]);
    tile.count = 0u - uint32_t(less[0]);
    if(strcmp(name, ".vcqtc") || memcmp(low, corners, sizeof low) || memcmp(high, corners + 3, sizeof high) || !(low[0] < high[0] && low[2] < high[2])) return false;
    if(at[0] > size || vertices > (size - at[0]) / 8 || at[2] > size || tile.count > (size - at[2]) / 4) return false;
    tile.vertices = from + at[0];
    tile.triangles = from + at[2];
    for(uint32_t i = 0; i < tile.count; ++i) {
        const uint8_t* const t = tile.triangles + i * 4;
        if((uint32_t(t[0]) << 4 | t[1] >> 4) + (std::max)(t[2], t[3]) >= vertices) return false;
    }
    tiles.push_back(tile);
    return true;
}

Ground::Point Ground::Corner(const Tile& tile, uint32_t vertex) const {
    const uint8_t* const v = tile.vertices + vertex * 8;
    const auto mix = [&](int axis, double part) { return low[axis] + (double(high[axis]) - low[axis]) * part; };
    return {mix(0, Part(v, 3)), mix(1, Part(v + 3, 2)), mix(2, Part(v + 5, 3))};
}

void Ground::Corners(const Tile& tile, uint32_t triangle, Point (&corners)[3]) const {
    const uint8_t* const t = tile.triangles + triangle * 4;
    const uint32_t first = uint32_t(t[0]) << 4 | t[1] >> 4;
    corners[0] = Corner(tile, first);
    corners[1] = Corner(tile, first + t[2]);
    corners[2] = Corner(tile, first + t[3]);
}

bool Ground::Height(const float* at, float& height) const {
    const double x = (at[0] - low[0]) / (double(high[0]) - low[0]), z = (at[2] - low[2]) / (double(high[2]) - low[2]), about = at[1]; // `height` may be the same
    double nearest = 1e9, best = 0;
    for(const Tile& tile : tiles) {
        if(x < tile.x || x > tile.x + tile.wide || z < tile.z || z > tile.z + tile.wide) continue;
        for(uint32_t i = 0; i < tile.count; ++i) {
            Point p[3];
            Corners(tile, i, p);
            const double x1 = p[1].x - p[0].x, y1 = p[1].y - p[0].y, z1 = p[1].z - p[0].z, x2 = p[2].x - p[0].x, y2 = p[2].y - p[0].y, z2 = p[2].z - p[0].z;
            const double up = z1 * x2 - x1 * z2, toX = at[0] - p[0].x, toZ = at[2] - p[0].z;
            const double s = (toZ * x2 - toX * z2) / up, t = (z1 * toX - x1 * toZ) / up;
            if(!(s >= -kOver && t >= -kOver && s + t <= 1 + kOver) || std::fabs(up) < kSteep * std::hypot(y1 * z2 - z1 * y2, up, x1 * y2 - y1 * x2)) continue;
            const double y = p[0].y + s * y1 + t * y2;
            if(std::fabs(y - about) >= nearest) continue;
            nearest = std::fabs(y - about);
            best = y;
        }
    }
    if(nearest >= 1e9) return false;
    height = float(best);
    return true;
}

bool Ground::Free(const float* from, const float* to) const {
    const auto part = [&](int axis, float at) { return (at - low[axis]) / (high[axis] - low[axis]); };
    const auto [x0, x1] = std::minmax({part(0, from[0]), part(0, to[0])});
    const auto [z0, z1] = std::minmax({part(2, from[2]), part(2, to[2])});
    const Point way{double(to[0]) - from[0], double(to[1]) - from[1], double(to[2]) - from[2]};
    const auto cross = [](const Point& a, const Point& b) { return Point{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
    const auto dot = [](const Point& a, const Point& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    for(const Tile& tile : tiles) {
        if(x1 < tile.x || x0 > tile.x + tile.wide || z1 < tile.z || z0 > tile.z + tile.wide) continue;
        for(uint32_t i = 0; i < tile.count; ++i) {
            Point p[3];
            Corners(tile, i, p);
            const Point a{p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z}, b{p[2].x - p[0].x, p[2].y - p[0].y, p[2].z - p[0].z};
            const Point off{from[0] - p[0].x, from[1] - p[0].y, from[2] - p[0].z}, across = cross(way, b), along = cross(off, a);
            const double whole = dot(a, across), u = dot(off, across) / whole, v = dot(way, along) / whole, t = dot(b, along) / whole;
            if(u >= -kOver && v >= -kOver && u + v <= 1 + kOver && t > 0 && t < 1) return false;
        }
    }
    return true;
}

size_t Ground::Triangles() const {
    size_t all = 0;
    for(const Tile& tile : tiles) all += tile.count;
    return all;
}

} // namespace grid1vr
