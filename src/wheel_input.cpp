#include "wheel_input.h"
#include "scene.h"
#include "table_hook.h"
#include <iterator>
#include <mutex>

// GRID's own driver object reads the player's controls once in every frame of a race. The mod takes part
// before and after that, for two things.
//
// The wheel in the cockpit is to stand as the player's own does (wheel_rotation.cpp). GRID's steering does not
// say where that is: a dead zone, a saturation and a forecast from the wheel's speed are in it, and most cars
// are steered with two thirds of that. So the axis the steering is on is asked for its place, the way GRID
// asks it.
//
// And when a race starts, GRID puts the dead zones and saturations of the player's profile on the steering,
// the throttle and the brake, whatever its files with the controls say. A profile that never had a wheel has
// a controller's there: the first 90 degrees of a 900 degree wheel do nothing. For the axes set in the
// launcher its own are put back (GRID1VR_AXES). All others keep GRID's, and the profile stays as it is.
namespace grid1vr::wheel_input {
namespace {

using scene::Floats;
using scene::Read;

// The driver's Update(seconds), thiscall, in its class's table.
constexpr build::Slot kUpdate[build::Count] = {{0xCFF268, {0x827D10, "83 ec 10 56 8b f1 80 7e 40 00 0f 84 36 08 00 00 0f 57 c0 f3 0f 11 46 14 f3 0f 11 46 18 c6 46 1c 00"}}};
// Controls::State(action), thiscall: what an action's controls read now, null for one without any.
constexpr build::Site kState[build::Count] = {{0x848030, "8b 41 24 8b 54 24 04 8d 04 90 8b 00 83 f8 ff 75 05 33 c0 c2 04 00 8b 49 34 8d 04 81 8b 00 c2 04 00"}};
// Calibration::Prepare(), thiscall: what is worked out from a dead zone and a saturation.
constexpr build::Site kPrepare[build::Count] = {{0xAD9AD0, "8b 01 83 f8 03 f3 0f 10 05 88 f8 ca 00 0f 87 b3 00 00 00 ff 24 85 ac 9b ad 00 d9 41 04 c6 41 1c"}};
// The name GRID's files have for a controller's input: stdcall(input, whether of an Xbox controller).
constexpr build::Site kInputName[build::Count] = {{0xAFD950, "80 7c 24 08 00 74 12 8b 44 24 04 50 b9 50 2e e5 00 e8 6a d1 05 00 c2 08 00 8b 4c 24 04 51 b9 58"}};
constexpr uintptr_t kControlsTable[build::Count] = {0xD00CC8}; // the controls' class

// The driver: the controls, whether GRID takes what steers it for a controller (else for a wheel), whether it
// drives at all.
constexpr unsigned kControls = 0x10, kController = 0x33, kDrives = 0x40;
constexpr unsigned kMap = 4; // in the driver's controls: all of them, by action
constexpr int kAccelerate = 0, kBrake = 1, kSteerLeft = 3, kSteerRight = 4;
constexpr struct { int id; const char* name; } kFromProfile[] = {{kSteerLeft, "Steer Left"}, {kSteerRight, "Steer Right"}, {kAccelerate, "Accelerate"}, {kBrake, "Brake"}};
// An action's axes, a vector of pointers. Each: what it is set to, and the input of a device it reads (none
// while that is not connected).
constexpr unsigned kAxes = 0x44, kAxesEnd = 0x48;
constexpr unsigned kSettings = 4, kElement = 8;
// What it is set to: the input and of what kind it is, the device, the calibration.
constexpr unsigned kInput = 4, kKind = 8, kDevice = 0xC, kCalibration = 0x10, kDead = 0x14, kFull = 0x18, kXbox = 0x30;
constexpr int kOfController = 0; // else a key, or nothing
constexpr const char* kReads[] = {"uniDirectionalPositive", "uniDirectionalNegative", "biDirectionalUpper", "biDirectionalLower"};
constexpr unsigned kUpper = 2, kLower = 3; // the two halves of an axis that rests in the middle

using UpdateFn = void(__fastcall*)(BYTE* driver, void* edx, const double* seconds);
using StateFn = const BYTE*(__fastcall*)(const BYTE* controls, void* edx, int action);
using PrepareFn = void(__fastcall*)(BYTE* calibration, void* edx);
using InputNameFn = const char*(__stdcall*)(int input, int xbox);
using ValueFn = float(__fastcall*)(const BYTE* element, void* edx);
UpdateFn realUpdate{};
StateFn stateOf{};
PrepareFn prepare{};
InputNameFn inputName{};

bool looks = false;      // for the wheel in the cockpit
std::vector<Axis> ours;  // set in the launcher
std::vector<bool> told;

constexpr ULONGLONG kOld = 250; // milliseconds: GRID reads no controls any more
constexpr float kSame = 0.02f;  // steering within this is still the same
constexpr float kLearn = 0.02f; // how much of the share is taken from one frame
std::mutex lock;
struct {
    ULONGLONG tick;  // when the wheel was looked at, 0 never
    bool wheel;      // it is one, not a controller
    float way;       // where it stood, -1 to 1
    Zone zone;       // what GRID makes of that
    float steering;  // what GRID steered the car in front of the player with then
    float share = 2.0f / 3; // how much that is of what it makes of the way, for this car
} last;

std::string Setting(const wchar_t* name) {
    std::wstring wide(GetEnvironmentVariableW(name, nullptr, 0), 0);
    if(wide.empty() || GetEnvironmentVariableW(name, wide.data(), DWORD(wide.size())) != wide.size() - 1) return {};
    std::string text(size_t(WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size() - 1), nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size() - 1), text.data(), int(text.size()), nullptr, nullptr);
    return text;
}

// Calls f(settings, element) for each controller's axis or button an action has.
template <class F> void ForEachAxis(const BYTE* driver, int action, F f) {
    const BYTE* holder = Read<const BYTE*>(driver, kControls);
    const BYTE* controls = holder ? Read<const BYTE*>(holder, kMap) : nullptr;
    if(!controls || Read<uintptr_t>(controls, 0) != *ForBuild(kControlsTable)) return;
    const BYTE* state = stateOf(controls, nullptr, action);
    if(!state) return;
    BYTE* const* const end = Read<BYTE* const*>(state, kAxesEnd);
    for(BYTE* const* axis = Read<BYTE* const*>(state, kAxes); axis && axis < end; ++axis) {
        BYTE* settings = *axis ? Read<BYTE*>(*axis, kSettings) : nullptr;
        if(settings && Read<int>(settings, kKind) == kOfController && Read<unsigned>(settings, kCalibration) < std::size(kReads)) f(settings, Read<const BYTE*>(*axis, kElement));
    }
}

const char* DeviceOf(const BYTE* settings) {
    const BYTE* device = Read<const BYTE*>(settings, kDevice);
    const char* name = device ? Read<const char*>(device, 4) : nullptr;
    return name ? name : "";
}

void PutBack(const BYTE* driver) {
    for(const auto& action : kFromProfile)
        ForEachAxis(driver, action.id, [&](BYTE* settings, const BYTE*) {
            const char* device = DeviceOf(settings);
            const char* input = inputName(Read<int>(settings, kInput), Read<BYTE>(settings, kXbox));
            const char* reads = kReads[Read<unsigned>(settings, kCalibration)];
            for(size_t i = 0; input && i < ours.size(); ++i) {
                const Axis& set = ours[i];
                if(set.action != action.name || _stricmp(set.device.c_str(), device) != 0 || set.input != input || set.reads != reads) continue;
                Zone& now = *reinterpret_cast<Zone*>(settings + kDead); // the dead zone and the saturation after it
                if(now == set.zone) break;
                if(!told[i]) Log("driving controls: %s on %s works from %.0f to %.0f %% of its way, as set in the launcher (GRID's profile: %.0f to %.0f %%)", action.name, device, set.zone.dead * 100, set.zone.full * 100, now.dead * 100, now.full * 100);
                told[i] = true;
                now = set.zone;
                prepare(settings + kCalibration, nullptr);
                break;
            }
        });
}
static_assert(offsetof(Zone, full) == kFull - kDead && sizeof(Zone) == 8);

// Where the wheel stands. With more than one device to steer with, GRID goes by the one that is turned
// further, and so does this.
void Look(const BYTE* driver) {
    decltype(last) now{};
    float most = -1;
    const char* device = "";
    ForEachAxis(driver, kSteerRight, [&](BYTE* settings, const BYTE* element) {
        const unsigned reads = Read<unsigned>(settings, kCalibration);
        if(!element || (reads != kUpper && reads != kLower)) return;
        const float value = (*reinterpret_cast<ValueFn* const*>(element))[2](element, nullptr) * 2 - 1;
        const float way = reads == kUpper ? value : -value;
        const Zone zone = *reinterpret_cast<const Zone*>(settings + kDead);
        // GRID knows one controller that is not an Xbox one, by its name.
        const bool wheel = Read<BYTE>(settings, kXbox) ? !Read<BYTE>(driver, kController) : _stricmp(DeviceOf(settings), "Logitech RumblePad 2 USB") != 0;
        const float used = zone.Of(std::fabs(way));
        if(!std::isfinite(way) || used < most || (used == most && !wheel)) return;
        most = used;
        now.wheel = wheel;
        now.way = std::clamp(way, -1.0f, 1.0f);
        now.zone = zone;
        device = DeviceOf(settings);
    });
    if(most < 0) return;
    now.tick = GetTickCount64();
    std::lock_guard guard(lock);
    if(!last.tick || now.wheel != last.wheel || now.zone != last.zone)
        Log("wheel: the %s \"%s\" steers, from %.0f to %.0f %% of its way to a side", now.wheel ? "wheel" : "controller", device, now.zone.dead * 100, now.zone.full * 100);
    now.steering = last.steering;
    now.share = last.share;
    last = now;
}

void __fastcall HookUpdate(BYTE* driver, void*, const double* seconds) {
    if(!ours.empty()) PutBack(driver);
    realUpdate(driver, nullptr, seconds);
    if(looks && Read<BYTE>(driver, kDrives)) Look(driver);
}

} // namespace

