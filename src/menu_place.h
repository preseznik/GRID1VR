#pragma once
#include "replay_place.h"

// Where you are in the garage of GRID's menus, and where their letters are.
//
// Every page has a place of its own there, with its letters and boards about a metre ahead. On a monitor GRID's camera flies from one
// to the next, up to 13 metres in a second or two; in a headset that would be the garage, flying around you. So a page that is no
// more than a big step away comes to you: only its letters move. For any other your eyes close for a moment, and you are before it: as
// soon as GRID says which one it is, or else once its camera has come to rest there. Around a car you can move that camera yourself:
// you follow it in steps. And where GRID shows you a car, in one long shot after the other, you see it from where each of them begins.
//
// GRID films from low down, most often 35 to 90 cm above the floor, and looks up to its letters, which shine with what is above
// them. You sit upright, and they come up with you: seen from above they would be nearly black. And where its camera looks far up, to
// boards under the roof, or far down, to a table at its feet, they come to where you see them without bending your neck. Over the events of
// the first garage it is up in one of the roof's beams: there you are farther down its line of sight, and closer to them.
namespace grid1vr::menu_place {

using replay_place::kDegree;
using replay_place::kTurn;

constexpr float kEyes = 1.1f;    // metres above the floor, which is at 0: as you sit; GRID's own height where that is more,
constexpr float kHighest = 2.9f; // but no more than this: that beam is at 3.2
constexpr float kUp = 15 * kDegree, kDown = 30 * kDegree; // the middle of a page is no farther from the horizon than that

enum class Camera {
    Flies,   // on its way somewhere,
    Page,    // at a page that GRID names, or where that is: its letters are to be seen from there. GRID also moves it from shot to shot
    Steered, // by you, around a car
};

// A camera: where it stands, which way it looks along the ground, and how far up.
struct Page {
    float at[3], heading, up;
    float away = 1.5f;  // metres: how far ahead its letters are,
    float sees = 0.47f; // and how much of what is there it sees, from its middle up: as a part of `away`

    Page(const float (&camera)[16])
        : at{camera[12], camera[13], camera[14]}, heading(replay_place::Heading(camera)), up(std::asin(std::clamp(-camera[9], -1.0f, 1.0f))) {}
    Page(const float (&stands)[3], const float (&looksAt)[3]) : at{stands[0], stands[1], stands[2]} {
        const float x = looksAt[0] - at[0], y = looksAt[1] - at[1], z = looksAt[2] - at[2];
        heading = replay_place::Heading(x, z);
        up = std::atan2(y, std::hypot(x, z));
        away = std::hypot(x, y, z);
    }
    // No farther away than that along the ground (metres), and turned by no more?
    bool Within(const Page& other, float step, float turn) const {
        return std::hypot(at[0] - other.at[0], at[2] - other.at[2]) <= step && std::fabs(std::remainder(heading - other.heading, kTurn)) <= turn;
    }
    // As it is seen from no higher than that, if the camera looks down.
    Page From(float highest) const {
        constexpr float kFarthest = 2; // metres
        Page page = *this;
        const float down = -std::sin(up), on = down > 0.1f ? std::clamp((at[1] - highest) / down, 0.0f, kFarthest) : 0;
        page.at[0] += on * std::cos(up) * std::sin(heading);
        page.at[1] -= on * down;
        page.at[2] -= on * std::cos(up) * std::cos(heading);
        page.away = (std::max)(away - on, (std::min)(away, 1.0f));
        return page;
    }
    // The same place, or so near it that you need not go there? How high it is does not count: a camera also rises on its own.
    bool Near(const Page& other) const { return Within(other, 0.25f, 6 * kDegree); }
};

// The letters: they go gently from one page's place to the next one's.
class Letters {
public:
    // Of the page that is before you.
    float at[3]{}, heading = 0, up = 0, away = 1.5f, sees = 0.47f;

