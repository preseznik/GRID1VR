#pragma once
#include "matrix.h"
#include "track_road.h"
#include <algorithm>
#include <cstdint>

// Where you are while GRID films with a camera that stands beside the track or flies after a car. On a monitor
// such a camera turns after the cars, closes in on them with its lens, leans and shakes. In a headset that would
// be the world, turning and leaning around you. So only its place is taken, and which way it looks along the
// ground: you stand there upright and look after the cars yourself. Where it stands on the road, or drives along with a car, you
// stand at the road's edge.
//
// Worlds: rows right, up, back, position. A heading is an angle along the ground: 0 is -Z, more is to its right.
namespace grid1vr::replay_place {

constexpr float kTurn = 6.28318531f, kDegree = kTurn / 360;

inline float Heading(float x, float z) { return std::atan2(x, -z); }

// Which way a camera looks. Of one that looks almost straight down or up, the top of its picture counts.
inline float Heading(const float (&camera)[16]) {
    if(std::hypot(camera[8], camera[10]) >= 0.2f) return Heading(-camera[8], -camera[10]);
    const float way = camera[9] > 0 ? 1.0f : -1.0f;
    return Heading(way * camera[4], way * camera[6]);
}

inline void Stand(const float* at, float heading, float (&world)[16]) {
    const float s = std::sin(heading), c = std::cos(heading);
    const float upright[16] = {c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0, at[0], at[1], at[2], 1};
    memcpy(world, upright, sizeof world);
}

// Upright on the ground, looking after the cars yourself, you turn from one side to the other as one comes past. You face it
// as it comes, and a little the side it passes on: then you need not turn as far after it. Angles; `aside` at most.
inline float Between(float car, float passes, float aside) { return car + std::clamp(std::remainder(passes - car, kTurn) / 2, -aside, aside); }

// Which way to stand as a shot begins: `looks` as GRID's camera, `car` where the car it follows is seen from there and `yours`
// from your place, `drives` which way that one goes. A camera that looks somewhere else shows something else.
inline float Facing(float looks, float car, float yours, float drives) {
    constexpr float kSame = 30 * kDegree, kAside = 20 * kDegree;
    if(std::fabs(std::remainder(car - looks, kTurn)) > kSame) return looks;
    return Between(yours, drives, kAside);
}

// Goes where something is that may jump, but gently: like a spring that never swings past it.
class Gently {
public:
    // Where you are on the way `to` there, `seconds` after the last time (0: you are there), and never farther from it than `most`.
    float To(float to, float seconds, float most) {
        constexpr float kHaste = 5; // most of the way in half a second
        if(!(seconds > 0)) {
            pace = 0;
            return is = to;
        }
        const float away = std::clamp(is - to, -most, most), pull = (pace + kHaste * away) * seconds, left = std::exp(-kHaste * seconds);
        pace = (pace - kHaste * pull) * left;
        return is = to + (away + pull) * left;
    }

private:
    float is = 0, pace = 0;
};

// Flying after a car you turn as GRID's camera does. Only a car that spins would whirl you around with it: then you turn on
// at the fastest pace that is still comfortable, stay behind it all the same, and it spins ahead of you.
class Flight {
public:
    // GRID's camera is up to 3.5 metres farther behind a fast car than behind one that stands. As that hits a wall, you would jump
    // towards it within one picture: you close in on it gently instead. `at` is moved, `seconds` after the frame before (0: a shot
    // begins). Only once the camera is seen to go along with the car: the results after a race have one of the same name, which
    // stands beside the track while the car drives on.
    void Behind(const float* car, float seconds, float (&at)[3]) {
        constexpr float kGoes = 0.5f, kMost = 4; // metres: that the car goes, to be sure; from GRID's camera
        const bool goes = seen && car && seconds > 0, went = along && goes;
        seen = car;
        along = went;
        if(!car) return;
        const float x = at[0] - car[0], z = at[2] - car[2], away = std::hypot(x, z), now[4] = {car[0], car[2], x, z};
        for(int i = 0; i < 2; ++i) moved[i] = goes ? moved[i] + std::hypot(now[i * 2] - was[i * 2], now[i * 2 + 1] - was[i * 2 + 1]) : 0;
        memcpy(was, now, sizeof was);
        if(moved[0] > kGoes) {
            if(moved[1] < moved[0] / 2) along = true;
            moved[0] = moved[1] = 0;
        }
        if(!along) return;
        const float yours = behind.To(away, went && away > 1 ? seconds : 0, kMost), share = away > 0 ? yours / away : 1; // not from right above it
        at[0] = car[0] + x * share;
        at[2] = car[2] + z * share;
    }

