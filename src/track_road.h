#pragma once
#include "track_ground.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

// The road of a track, as GRID's computer drivers know it: gates across it, one after the other in the way it is driven, every
// twenty metres or so, each with the road's two edges and the lines that are driven. Distances in metres.
namespace grid1vr {

class Road {
public:
    struct Gate {
        float at[3];       // a point of the gate, on the ground
        float across[2];   // x and z of the way across it, to the right
        float left, right; // where the road's edges are, across from there
        float lines[2];    // and the leftmost and the rightmost of the lines
    };
    // Where something is: along the road from its first gate, across from the point there, how far beside the road (less than 0:
    // on it, and so far from the nearer edge), how high the road is there.
    struct Spot {
        float along, across, beside, height;
        float left, right;
    };
    // A place at one of its edges.
    struct Edge {
        float at[3];     // on the ground
        float across[2]; // x and z of the way from there across the road
        float room;      // from there to the nearest line
        float error;     // the road bends there between two gates: by as much it may be elsewhere
    };

    bool Set(std::vector<Gate> all) {
        gates = std::move(all);
        middles.clear();
        length = 0;
        for(const Gate& gate : gates) {
            const float half = (gate.left + gate.right) / 2;
            const Middle middle{gate.at[0] + gate.across[0] * half, gate.at[2] + gate.across[1] * half, 0};
            if(!std::isfinite(middle.x + middle.z + gate.at[1]) || !(gate.right > gate.left)) return gates.clear(), false;
            if(!middles.empty()) length += Apart(middles.back(), middle);
            middles.push_back(middle);
            middles.back().along = length;
        }
        if(gates.size() < 3) return gates.clear(), false;
        const float open = Apart(middles.back(), middles.front());
        const Gate& last = gates.back(); // from which the road goes on to the first, on a circuit
        const float on = (middles.front().x - middles.back().x) * last.across[1] - (middles.front().z - middles.back().z) * last.across[0];
        round = open < 150 && on > -1;
        if(round) length += open;
        return true;
    }

    const std::vector<Gate>& Gates() const { return gates; }
    float Length() const { return length; }

    // From one place along the road to another. On a circuit the shorter way round.
    float Between(float from, float to) const { return round ? std::remainder(to - from, length) : to - from; }

    Spot Find(const float* at) const {
        Spot found{};
        float least = 1e9f;
        for(size_t i = 0; i < Parts(); ++i) {
            const Middle &a = middles[i], &b = middles[(i + 1) % gates.size()];
            const float x = b.x - a.x, z = b.z - a.z, square = x * x + z * z;
            if(square < 1e-4f) continue; // some roads have a gate twice
            const float part = std::clamp(((at[0] - a.x) * x + (at[2] - a.z) * z) / square, 0.0f, 1.0f);
            const Gate here = Mix(i, part);
            const float to[2] = {at[0] - here.at[0], at[2] - here.at[2]};
            const float across = to[0] * here.across[0] + to[1] * here.across[1], ahead = to[0] * here.across[1] - to[1] * here.across[0];
            const float beside = (std::max)(here.left - across, across - here.right);
            const float away = std::hypot(ahead, (std::max)(beside, 0.0f)) + std::fabs(at[1] - here.at[1]);
            if(away >= least) continue;
            least = away;
            found = {a.along + std::sqrt(square) * part, across, beside, here.at[1], here.left, here.right};
        }
        return found;
    }

    // `inside` metres on the road's side of its left (-1) or right (1) edge. False beyond the ends of a road that is no circuit.
    bool EdgeAt(float along, int side, float inside, Edge& edge) const {
        if(round) along -= std::floor(along / length) * length;
        else if(along < 0 || along > length) return false;
        size_t i = 0;
        while(i + 1 < Parts() && middles[i + 1].along <= along) ++i;
        const Middle &a = middles[i], &b = middles[(i + 1) % gates.size()];
        const float span = Apart(a, b), part = span > 0 ? std::clamp((along - a.along) / span, 0.0f, 1.0f) : 0;
        const Gate here = Mix(i, part);
        const Gate &from = gates[i], &to = gates[(i + 1) % gates.size()];
        const float bends = std::acos(std::clamp(from.across[0] * to.across[0] + from.across[1] * to.across[1], -1.0f, 1.0f));
        edge.error = span * bends / 2 * part * (1 - part);
        const float across = side < 0 ? here.left + inside : here.right - inside;
        edge.at[0] = here.at[0] + here.across[0] * across;
        edge.at[1] = here.at[1];
        edge.at[2] = here.at[2] + here.across[1] * across;
        edge.across[0] = -float(side) * here.across[0];
        edge.across[1] = -float(side) * here.across[1];
        edge.room = side < 0 ? here.lines[0] - across : across - here.lines[1];
        return true;
    }

    // Which way it is driven there, x and z.
    void Ahead(float along, float (&ahead)[2]) const {
        Edge edge;
        ahead[0] = ahead[1] = 0;
        if(!EdgeAt(along, -1, 0, edge)) return;
        ahead[0] = edge.across[1];
        ahead[1] = -edge.across[0];
    }

private:
    struct Middle {
        float x, z, along;
    };
    static float Apart(const Middle& a, const Middle& b) { return std::hypot(a.x - b.x, a.z - b.z); }
    size_t Parts() const { return gates.empty() ? 0 : gates.size() - !round; }
    Gate Mix(size_t i, float part) const {
        const Gate &a = gates[i], &b = gates[(i + 1) % gates.size()];
        const auto mix = [&](float from, float to) { return from + (to - from) * part; };
        Gate mixed{{mix(a.at[0], b.at[0]), mix(a.at[1], b.at[1]), mix(a.at[2], b.at[2])}, {mix(a.across[0], b.across[0]), mix(a.across[1], b.across[1])},
            mix(a.left, b.left), mix(a.right, b.right), {mix(a.lines[0], b.lines[0]), mix(a.lines[1], b.lines[1])}};
        const float wide = std::hypot(mixed.across[0], mixed.across[1]);
        if(wide > 0) mixed.across[0] /= wide, mixed.across[1] /= wide;
        return mixed;
    }
    std::vector<Gate> gates;
    std::vector<Middle> middles;
    float length = 0;
    bool round = false; // a circuit: the last gate comes before the first
};

struct Track {
    Road road;
    Ground ground;
};

namespace track_road {

// Out of a track's ai_track.xml, in GRID's binary form. False when it is something else.
bool Parse(const std::vector<char>& file, Road& road);

void Install() noexcept;
// The track that GRID has loaded. Null when its road is not as expected. On the game's update thread, which reads the files the
// first time.
const Track* Now() noexcept;
#ifdef GRID1VR_TEST_HOOKS
std::wstring Name() noexcept; // which one: usa_long_beach_route_0
#endif

} // namespace track_road
} // namespace grid1vr
