#include "particles.h"
#include "matrix.h"
#include "scene.h"
#include "table_hook.h"
#include "view_detail.h"
#include <cmath>

namespace grid1vr::particles {
namespace {

using scene::Read;

// The race's task that makes the pictures of all particles, after the simulation has moved them,
// thiscall(const double* step), in the task's table. The particle system is at +4 from its first run on,
// and in that the part with the pictures.
constexpr build::Slot kTask[build::Count] = {{0xCE338C, {0x5F9840, "83 ec 08 8b 44 24 0c f2 0f 10 00 56 8b f1 80 7e 08 00 f2 0f 11 44 24 04"}}};
constexpr unsigned kTaskSystem = 4, kSystemPictures = 0x354;
// Where the game makes them and what it reads for it: the camera's pose (rows right, up, back, position),
// its inverse, and which way each kind of particle faces. Then the list of each kind's particles, what it
// reads of each, and how far along the camera's view one has to be: nearer than 55 cm it is left out, so
// all behind the camera too, and up to 1.7 m it is thinner.
constexpr build::Site kUse[][14] = {{
    {0x891273, "80 7e 04 00 74 28 8b 8e 54 03 00 00 85 c9 74 0d 0f b6 86 94 03 00 00 50 e8 40 59 ff ff"},
    {0x886C51, "0f 28 8e 00 f1 19 00"},
    {0x887483, "0f 28 90 40 f1 19 00 0f 28 b0 60 f1 19 00"},
    {0x886DE1, "8b 04 8a 80 b8 34 08 00 00 00"},
    {0x888912, "8b 87 84 00 00 00 83 f8 03"},
    {0x886E1A, "39 b8 e8 db 19 00"},
    {0x8872A4, "8b 91 f0 db 19 00"},
    {0x88CAC3, "8d 96 f4 db 19 00"},
    {0x8872C3, "8b 40 08 0f 28 68 50"},
    {0x887315, "80 b9 49 01 00 00 00"},
    {0x887410, "8b 48 70"},
    {0x8688A6, "8b 81 ac 08 00 00 0f 28 80 90 00 00 00"},
    {0x887515, "f3 0f 10 90 78 0b 1b 00"},
    {0x887522, "f3 0f 10 88 74 0b 1b 00"},
}};
static_assert(sizeof kUse / sizeof kUse[0] == build::Count);
constexpr unsigned kPose = 0x19F100, kInverse = 0x19F140, kMatrix = 16 * sizeof(float);
constexpr unsigned kFadeTo = 0x1B0B74, kFadeFrom = 0x1B0B78;
constexpr unsigned kEffects = 0x19DBE4, kEffectSize = 0x1C, kMost = 0xA0;
constexpr unsigned kCount = 4, kKind = 8, kFirst = 0xC, kEnd = 0x10; // in an effect's entry
constexpr unsigned kNext = 0, kParticle = 8;                         // in a link of its list
constexpr unsigned kPosition = 0, kAlpha = 0x5C, kOwner = 0x70;      // in a particle
constexpr unsigned kOwnerPlace = 0x8AC, kPlaceMatrix = 0x90;
constexpr unsigned kType = 0x80, kFacing = 0x84, kLocal = 0x149; // in a kind: a mesh is type 1; placed relative to its owner
// GRID's own names for them, from its effects' files: "InverseView" is parallel to the camera's picture,
// so it turns as the head turns; "CameraFacing" is upright and faces the place where the camera is.
constexpr int kInverseView = 1, kCameraFacing = 2;

using TaskFn = void(__fastcall*)(BYTE* task, void* edx, const double* step);
TaskFn realTask{};

// Depth along the view is no measure around a head that turns: smoke beside you would vanish as you look
// away from it, and come back. Those near you are thinned by their distance instead, before the call, and
// for its length the game's own depth is out of the way: 1 km for all, but for those moved out here.
constexpr float kFarAway = 1e12f, kPerMetre = 1e-6f, kDepth = 1000;

struct Changed {
    BYTE* particle;
    float before, now;
    unsigned at; // kPosition: left out; kAlpha: thinner
};

struct Own {
    float matrices[32]; // the pose and its inverse
    BYTE* kinds[kMost]; // turned from "InverseView"
    unsigned count;
    bool head; // the matrices are the head's
    Changed changed[4096];
    unsigned changedCount;
};

void Change(Own& own, BYTE* particle, unsigned at, float now) {
    float* value = reinterpret_cast<float*>(particle + at);
    own.changed[own.changedCount++] = {particle, *value, now, at};
    *value = now;
}

// One kind's particles, thinner as they come near.
void ThinNear(Own& own, const BYTE* effect, const BYTE* kind, const float* eye, float from, float to) {
    const BYTE *link = Read<const BYTE*>(effect, kFirst), *end = Read<const BYTE*>(effect, kEnd);
    const bool local = Read<BYTE>(kind, kLocal) != 0;
    for(unsigned left = Read<unsigned>(effect, kCount); left && link && link != end && own.changedCount < _countof(own.changed);
        --left, link = Read<const BYTE*>(link, kNext)) {
        BYTE* particle = Read<BYTE*>(link, kParticle);
        if(!particle) continue;
        float at[3];
        memcpy(at, particle + kPosition, sizeof at);
        if(local) {
            const BYTE* owner = Read<const BYTE*>(particle, kOwner);
            const BYTE* place = owner ? Read<const BYTE*>(owner, kOwnerPlace) : nullptr;
            if(!place) continue;
            const float* m = reinterpret_cast<const float*>(place + kPlaceMatrix);
            const float x = at[0], y = at[1], z = at[2];
            for(int i = 0; i < 3; ++i) at[i] = x * m[i] + y * m[4 + i] + z * m[8 + i] + m[12 + i];
        }
        const float x = at[0] - eye[0], y = at[1] - eye[1], z = at[2] - eye[2], distance = std::sqrt(x * x + y * y + z * z);
        if(!(distance < to)) continue;
        if(distance > from) Change(own, particle, kAlpha, Read<float>(particle, kAlpha) * (distance - from) / (to - from));
        else if(local) Change(own, particle, kAlpha, 0);
        else Change(own, particle, kPosition, kFarAway);
    }
}

void PutHead(BYTE* pictures, Own& own) {
    __try {
        memcpy(own.matrices, pictures + kPose, sizeof own.matrices);
        float game[16];
        memcpy(game, own.matrices, sizeof game);
        detail::WideView head;
        if(!matrix::Finite(game) || !detail::HeadView(game, head) || !matrix::Finite(head.world)) return;
        const float from = Read<float>(pictures, kFadeFrom), to = Read<float>(pictures, kFadeTo);
        const bool fades = from > 0 && to > from && to < kDepth / 2;
        for(unsigned i = 0; i < kMost; ++i) {
            BYTE* effect = pictures + kEffects + i * kEffectSize;
            BYTE* kind = *effect ? Read<BYTE*>(effect, kKind) : nullptr;
            if(!kind || Read<int>(kind, kType) == 1) continue;
            if(fades) ThinNear(own, effect, kind, head.world + 12, from, to);
            if(Read<int>(kind, kFacing) != kInverseView) continue;
            *reinterpret_cast<int*>(kind + kFacing) = kCameraFacing;
            own.kinds[own.count++] = kind;
        }
        own.head = true;
        memcpy(pictures + kPose, head.world, kMatrix);
        float depth[16]{};
        depth[2] = kPerMetre;
        depth[14] = -kDepth;
        memcpy(pictures + kInverse, depth, kMatrix);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

unsigned lost = 0; // particles that GRID changed during the call

void PutBack(BYTE* pictures, const Own& own) {
    if(own.head) memcpy(pictures + kPose, own.matrices, sizeof own.matrices);
    for(unsigned i = 0; i < own.count; ++i) *reinterpret_cast<int*>(own.kinds[i] + kFacing) = kInverseView;
    for(unsigned i = own.changedCount; i--;) {
        const Changed& c = own.changed[i];
        float* value = reinterpret_cast<float*>(c.particle + c.at);
        if(*value == c.now) *value = c.before;
        else ++lost;
    }
}

BYTE* Pictures(const BYTE* task) {
    __try {
        const BYTE* system = Read<const BYTE*>(task, kTaskSystem);
        return system ? Read<BYTE*>(system, kSystemPictures) : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void __fastcall HookTask(BYTE* task, void*, const double* step) {
    BYTE* pictures = GetConfig().particles ? Pictures(task) : nullptr;
    static Own own; // of the update thread
    own.count = own.changedCount = 0;
    own.head = false;
    if(pictures) PutHead(pictures, own);
    realTask(task, nullptr, step);
    PutBack(pictures, own);
    static bool told = false;
    if(!told && own.count) {
        told = true;
        Log("smoke, dust and sparks: placed for your head, also beside and behind you (%u kinds turned to it)", own.count);
    }
    static unsigned most = 0;
    if(own.changedCount >= most + 25 && GetConfig().diagnostics) {
        most = own.changedCount;
        Log("smoke, dust and sparks: %u near your head, thinner or left out (%u changed by GRID meanwhile)", most, lost);
    }
}

} // namespace

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || !config.stereo) return;
    if(!GetHost().supported || !build::MatchesAll("smoke, dust and sparks", kUse[GetHost().build])) return;
    SwapSlot(ForBuild(kTask), "smoke, dust and sparks: their task", &HookTask, &realTask);
}

} // namespace grid1vr::particles