    // Which way you look, `seconds` after the frame before (0: a shot begins). GRID's camera looks the way `looks` from
    // `at`; that is moved around the car to match, if there is one.
    float Turn(float looks, float seconds, const float* car, float (&at)[3]) {
        constexpr float kFastest = 60 * kDegree, kSwing = 180 * kDegree; // in a second; how much that changes in one
        constexpr float kThere = 0.1f * kDegree, kSlow = 4 * kDegree;    // close enough to go along again, and slow enough: in a second
        const float missing = std::remainder(looks - heading, kTurn);
        if(!(seconds > 0)) heading = looks, pace = 0, with = true;
        else if(with && std::fabs(missing) <= kFastest * seconds) heading = looks, pace = missing / seconds;
        else { // no faster than you can still come to rest there, with a quarter to spare: a frame is long
            const float want = std::copysign((std::min)(kFastest, std::sqrt(1.5f * kSwing * std::fabs(missing))), missing);
            pace += std::clamp(want - pace, -kSwing * seconds, kSwing * seconds);
            heading += pace * seconds;
            with = std::fabs(pace) < kSlow && std::fabs(std::remainder(looks - heading, kTurn)) < kThere;
            if(with) heading = looks;
        }
        const float turn = std::remainder(heading - looks, kTurn);
        if(!car || std::fabs(turn) < 1e-4f) return heading;
        const float s = std::sin(turn), c = std::cos(turn), x = at[0] - car[0], z = at[2] - car[2];
        at[0] = car[0] + x * c - z * s;
        at[2] = car[2] + z * c + x * s;
        return heading;
    }

