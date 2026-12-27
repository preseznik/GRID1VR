#include "common.h"
#include "input_filter.h"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <mmsystem.h>
#include <MinHook.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <share.h>

// Test-only wheels, pedals and shifters (CMake option GRID1VR_TEST_HOOKS, never in a release build).
//
// GRID1VR_TEST_WHEEL=NAME;NAME... gives the game DirectInput controllers with these names, which are not
// there. Each has eight axes, 32 buttons and a D-pad; the first one also has force feedback. A test
// script moves them by writing one line to <log folder>\wheel.state, with a new SEQUENCE each time:
//   "SEQUENCE DEVICE:INPUT=VALUE[@MS] ..."   INPUT: x y z rx ry rz s0 s1 (-1..1), b0..b31 (0 or 1),
//                                            d (the D-pad: -1, or hundredths of a degree)
// What is not named stays as it is; with @MS an axis takes that long to get there. What the game sends
// to the wheel goes to <log folder>\wheel-forces.txt. While the test driver drives (test_driver.cpp), the
// first one's x steers, and the second one's x and y are the throttle and the brake; a wheel that is the only
// one has them itself, as y and z. Windows' own joystick functions, which the mod's shortcut buttons are read
// with, know them as well.
namespace grid1vr::test_driver {
bool Pad(SHORT& stick, BYTE& go, BYTE& slow) noexcept;
}
namespace grid1vr::test_wheel {
namespace {

constexpr unsigned kDevices = 4, kAxes = 8, kButtons = 32, kObjects = kAxes + kButtons + 1;
const char* const kAxisNames[kAxes] = {"x", "y", "z", "rx", "ry", "rz", "s0", "s1"};
const GUID* const kAxisGuids[kAxes] = {&GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis, &GUID_Slider, &GUID_Slider};

struct Axis {
    double from = 0, to = 0;
    ULONGLONG start = 0;
    unsigned long over = 0;
    double At(ULONGLONG now) const { return !over || now >= start + over ? to : from + (to - from) * double(now - start) / over; }
};
struct Inputs {
    Axis axes[kAxes];
    bool buttons[kButtons]{};
    long pad = -1;
};

std::mutex lock;
wchar_t statePath[MAX_PATH]{};
char names[kDevices][64]{};
unsigned count = 0;
Inputs inputs[kDevices];
ULONGLONG lastRead = 0;
long lastSequence = -1;
FILE* forces{};
unsigned forceLines = 0;

void ReadScript() {
    const ULONGLONG now = GetTickCount64();
    if(now - lastRead < 15) return;
    lastRead = now;
    FILE* file{};
    if(_wfopen_s(&file, statePath, L"rb") || !file) return;
    char text[512]{};
    const size_t length = fread(text, 1, sizeof text - 1, file);
    fclose(file);
    text[length] = 0;
    char* next{};
    const char* token = strtok_s(text, " \r\n\t", &next);
    const long sequence = token ? atol(token) : lastSequence;
    if(sequence == lastSequence) return;
    lastSequence = sequence;
    while((token = strtok_s(nullptr, " \r\n\t", &next)) != nullptr) {
        unsigned device = 0;
        char input[8]{};
        double value = 0;
        unsigned long over = 0;
        if(sscanf_s(token, "%u:%7[a-z0-9]=%lf@%lu", &device, input, unsigned(sizeof input), &value, &over) < 3 || device >= count) {
            Log("test wheel: not understood: %s", token);
            continue;
        }
        Inputs& own = inputs[device];
        if(input[0] == 'd') own.pad = long(value);
        else if(input[0] == 'b') { if(const unsigned button = unsigned(atoi(input + 1)); button < kButtons) own.buttons[button] = value != 0; }
        else for(unsigned i = 0; i < kAxes; ++i)
            if(!strcmp(input, kAxisNames[i])) own.axes[i] = {own.axes[i].At(now), value, now, over};
    }
}

// Where an axis stands, -1 to 1: by the script, or by the test driver's hands and feet.
double Stands(unsigned device, unsigned axis) {
    SHORT stick;
    BYTE go, slow;
    const bool steers = device == 0 && axis == 0;
    const int pedal = count > 1 ? (device == 1 && axis < 2 ? int(axis) : -1) : axis == 1 || axis == 2 ? int(axis) - 1 : -1;
    if((steers || pedal >= 0) && test_driver::Pad(stick, go, slow)) return steers ? std::clamp(stick / 32000.0, -1.0, 1.0) : 1 - 2 * (pedal ? slow : go) / 255.0;
    return inputs[device].axes[axis].At(GetTickCount64());
}

GUID InstanceOf(unsigned device) { return {0x47524431, 0x5652, 0x5445, {0x53, 0x54, 0x57, 0x48, 0x45, 0x45, 0x4c, BYTE(device)}}; }
GUID ProductOf(unsigned device) { return {0x7E570000u + 0x0EB7 + device, 0, 0, {0, 0, 'P', 'I', 'D', 'V', 'I', 'D'}}; }

// As DirectInput does it: a structure that doesn't say one of the sizes it can have is refused, not written to
// (GRID asks a controller for its name with a size it never set, and doesn't look at the answer).
template <class New, class Old> bool Sized(const New& out) { return out.dwSize == sizeof(New) || out.dwSize == sizeof(Old); }

void Describe(unsigned device, DIDEVICEINSTANCEA& out) {
    const DWORD size = out.dwSize;
    memset(&out, 0, size);
    out.dwSize = size;
    out.guidInstance = InstanceOf(device);
    out.guidProduct = ProductOf(device);
    out.dwDevType = DI8DEVTYPE_DRIVING | (DI8DEVTYPEDRIVING_THREEPEDALS << 8) | DIDEVTYPE_HID;
    strcpy_s(out.tszInstanceName, names[device]);
    strcpy_s(out.tszProductName, names[device]);
}

struct Object {
    const GUID* guid;
    DWORD type, offset;
};
Object ObjectAt(unsigned i, bool forceFeedback) {
    if(i < kAxes) return {kAxisGuids[i], DWORD(DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE(i) | (i == 0 && forceFeedback ? DIDFT_FFACTUATOR : 0)), i * 4};
    if(i < kAxes + kButtons) return {&GUID_Button, DWORD(DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(i - kAxes)), 48 + i - kAxes};
    return {&GUID_POV, DWORD(DIDFT_POV | DIDFT_MAKEINSTANCE(0)), 32};
}

const char* EffectName(const GUID& guid) {
    return guid == GUID_ConstantForce ? "constant" : guid == GUID_Sine ? "sine" : guid == GUID_Square ? "square" : guid == GUID_Triangle ? "triangle"
         : guid == GUID_Spring ? "spring" : guid == GUID_Damper ? "damper" : guid == GUID_Friction ? "friction" : guid == GUID_Inertia ? "inertia"
         : guid == GUID_SawtoothUp || guid == GUID_SawtoothDown ? "sawtooth" : guid == GUID_RampForce ? "ramp" : "other";
}

void Sent(const char* text) {
    if(!forces || forceLines > 200000) return;
    ++forceLines;
    fprintf(forces, "%llu %s\n", GetTickCount64(), text);
    if(forceLines % 64 == 0) fflush(forces);
}

struct Effect final : IDirectInputEffect {
    LONG references = 1;
    GUID guid;
    unsigned number;
    explicit Effect(const GUID& id) : guid(id) { static unsigned made = 0; number = ++made; }

