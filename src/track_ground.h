#pragma once
#include <cstdint>
#include <vector>

// The ground of a track with the kerbs, slopes and walls that are part of it, as its cars meet it: GRID's collision mesh, the
// track.jpk in the folder of each route. Distances in metres. What stands on it (fences, signs, trees) is not in there.
namespace grid1vr {

class Ground {
public:
    // The file as it is on the disk. False when it is something else: then there is no ground anywhere, and nothing in the way.
    bool Set(std::vector<char> all);
    // How high the ground is at x and z of `at`: of several, one above the other, the nearest to the height of `at`. False, and `height` as it
    // was, where there is none or only what is too steep to stand on.
    bool Height(const float* at, float& height) const;
    // Whether nothing of it is between two places.
    bool Free(const float* from, const float* to) const;

    size_t Triangles() const;

private:
    // Each tile has the triangles that touch its square: halves of halves of the whole.
    struct Tile {
        float x, z, wide; // in parts of the whole, 0 to 1
        const uint8_t *vertices, *triangles;
        uint32_t count;
    };
    struct Point {
        double x, y, z;
    };
    Point Corner(const Tile& tile, uint32_t vertex) const;
    void Corners(const Tile& tile, uint32_t triangle, Point (&corners)[3]) const;
    bool Read(const char* name, const uint8_t* from, uint32_t size);

    std::vector<char> file;
    std::vector<Tile> tiles;
    float low[3]{}, high[3]{}; // the corners of the whole
};

} // namespace grid1vr