    // Where GRID's camera isn't, nobody but us keeps you above the ground: on `track`, if that is known, and slowly, so that no
    // bump shakes you. The lowest of its cameras is 25 cm above the road.
    void AboveGround(const Track* track, float seconds, float (&at)[3]) {
        constexpr float kLeast = 0.2f, kPace = 1; // metres, metres a second
        constexpr float kBridge = 1;              // what is so much above you is no ground
        float ground;
        const float needs = track && track->ground.Height(at, ground) && ground < at[1] + kBridge ? (std::max)(ground + kLeast - at[1], 0.0f) : 0;
        lift = seconds > 0 ? lift + std::clamp(needs - lift, -kPace * seconds, kPace * seconds) : needs;
        at[1] += lift;
    }

private:
    Gently behind;
    bool seen = false, along = false; // the car, in the frame before; in this shot GRID's camera goes along with it
    float was[4]{}, moved[2]{};       // in the frame before: the car's place, and the camera's from there; how far both went since they were compared
    bool with = true;                 // you turn as GRID's camera does
    float heading = 0, pace = 0, lift = 0;
};

// A way beside the track: curves of four points each, one after the other.
struct Way {
    static constexpr int kMost = 256; // GRID's longest have 232
    float points[kMost][3];
    int count = 0;
};

// The car that a shot shows: where it is, which way it goes, and its metres a second.
struct Passing {
    float at[3], goes, speed;
};

// As you see it: rewound it goes backwards, fast forward it is faster, as it spins it goes on the way it went, and in a pause nothing
// changes.
class Motion {
public:
    // In each frame, `seconds` after the one before.
    Passing Next(const float (&car)[16], float seconds) {
        constexpr float kJump = 10, kMoves = 2; // metres in one frame: another car or moment; metres a second
        const float by[2] = {car[12] - was[0], car[14] - was[2]}, moved = std::hypot(by[0], car[13] - was[1], by[1]), part = (std::min)(seconds * 5, 1.0f);
        if(moved >= kJump) way[0] = way[1] = 0, known = false;
        else if(seconds > 0) {
            if(moved > 1e-3f) speed += ((std::min)(moved / seconds, 120.0f) - speed) * part;
            for(int i = 0; i < 2; ++i) way[i] += (by[i] / seconds - way[i]) * part;
        }
        memcpy(was, car + 12, sizeof was);
        if(std::hypot(way[0], way[1]) > kMoves) goes = Heading(way[0], way[1]), known = true;
        else if(!known) goes = Heading(car[8], car[10]); // it faces the way it will go
        return {{car[12], car[13], car[14]}, goes, speed};
    }

private:
    float was[3]{}, way[2]{}, goes = 0, speed = 35; // metres a second, before it is known
    bool known = false;
};

constexpr float kEyes = 1.6f;      // above the ground
constexpr float kFromEdge = 0.5f;  // you stand on the road's side of its edge, there can be a wall behind; GRID's drivers stay two metres away from it

// Your eyes as you stand at a place by the road. The road's file has its height only roughly: a metre and a half too low at the outer edge of a
// steep hairpin. False when something of the ground is between you and where the cars drive, or right behind you: rocks can hang over the edge.
inline bool Eyes(const Track& track, const Road::Edge& edge, float (&eyes)[3]) {
    memcpy(eyes, edge.at, sizeof eyes);
    track.ground.Height(eyes, eyes[1]);
    eyes[1] += kEyes;
    float car[3] = {edge.at[0] + edge.across[0] * edge.room, edge.at[1], edge.at[2] + edge.across[1] * edge.room};
    track.ground.Height(car, car[1]);
    car[1] += 1;
    constexpr float kBehind = 0.4f;
    const float from[3] = {eyes[0] - edge.across[0] * kBehind, eyes[1], eyes[2] - edge.across[1] * kBehind};
    return track.ground.Free(from, car);
}

// Some of GRID's cameras stand on the road, or close above the ground: they do not mind a car that comes through them. You stand at the
// road's edge then, and on your feet, but not where the car is, if there is one: it can lie there as a wreck.
inline void OnFeet(const Track& track, const float* car, float (&at)[3]) {
    constexpr float kOver = 4, kFar = 15, kRoom = 3; // over the cars, on a bridge or a crane; beside the road, or to its edge; from there to where they drive
    constexpr float kOff = 5;                        // from the car's middle
    const Road::Spot spot = track.road.Find(at);
    float ground[3] = {at[0], at[1] - kEyes, at[2]};
    if(!track.ground.Height(ground, ground[1])) {
        if(spot.beside > kFar) return;
        ground[1] = spot.height;
    }
    const float above = at[1] - ground[1];
    if(above < -0.5f || above > kOver) return;
    float least = 1e9f, to[3] = {at[0], ground[1] + kEyes, at[2]};
    if(spot.beside < -kFromEdge)
        for(float inside = kFromEdge; inside < kRoom + 1; ++inside) // farther in where rocks hang over the edge
            for(const int side : {-1, 1}) {
                Road::Edge edge;
                float eyes[3];
                if(!track.road.EdgeAt(spot.along, side, inside, edge)) continue;
                const float step = std::hypot(edge.at[0] - at[0], edge.at[2] - at[2]);
                float cost = step + ((std::max)(kRoom - edge.room, 0.0f) + inside) * 5;
                if(car) cost += (std::max)(kOff - std::hypot(edge.at[0] - car[0], edge.at[2] - car[2]), 0.0f) * 5;
                if(step > kFar || cost >= least) continue;
                if(!Eyes(track, edge, eyes)) cost += 30;
                if(cost >= least) continue;
                least = cost;
                memcpy(to, eyes, sizeof to);
            }
    at[0] = to[0];
    at[1] = (std::max)(at[1], to[1]);
    at[2] = to[2];
}

// Every third of GRID's cameras beside the track races along a way, level with the car. In a headset that would carry you along at its
// speed, often backwards, and half of these ways are over the road itself. So you stand at the road's edge instead, ahead of the car,
// and it comes past you. Once it is well past, and the way goes on for long, you stand at the next place.
class Stands {
public:
    float at[3]{};     // your eyes
    float heading = 0; // and which way you face there