    void Put(const Page& page) {
        for(Part& part : parts) part.speed = 0;
        for(int i = 0; i < 3; ++i) at[i] = page.at[i];
        heading = page.heading;
        up = page.up;
        away = page.away;
        sees = page.sees;
    }
    void Go(const Page& page, float seconds) {
        for(int i = 0; i < 3; ++i) parts[i].Go(at[i], page.at[i], seconds);
        parts[3].Go(heading, heading + std::remainder(page.heading - heading, kTurn), seconds);
        parts[4].Go(up, page.up, seconds);
        parts[5].Go(away, page.away, seconds);
        parts[6].Go(sees, page.sees, seconds);
    }
    // How far up from the horizon you see their middle.
    float Shown() const { return std::clamp(up, -kDown, kUp); }
    // From where GRID has them to where they are before you, as you stand `at` and face `heading`: the axes and the place in the rows of a
    // matrix. As GRID's camera sees them from its place you do from yours. Those far up hang lower, and stay upright; a table far down
    // is turned up to you, as you could not read what lies on it from aslant.
    void Carry(const float (&you)[3], float faces, float (&carry)[16]) const {
        const float turned = (std::max)(Shown() - up, 0.0f), lower = away * (std::max)(std::sin(up) - std::cos(up) * std::tan(Shown()), 0.0f) * float(up > kUp);
        const float s = std::sin(heading), c = std::cos(heading);
        const float right[3] = {std::cos(faces), 0, std::sin(faces)}, ahead[3] = {std::sin(faces) * std::cos(turned), std::sin(turned), -std::cos(faces) * std::cos(turned)};
        const float above[3] = {-std::sin(faces) * std::sin(turned), std::cos(turned), std::cos(faces) * std::sin(turned)};
        for(int i = 0; i < 3; ++i) {
            carry[i] = c * right[i] + s * ahead[i];
            carry[4 + i] = above[i];
            carry[8 + i] = s * right[i] - c * ahead[i];
            carry[12 + i] = you[i] - at[0] * carry[i] - at[1] * carry[4 + i] - at[2] * carry[8 + i];
            carry[4 * i + 3] = 0;
        }
        carry[13] -= lower;
        carry[15] = 1;
    }

private:
    struct Part {
        float speed = 0;
        void Go(float& is, float to, float seconds) { // there in about half a second, slowly at first and at last
            constexpr float kPace = 2 / 0.16f;
            const float x = kPace * seconds, fades = 1 / (1 + x + 0.48f * x * x + 0.235f * x * x * x), off = is - to, step = (speed + kPace * off) * seconds;
            speed = (speed - kPace * step) * fades;
            is = to + (off + step) * fades;
        }
    } parts[7];
};

class Visit {
public:
    float at[3]{}, heading = 0; // where you are and which way that place faces
    float light = 0;            // how much of its light the picture has: 0 none, 1 all of it
    bool cut = false;           // this is another place than in the frame before
    float eyes = kEyes;
    Letters letters;

    // The page's place, or GRID's camera on its way there, `seconds` after the frame before; 0: the garage has only just come up, and its
    // light comes with the next frames.
    void Next(const Page& page, float seconds, Camera camera = Camera::Flies) {
        constexpr float kReach = 1.3f, kReachTurned = 30 * kDegree; // to its other pages it is at most 1 metre and 28 degrees, to another corner at least 1.5 metres
        constexpr float kFastest = 25, kJump = 0.4f;                // metres a second, metres: farther in one frame, and GRID is at another place at once,
        constexpr float kFastestTurn = 400 * kDegree, kJumpTurn = 15 * kDegree; // or has turned at once
        constexpr float kSlow = 0.3f, kSlowTurn = 8 * kDegree;      // in a second: so slow it is at rest,
        constexpr float kRest = 0.1f, kRestShot = 0.6f;             // seconds, once for so long; a shot also ends slowly, and the next one begins at once
        constexpr float kPatience = 2.6f, kSteps = 0.7f, kShot = 6; // seconds: the longest flight between two pages takes 2; steered, a step each so often; a shot takes up to 5
        constexpr float kHigher = 0.25f, kLevel = 0.8f;             // metres: around a car; from page to page
        constexpr float kClose = 0.10f, kOpen = 0.22f;              // seconds
        constexpr float kLongest = 0.04f;                           // seconds: after a frame that took longer your eyes do not hurry
        cut = false;
        const Page is = camera == Camera::Steered ? page : page.From(kHighest);
        if(!(seconds > 0)) {
            Stand(is);
            light = 0;
        } else {
            const float went = std::hypot(is.at[0] - was.at[0], is.at[1] - was.at[1], is.at[2] - was.at[2]), turned = std::fabs(std::remainder(is.heading - was.heading, kTurn));
            const bool named = camera == Camera::Page, you = camera == Camera::Steered;
            const float higher = std::fabs(Height(is) - at[1]);
            const bool here = named ? is.Within(stood, kReach, kReachTurned) && higher <= kLevel : is.Near(stood) && !(you && higher > kHigher);
            waited = here ? 0 : waited + seconds;
            rested = went <= kSlow * seconds && turned <= kSlowTurn * seconds ? rested + seconds : 0;
            const bool cuts = went > kJump + kFastest * seconds || turned > kJumpTurn + kFastestTurn * seconds;
            now = !here && (now || cuts || rested > (named ? kRestShot : kRest) || waited > (named ? kShot : you ? kSteps : kPatience));
            const float step = (std::min)(seconds, kLongest);
            if(!now) light = (std::min)(light + step / kOpen, 1.0f);
            else if((light -= step / kClose) <= 0) {
                light = 0;
                Stand(is);
            }
            if(here && named) letters.Go(is, step);
        }
        was = is;
    }

private:
    float Height(const Page& is) const { return (std::max)((std::min)(is.at[1], kHighest), eyes); }
    void Stand(const Page& is) {
        stood = is;
        at[0] = is.at[0];
        at[1] = Height(is);
        at[2] = is.at[2];
        heading = is.heading;
        letters.Put(is);
        waited = 0;
        now = false;
        cut = true;
    }

    static constexpr float kNowhere[3]{};
    Page was{kNowhere, kNowhere}, stood{kNowhere, kNowhere}; // in the frame before; as you came here
    float waited = 0, rested = 0;                            // seconds since it is another; and since it moved
    bool now = false;                                        // you go there
};

} // namespace grid1vr::menu_place