bool Stands(float steering, float& wheel) noexcept {
    std::lock_guard guard(lock);
    if(!last.tick || !last.wheel) return false;
    if(GetTickCount64() - last.tick <= kOld) {
        last.steering = steering;
        const float used = last.zone.Of(std::fabs(last.way));
        if(used > 0.2f) last.share += (std::clamp(std::fabs(steering) / used, 0.5f, 1.0f) - last.share) * kLearn;
    }
    // Else GRID reads no controls. In a pause the car stands as it did, and so does the wheel; in a replay it is
    // steered as it was then.
    wheel = std::fabs(steering - last.steering) < kSame ? last.way : last.zone.WayFor(steering / last.share);
    return true;
}

void Install() noexcept {
    const Config& config = GetConfig();
    if(!GetHost().supported) return;
    looks = config.vr && config.stereo && config.wheelRotation;
    ours = Axes(Setting(L"GRID1VR_AXES"));
    if(!looks && ours.empty()) return;
    const build::Site parts[] = {*ForBuild(kState), *ForBuild(kPrepare), *ForBuild(kInputName)};
    if(!build::MatchesAll("driving controls: the player's axes", parts)) return;
    told.resize(ours.size());
    stateOf = reinterpret_cast<StateFn>(parts[0].at);
    prepare = reinterpret_cast<PrepareFn>(parts[1].at);
    inputName = reinterpret_cast<InputNameFn>(parts[2].at);
    SwapSlot(ForBuild(kUpdate), "driving controls: the player's axes", &HookUpdate, &realUpdate);
}

} // namespace grid1vr::wheel_input