    // A shot begins with GRID's camera at `camera`. False when that is not on the way.
    bool Begin(const Way& way, const float* camera) {
        constexpr float kOnIt = 3; // metres
        const int curves = way.count / 4;
        stands = false;
        if(curves < 1) return false;
        for(int i = 0; i <= kSteps; ++i) {
            const float along = float(curves) * float(i) / kSteps;
            const int curve = (std::min)(int(along), curves - 1);
            const float t = along - float(curve), u = 1 - t, part[4] = {u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t};
            for(int axis = 0; axis < 3; ++axis) {
                line[i][axis] = 0;
                for(int p = 0; p < 4; ++p) line[i][axis] += part[p] * way.points[curve * 4 + p][axis];
            }
            line[i][3] = i ? line[i - 1][3] + Apart(line[i], line[i - 1]) : 0;
        }
        return matrix::Finite(line[0], (kSteps + 1) * 4) && Length() > 1 && Apart(line[Nearest(camera)], camera) < kOnIt;
    }

    // In each frame: true when you stand at another place from now on.
    bool Move(const Track& track, const Passing& car) {
        const Road& road = track.road;
        // In seconds of the car's way, and what they are at least and at most, in metres: how far ahead of it you stand, when it is
        // well past, and how much of the way must be left for one more place.
        const auto metres = [&](float seconds, float least, float most) { return std::clamp(car.speed * seconds, least, most); };
        const float ahead = metres(2.5f, 40, 140), past = metres(1.5f, 25, 80), more = metres(3, 75, 250);
        const Road::Spot now = road.Find(car.at);
        if(now.beside > 30 || std::fabs(car.at[1] - now.height) > 10) return false; // that is not where it drives
        const int here = Nearest(car.at);
        float drives[2], drawn[2];
        road.Ahead(now.along, drives);
        Along(here, drawn); // a way of GRID's can be drawn against the road
        Agrees(drives, car.goes, onward);
        Agrees(drawn, car.goes, withWay);
        const float left = withWay > 0 ? Length() - line[here][3] : line[here][3], by = road.Between(place, now.along) * onward; // it is past you
        constexpr float kJumped = 100; // it was not as far before you as that: the film is at another moment
        // And away from you: past a hairpin it is still close, and where two roads lie side by side it is not certain which one it is on.
        if(stands && (Apart(car.at, at) < past || (!(by > past && left > more) && by > -reach - kJumped))) return false;
        return Choose(track, car, now, std::clamp(left * 0.7f, 25.0f, ahead));
    }