    void Tell(const char* what, const DIEFFECT* e, DWORD flags) {
        char text[160];
        int length = sprintf_s(text, "%s %u %s", EffectName(guid), number, what);
        if(e && (flags & DIEP_GAIN)) length += sprintf_s(text + length, sizeof text - length, " gain %lu", e->dwGain);
        if(e && (flags & DIEP_TYPESPECIFICPARAMS) && e->lpvTypeSpecificParams) {
            if(guid == GUID_ConstantForce) length += sprintf_s(text + length, sizeof text - length, " force %ld", static_cast<DICONSTANTFORCE*>(e->lpvTypeSpecificParams)->lMagnitude);
            else if(guid == GUID_Spring || guid == GUID_Damper || guid == GUID_Friction || guid == GUID_Inertia) {
                const auto& c = *static_cast<DICONDITION*>(e->lpvTypeSpecificParams);
                length += sprintf_s(text + length, sizeof text - length, " coefficient %ld saturation %lu", c.lPositiveCoefficient, c.dwPositiveSaturation);
            } else if(e->cbTypeSpecificParams == sizeof(DIPERIODIC)) {
                const auto& p = *static_cast<DIPERIODIC*>(e->lpvTypeSpecificParams);
                length += sprintf_s(text + length, sizeof text - length, " magnitude %lu period %lu", p.dwMagnitude, p.dwPeriod);
            }
        }
        std::lock_guard guard(lock);
        Sent(text);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if(!out) return E_POINTER;
        *out = nullptr;
        if(id != IID_IUnknown && id != IID_IDirectInputEffect) return E_NOINTERFACE;
        AddRef();
        *out = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&references)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&references);
        if(!left) delete this;
        return ULONG(left);
    }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetEffectGuid(GUID* out) override { *out = guid; return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetParameters(DIEFFECT*, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetParameters(const DIEFFECT* e, DWORD flags) override { Tell(flags & DIEP_START ? "sets and starts" : "sets", e, flags); return DI_OK; }
    HRESULT STDMETHODCALLTYPE Start(DWORD, DWORD) override { Tell("starts", nullptr, 0); return DI_OK; }
    HRESULT STDMETHODCALLTYPE Stop() override { Tell("stops", nullptr, 0); return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetEffectStatus(DWORD* status) override { *status = DIEGES_PLAYING; return DI_OK; }
    HRESULT STDMETHODCALLTYPE Download() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Unload() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Escape(DIEFFESCAPE*) override { return DIERR_UNSUPPORTED; }
};

struct Device final : IDirectInputDevice8A {
    LONG references = 1;
    const unsigned index;
    struct Place { DWORD offset; int object; DWORD type; };
    Place places[256]{};
    unsigned placeCount = 0;
    LONG low[kAxes], high[kAxes];

    explicit Device(unsigned device) : index(device) {
        for(unsigned i = 0; i < kAxes; ++i) { low[i] = 0; high[i] = 65535; }
    }
    bool Forces() const { return index == 0; }
    LONG Value(unsigned axis) const { return low[axis] + LONG((Stands(index, axis) + 1) / 2 * (double(high[axis]) - low[axis]) + 0.5); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if(!out) return E_POINTER;
        *out = nullptr;
        if(id != IID_IUnknown && id != IID_IDirectInputDevice8A) return E_NOINTERFACE;
        AddRef();
        *out = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&references)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&references);
        if(!left) delete this;
        return ULONG(left);
    }
    HRESULT STDMETHODCALLTYPE GetCapabilities(DIDEVCAPS* caps) override {
        if(!caps) return E_POINTER;
        if(!Sized<DIDEVCAPS, DIDEVCAPS_DX3>(*caps)) return DIERR_INVALIDPARAM;
        const DWORD size = caps->dwSize;
        memset(caps, 0, size);
        caps->dwSize = size;
        caps->dwFlags = DIDC_ATTACHED | DIDC_EMULATED | (Forces() ? DIDC_FORCEFEEDBACK : 0);
        caps->dwDevType = DI8DEVTYPE_DRIVING | (DI8DEVTYPEDRIVING_THREEPEDALS << 8) | DIDEVTYPE_HID;
        caps->dwAxes = kAxes;
        caps->dwButtons = kButtons;
        caps->dwPOVs = 1;
        return DI_OK;
    }
    static void Fill(unsigned i, const Object& object, DIDEVICEOBJECTINSTANCEA& out) {
        const DWORD size = out.dwSize;
        memset(&out, 0, size);
        out.dwSize = size;
        out.guidType = *object.guid;
        out.dwOfs = object.offset;
        out.dwType = object.type;
        out.dwFlags = i < kAxes ? DIDOI_ASPECTPOSITION | (object.type & DIDFT_FFACTUATOR ? DIDOI_FFACTUATOR : 0) : 0;
        if(i < kAxes) sprintf_s(out.tszName, "%s axis", kAxisNames[i]);
        else if(i < kAxes + kButtons) sprintf_s(out.tszName, "Button %u", i - kAxes);
        else strcpy_s(out.tszName, "Hat Switch");
    }
    HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA callback, void* context, DWORD flags) override {
        for(unsigned i = 0; i < kObjects; ++i) {
            const Object object = ObjectAt(i, Forces());
            if(flags != DIDFT_ALL && !(object.type & flags & 0xFF) && !(object.type & flags & DIDFT_FFACTUATOR)) continue;
            DIDEVICEOBJECTINSTANCEA instance{};
            instance.dwSize = sizeof instance;
            Fill(i, object, instance);
            if(callback(&instance, context) == DIENUM_STOP) break;
        }
        return DI_OK;
    }
    // The axis a property is about: -1 all of them, -2 none.
    int AxisOf(const DIPROPHEADER& header) const {
        if(header.dwHow == DIPH_DEVICE) return -1;
        if(header.dwHow == DIPH_BYID) {
            for(unsigned i = 0; i < kAxes; ++i) if(DIDFT_GETINSTANCE(header.dwObj) == i && (header.dwObj & DIDFT_AXIS)) return int(i);
        } else if(header.dwHow == DIPH_BYOFFSET) {
            for(unsigned i = 0; i < placeCount; ++i) if(places[i].offset == header.dwObj && places[i].object >= 0 && places[i].object < int(kAxes)) return places[i].object;
        }
        return -2;
    }
    HRESULT STDMETHODCALLTYPE GetProperty(REFGUID property, DIPROPHEADER* header) override {
        if(!header) return E_POINTER;
        const auto is = [&](const GUID& known) { return &property == &known; };
        if(is(DIPROP_RANGE)) {
            const int axis = AxisOf(*header);
            if(axis == -2) return DIERR_OBJECTNOTFOUND;
            auto& range = *reinterpret_cast<DIPROPRANGE*>(header);
            range.lMin = low[axis < 0 ? 0 : axis];
            range.lMax = high[axis < 0 ? 0 : axis];
            return DI_OK;
        }
        if(is(DIPROP_PRODUCTNAME) || is(DIPROP_INSTANCENAME)) {
            auto& text = *reinterpret_cast<DIPROPSTRING*>(header);
            MultiByteToWideChar(CP_ACP, 0, names[index], -1, text.wsz, int(std::size(text.wsz)));
            return DI_OK;
        }
        auto& word = *reinterpret_cast<DIPROPDWORD*>(header);
        if(is(DIPROP_VIDPID)) word.dwData = ProductOf(index).Data1;
        else if(is(DIPROP_FFGAIN)) word.dwData = DI_FFNOMINALMAX;
        else if(is(DIPROP_JOYSTICKID)) word.dwData = index;
        else if(is(DIPROP_DEADZONE) || is(DIPROP_BUFFERSIZE) || is(DIPROP_AUTOCENTER) || is(DIPROP_AXISMODE) || is(DIPROP_FFLOAD)) word.dwData = 0;
        else if(is(DIPROP_SATURATION)) word.dwData = 10000;
        else return DIERR_UNSUPPORTED;
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE SetProperty(REFGUID property, const DIPROPHEADER* header) override {
        if(!header) return E_POINTER;
        if(&property != &DIPROP_RANGE) return DI_OK;
        const int axis = AxisOf(*header);
        if(axis == -2) return DIERR_OBJECTNOTFOUND;
        const auto& range = *reinterpret_cast<const DIPROPRANGE*>(header);
        for(unsigned i = 0; i < kAxes; ++i)
            if(axis < 0 || axis == int(i)) { low[i] = range.lMin; high[i] = range.lMax; }
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE Acquire() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Unacquire() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD size, void* data) override {
        if(!data) return E_POINTER;
        std::lock_guard guard(lock);
        ReadScript();
        auto* out = static_cast<BYTE*>(data);
        memset(out, 0, size);
        for(unsigned i = 0; i < placeCount; ++i) {
            const Place& place = places[i];
            const bool button = (place.type & DIDFT_BUTTON) != 0;
            if(place.offset + (button ? 1 : 4) > size) continue;
            if(place.object < 0) {
                if(place.type & DIDFT_POV) memset(out + place.offset, 0xFF, 4);
            } else if(place.object < int(kAxes)) {
                const LONG value = Value(unsigned(place.object));
                memcpy(out + place.offset, &value, 4);
            } else if(place.object < int(kAxes + kButtons)) out[place.offset] = inputs[index].buttons[place.object - kAxes] ? 0x80 : 0;
            else memcpy(out + place.offset, &inputs[index].pad, 4);
        }
        input::FilterWheel(size, data); // as for the real ones
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, DIDEVICEOBJECTDATA*, DWORD* events, DWORD) override {
        if(events) *events = 0;
        static bool told = false;
        if(!told) { told = true; Log("test wheel: the game asks for events, which the test wheel does not send"); }
        return DI_OK;
    }
    // The game's places for our axes, buttons and D-pad, matched the way DirectInput does it.
    HRESULT STDMETHODCALLTYPE SetDataFormat(const DIDATAFORMAT* format) override {
        if(!format) return E_POINTER;
        bool used[kObjects]{};
        placeCount = 0;
        for(DWORD i = 0; i < format->dwNumObjs && placeCount < std::size(places); ++i) {
            const DIOBJECTDATAFORMAT& wanted = *reinterpret_cast<const DIOBJECTDATAFORMAT*>(reinterpret_cast<const BYTE*>(format->rgodf) + i * format->dwObjSize);
            const DWORD instance = wanted.dwType & DIDFT_ANYINSTANCE;
            int found = -1;
            for(unsigned o = 0; o < kObjects && found < 0; ++o) {
                const Object object = ObjectAt(o, Forces());
                if(used[o] || !(wanted.dwType & object.type & 0xFF) || (wanted.pguid && *wanted.pguid != *object.guid)) continue;
                if(instance != DIDFT_ANYINSTANCE && instance != (object.type & DIDFT_ANYINSTANCE)) continue;
                found = int(o);
            }
            if(found >= 0) used[found] = true;
            places[placeCount++] = {wanted.dwOfs, found, wanted.dwType};
        }
        Log("test wheel: \"%s\" is read in %lu bytes, %lu places", names[index], format->dwDataSize, format->dwNumObjs);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return DI_POLLEDDEVICE; }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetObjectInfo(DIDEVICEOBJECTINSTANCEA* out, DWORD object, DWORD how) override {
        if(!out) return E_POINTER;
        if(!Sized<DIDEVICEOBJECTINSTANCEA, DIDEVICEOBJECTINSTANCE_DX3A>(*out)) return DIERR_INVALIDPARAM;
        for(unsigned i = 0; i < kObjects; ++i) {
            const Object own = ObjectAt(i, Forces());
            bool same = how == DIPH_BYID && (own.type & 0x00FFFFFF) == (object & 0x00FFFFFF);
            if(how == DIPH_BYOFFSET)
                for(unsigned p = 0; p < placeCount && !same; ++p) same = places[p].object == int(i) && places[p].offset == object;
            if(!same) continue;
            Fill(i, own, *out);
            return DI_OK;
        }
        return DIERR_OBJECTNOTFOUND;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceInfo(DIDEVICEINSTANCEA* out) override {
        if(!out) return E_POINTER;
        if(!Sized<DIDEVICEINSTANCEA, DIDEVICEINSTANCE_DX3A>(*out)) return DIERR_INVALIDPARAM;
        Describe(index, *out);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID guid, const DIEFFECT* effect, IDirectInputEffect** out, IUnknown*) override {
        if(!out) return E_POINTER;
        *out = nullptr;
        if(!Forces()) return DIERR_UNSUPPORTED;
        auto* made = new Effect(guid);
        made->Tell("made", effect, effect ? DIEP_ALLPARAMS : 0);
        *out = made;
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKA callback, void* context, DWORD type) override {
        if(!Forces()) return DI_OK;
        static const struct { const GUID* guid; DWORD type; } all[] = {{&GUID_ConstantForce, DIEFT_CONSTANTFORCE}, {&GUID_Sine, DIEFT_PERIODIC}, {&GUID_Square, DIEFT_PERIODIC},
            {&GUID_Triangle, DIEFT_PERIODIC}, {&GUID_Spring, DIEFT_CONDITION}, {&GUID_Damper, DIEFT_CONDITION}, {&GUID_Friction, DIEFT_CONDITION}};
        for(const auto& one : all) {
            if(DIEFT_GETTYPE(type) && DIEFT_GETTYPE(type) != one.type) continue;
            DIEFFECTINFOA info{};
            Info(*one.guid, one.type, info);
            if(callback(&info, context) == DIENUM_STOP) break;
        }
        return DI_OK;
    }
    static void Info(const GUID& guid, DWORD type, DIEFFECTINFOA& out) {
        out.dwSize = sizeof out;
        out.guid = guid;
        out.dwEffType = type | DIEFT_FFATTACK | DIEFT_FFFADE | DIEFT_SATURATION | DIEFT_DEADBAND;
        out.dwStaticParams = out.dwDynamicParams = DIEP_ALLPARAMS;
        strcpy_s(out.tszName, EffectName(guid));
    }
    HRESULT STDMETHODCALLTYPE GetEffectInfo(DIEFFECTINFOA* out, REFGUID guid) override {
        if(!out) return E_POINTER;
        const char* name = EffectName(guid);
        if(!Forces() || !strcmp(name, "other")) return DIERR_DEVICENOTREG;
        Info(guid, guid == GUID_ConstantForce ? DIEFT_CONSTANTFORCE : guid == GUID_Spring || guid == GUID_Damper || guid == GUID_Friction || guid == GUID_Inertia ? DIEFT_CONDITION : DIEFT_PERIODIC, *out);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE GetForceFeedbackState(DWORD* state) override {
        if(!state) return E_POINTER;
        *state = DIGFFS_POWERON | DIGFFS_ACTUATORSON | DIGFFS_EMPTY;
        return Forces() ? DI_OK : DIERR_UNSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD command) override {
        if(!Forces()) return DIERR_UNSUPPORTED;
        char text[48];
        sprintf_s(text, "device command %lu", command);
        std::lock_guard guard(lock);
        Sent(text);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK, void*, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Escape(DIEFFESCAPE*) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE Poll() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD, const DIDEVICEOBJECTDATA*, DWORD*, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumEffectsInFile(LPCSTR, LPDIENUMEFFECTSINFILECALLBACK, void*, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE WriteEffectToFile(LPCSTR, DWORD, DIFILEEFFECT*, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE BuildActionMap(DIACTIONFORMATA*, LPCSTR, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetActionMap(DIACTIONFORMATA*, LPCSTR, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetImageInfo(DIDEVICEIMAGEINFOHEADERA*) override { return DIERR_UNSUPPORTED; }
};

using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInput8A*, REFGUID, IDirectInputDevice8A**, IUnknown*);
using EnumDevicesFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInput8A*, DWORD, LPDIENUMDEVICESCALLBACKA, void*, DWORD);
using DeviceStatusFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInput8A*, REFGUID);
CreateDeviceFn realCreateDevice{};
EnumDevicesFn realEnumDevices{};
DeviceStatusFn realDeviceStatus{};

int Known(REFGUID guid) {
    for(unsigned i = 0; i < count; ++i) if(guid == InstanceOf(i) || guid == ProductOf(i)) return int(i);
    return -1;
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirectInput8A* self, REFGUID guid, IDirectInputDevice8A** out, IUnknown* outer) {
    const int device = Known(guid);
    if(device < 0) return realCreateDevice(self, guid, out, outer);
    if(!out) return E_POINTER;
    *out = new Device(unsigned(device));
    Log("test wheel: the game opens \"%s\"", names[device]);
    return DI_OK;
}

struct Asked {
    LPDIENUMDEVICESCALLBACKA callback;
    void* context;
    bool stopped;
};
BOOL CALLBACK PassOn(const DIDEVICEINSTANCEA* device, void* context) {
    auto& asked = *static_cast<Asked*>(context);
    const BOOL more = asked.callback(device, asked.context);
    asked.stopped = more == DIENUM_STOP;
    return more;
}

HRESULT STDMETHODCALLTYPE HookEnumDevices(IDirectInput8A* self, DWORD type, LPDIENUMDEVICESCALLBACKA callback, void* context, DWORD flags) {
    if(!callback) return realEnumDevices(self, type, callback, context, flags);
    Asked asked{callback, context, false};
    const HRESULT hr = realEnumDevices(self, type, &PassOn, &asked, flags);
    if(FAILED(hr) || (type != DI8DEVCLASS_ALL && type != DI8DEVCLASS_GAMECTRL && type != DI8DEVTYPE_DRIVING)) return hr;
    for(unsigned i = 0; i < count && !asked.stopped; ++i) {
        if((flags & DIEDFL_FORCEFEEDBACK) && i) break;
        DIDEVICEINSTANCEA instance{};
        instance.dwSize = sizeof instance;
        Describe(i, instance);
        PassOn(&instance, &asked);
    }
    static unsigned logged = 0;
    if(logged++ < 4) Log("test wheel: the game lists its controllers (kind %lu, flags %lx): %u more", type, flags, count);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookDeviceStatus(IDirectInput8A* self, REFGUID guid) { return Known(guid) >= 0 ? DI_OK : realDeviceStatus(self, guid); }

// ---- the same controllers for Windows' joystick functions, after the real ones ----
constexpr UINT kFirstJoystick = 8;
using JoyCountFn = UINT(WINAPI*)();
using JoyCapsFn = MMRESULT(WINAPI*)(UINT_PTR, JOYCAPSW*, UINT);
using JoyPositionFn = MMRESULT(WINAPI*)(UINT, JOYINFOEX*);
JoyCountFn realJoyCount{};
JoyCapsFn realJoyCaps{};
JoyPositionFn realJoyPosition{};

UINT WINAPI HookJoyCount() { return (std::max)(realJoyCount(), kFirstJoystick + count); }
MMRESULT WINAPI HookJoyCaps(UINT_PTR id, JOYCAPSW* caps, UINT size) {
    if(id < kFirstJoystick || id >= kFirstJoystick + count) return realJoyCaps(id, caps, size);
    if(!caps || size < sizeof *caps) return JOYERR_PARMS;
    memset(caps, 0, sizeof *caps);
    wcscpy_s(caps->szPname, L"Microsoft PC-joystick driver"); // as Windows names most of them, whatever they are
    caps->wNumButtons = caps->wMaxButtons = kButtons;
    return JOYERR_NOERROR;
}
MMRESULT WINAPI HookJoyPosition(UINT id, JOYINFOEX* info) {
    if(id < kFirstJoystick || id >= kFirstJoystick + count) return realJoyPosition(id, info);
    if(!info) return JOYERR_PARMS;
    std::lock_guard guard(lock);
    ReadScript();
    const unsigned device = id - kFirstJoystick;
    DWORD* const places[] = {&info->dwXpos, &info->dwYpos, &info->dwZpos, &info->dwUpos, &info->dwVpos, &info->dwRpos}; // x y z rx ry rz
    for(unsigned i = 0; i < _countof(places); ++i) *places[i] = DWORD((Stands(device, i) + 1) * 32767.5);
    info->dwPOV = inputs[device].pad < 0 ? DWORD(JOY_POVCENTERED) : DWORD(inputs[device].pad);
    info->dwButtons = 0;
    for(unsigned i = 0; i < kButtons; ++i)
        if(inputs[device].buttons[i]) info->dwButtons |= 1u << i;
    return JOYERR_NOERROR;
}

template <class F> MH_STATUS Take(HMODULE module, const char* name, F hook, F& real) {
    void* function = module ? reinterpret_cast<void*>(GetProcAddress(module, name)) : nullptr;
    if(!function) return MH_ERROR_FUNCTION_NOT_FOUND;
    const MH_STATUS made = MH_CreateHook(function, reinterpret_cast<void*>(hook), reinterpret_cast<void**>(&real));
    return made == MH_OK ? MH_EnableHook(function) : made;
}

} // namespace

bool Present() noexcept { return count > 0; }

void Install() noexcept {
    char list[256]{};
    if(!GetEnvironmentVariableA("GRID1VR_TEST_WHEEL", list, sizeof list) || !list[0]) return;
    char* next{};
    for(char* name = strtok_s(list, ";", &next); name && count < kDevices; name = strtok_s(nullptr, ";", &next)) strncpy_s(names[count++], name, _TRUNCATE);
    // Pedals are up at the top end of their axes, as most are.
    for(unsigned i = 1; i < count; ++i)
        for(unsigned a = 0; a < 3; ++a) inputs[i].axes[a].to = 1;
    if(count == 1) inputs[0].axes[1].to = inputs[0].axes[2].to = 1;
    swprintf_s(statePath, L"%s\\wheel.state", GetConfig().logDir);
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\wheel-forces.txt", GetConfig().logDir);
    forces = _wfsopen(path, L"w", _SH_DENYNO);
    HMODULE dinput = GetModuleHandleW(L"dinput8.dll");
    if(!dinput) dinput = LoadLibraryW(L"dinput8.dll");
    using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
    const auto create = dinput ? reinterpret_cast<CreateFn>(GetProcAddress(dinput, "DirectInput8Create")) : nullptr;
    IDirectInput8A* direct{}; // stays alive: every IDirectInput8A shares its functions
    if(!create || FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A, reinterpret_cast<void**>(&direct), nullptr))) {
        Log("test wheel: no DirectInput");
        return;
    }
    void** vtable = *reinterpret_cast<void***>(direct);
    MH_STATUS a = MH_CreateHook(vtable[3], reinterpret_cast<void*>(&HookCreateDevice), reinterpret_cast<void**>(&realCreateDevice));
    MH_STATUS b = MH_CreateHook(vtable[4], reinterpret_cast<void*>(&HookEnumDevices), reinterpret_cast<void**>(&realEnumDevices));
    MH_STATUS c = MH_CreateHook(vtable[5], reinterpret_cast<void*>(&HookDeviceStatus), reinterpret_cast<void**>(&realDeviceStatus));
    if(a == MH_OK) a = MH_EnableHook(vtable[3]);
    if(b == MH_OK) b = MH_EnableHook(vtable[4]);
    if(c == MH_OK) c = MH_EnableHook(vtable[5]);
    Log("test wheel: %u controllers (CreateDevice %s, EnumDevices %s, GetDeviceStatus %s); driven by %ls", count, MH_StatusToString(a), MH_StatusToString(b), MH_StatusToString(c), statePath);
    HMODULE winmm = GetModuleHandleW(L"winmm.dll");
    a = Take(winmm, "joyGetNumDevs", &HookJoyCount, realJoyCount);
    b = Take(winmm, "joyGetDevCapsW", &HookJoyCaps, realJoyCaps);
    c = Take(winmm, "joyGetPosEx", &HookJoyPosition, realJoyPosition);
    Log("test wheel: Windows' joysticks: %s, %s, %s", MH_StatusToString(a), MH_StatusToString(b), MH_StatusToString(c));
    Log("test wheel: now is %llu in wheel-forces.txt", GetTickCount64());
}

} // namespace grid1vr::test_wheel