    float Length() const { return line[kSteps][3]; }

private:
    // The best place about that far ahead of the car: with room to where the cars drive, but not far from there, and nothing between
    // the car and you. The last takes longest to find out, so only for places that are good otherwise.
    bool Choose(const Track& track, const Passing& car, const Road::Spot& now, float wanted) {
        constexpr float kStep = 5, kRoom = 5, kWide = 12, kAside = 30 * kDegree;
        constexpr int kMost = 60;
        struct Candidate {
            float cost, to;
            Road::Edge edge;
        } all[kMost];
        int count = 0;
        for(float to = wanted / 2; to <= wanted * 1.3f; to += kStep)
            for(const int side : {-1, 1}) {
                Road::Edge edge;
                if(count == kMost || !track.road.EdgeAt(now.along + onward * to, side, kFromEdge, edge)) continue;
                const float room = (std::min)(edge.room, side < 0 ? now.across - now.left : now.right - now.across); // the car may stay on its side
                all[count++] = {std::fabs(to - wanted) / wanted + (std::max)(kRoom - room, 0.0f) / kRoom * 1.5f + (std::max)(edge.room - kWide, 0.0f) / kWide + edge.error / 2, to, edge};
            }
        std::sort(all, all + count, [](const Candidate& a, const Candidate& b) { return a.cost < b.cost; });
        const Candidate* best = nullptr;
        float least = 1e9f, eyes[3];
        for(const Candidate* one = all; one < all + count && one->cost < least; ++one) {
            const float cost = one->cost + (Eyes(track, one->edge, eyes) ? 0 : 3) + Hidden(track.road, car, one->edge.at);
            if(cost >= least) continue;
            least = cost;
            best = one;
            memcpy(at, eyes, sizeof at);
        }
        if(!best) return false;
        stands = true;
        place = now.along + onward * best->to;
        reach = best->to;
        heading = Between(Heading(car.at[0] - at[0], car.at[2] - at[2]), Heading(best->edge.across[0], best->edge.across[1]), kAside);
        return true;
    }
    // How far the line from the car to there leaves the road: in a bend there may be a house.
    static float Hidden(const Road& road, const Passing& car, const float* to) {
        float out = 0;
        for(int i = 1; i < 8; ++i) {
            const float part = float(i) / 8, on[3] = {car.at[0] + (to[0] - car.at[0]) * part, car.at[1] + (to[1] - car.at[1]) * part, car.at[2] + (to[2] - car.at[2]) * part};
            out = (std::max)(out, road.Find(on).beside);
        }
        return (std::max)(out - 1, 0.0f) / 5;
    }
    // Whether it goes along a way or against it. While it goes across, that stays as it was.
    void Agrees(const float (&way)[2], float goes, float& with) const {
        const float along = way[0] * std::sin(goes) - way[1] * std::cos(goes);
        if(!stands || std::fabs(along) > std::hypot(way[0], way[1]) / 2) with = along < 0 ? -1.0f : 1.0f;
    }

    static constexpr int kSteps = 256;
    static float Square(const float* a, const float* b) {
        const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
        return x * x + y * y + z * z;
    }
    static float Apart(const float* a, const float* b) { return std::sqrt(Square(a, b)); }
    int Nearest(const float* to) const {
        int nearest = 0;
        float least = Square(line[0], to);
        for(int i = 1; i <= kSteps; ++i)
            if(const float square = Square(line[i], to); square < least) {
                least = square;
                nearest = i;
            }
        return nearest;
    }
    // Which way the way goes along the ground there, x and z, over ten metres: some of GRID's end in a small loop.
    void Along(int step, float (&along)[2]) const {
        int from = step, to = step;
        do {
            from = (std::max)(from - 1, 0);
            to = (std::min)(to + 1, kSteps);
            along[0] = line[to][0] - line[from][0];
            along[1] = line[to][2] - line[from][2];
        } while((from > 0 || to < kSteps) && std::hypot(along[0], along[1]) < 10);
    }
    float line[kSteps + 1][4]{};         // places on the way, and how far along it each is
    bool stands = false;
    float onward = 1, withWay = 1;       // -1: the car goes against the road's gates; against the way
    float place = 0, reach = 0;          // how far along the road you stand, and how far ahead of the car that was
};

// A shot goes from one cut to the next: to another camera, or to the same one somewhere else.
class Shots {
public:
    // GRID's camera in this frame, at `now` in milliseconds: true when a shot begins with it.
    bool Cut(const char* name, const float* at, uint64_t now) {
        constexpr float kElsewhere = 8;   // metres: farther than a car gets in a frame
        constexpr uint64_t kGap = 500;
        const bool cut = !last || now - last > kGap || strcmp(name, camera) != 0 || std::hypot(at[0] - place[0], at[1] - place[1], at[2] - place[2]) > kElsewhere;
        last = now;
        strncpy_s(camera, name, _TRUNCATE);
        memcpy(place, at, sizeof place);
        return cut;
    }

private:
    char camera[32]{};
    float place[3]{};
    uint64_t last = 0;
};

} // namespace grid1vr::replay_place
