// driving_input.dll: what the launcher's Controls page reads from wheels, pedals, shifters and
// controllers (launcher/Core/Controllers.cs). It only listens, beside every other program. Just the
// force feedback test takes a wheel for itself, for as long as the test runs.
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <xinput.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace {

// As Controllers.cs lays it out.
struct Sample {
    unsigned connected{}, axes{}; // axes: a bit for each the device has
    float values[8]{};            // X, Y, Z, their rotations and two sliders, -1..1; an Xbox controller's sticks and triggers (0..1)
    unsigned char buttons[128]{};
    unsigned hats[4]{};           // hundredths of a degree, 0xFFFFFFFF in the middle
};

struct Range { LONG low = 0, high = 65535; };

// The feedback test's own hold on the wheel.
struct Shake {
    IDirectInputDevice8W* device{};
    IDirectInputEffect* effect{};
    ~Shake() {
        if(effect) { effect->Stop(); effect->Unload(); effect->Release(); }
        if(device) { device->SendForceFeedbackCommand(DISFFC_STOPALL); device->Unacquire(); device->Release(); }
    }
};

struct Device {
    IDirectInputDevice8W* input{};
    GUID instance{};
    std::wstring id, name;
    unsigned axes{};
    Range ranges[8];
    int pad = -1; // an Xbox controller's place, 0..3
    bool wheel{};
    std::unique_ptr<Shake> shake;
    ~Device() {
        shake.reset();
        if(input) { input->Unacquire(); input->Release(); }
    }
};

struct Reader {
    IDirectInput8W* input{};
    HWND window{};
    std::vector<std::unique_ptr<Device>> devices;
    ~Reader() {
        devices.clear();
        if(input) input->Release();
    }
};

// The axes this device has. Their places in DIJOYSTATE2 are asked for, because an object's own offset
// need not be the same (wheels with many functions).
void ReadAxes(Device& device) {
    const DWORD places[8] = {DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ, DIJOFS_SLIDER(0), DIJOFS_SLIDER(1)};
    for(unsigned i = 0; i < 8; ++i) {
        DIDEVICEOBJECTINSTANCEW object{sizeof object};
        if(FAILED(device.input->GetObjectInfo(&object, places[i], DIPH_BYOFFSET)) || !(object.dwType & DIDFT_AXIS)) continue;
        DIPROPRANGE range{{sizeof range, sizeof range.diph, places[i], DIPH_BYOFFSET}, 0, 65535};
        const bool set = SUCCEEDED(device.input->SetProperty(DIPROP_RANGE, &range.diph));
        // Some devices keep their own range.
        if(FAILED(device.input->GetProperty(DIPROP_RANGE, &range.diph))) {
            if(!set) continue;
            range.lMin = 0;
            range.lMax = 65535;
        }
        if(range.lMin >= range.lMax || range.lMin == DIPROPRANGE_NOMIN || range.lMax == DIPROPRANGE_NOMAX) continue;
        device.ranges[i] = {range.lMin, range.lMax};
        device.axes |= 1u << i;
        // The raw movement: dead zone and saturation are the launcher's own settings.
        for(const bool saturation : {false, true}) {
            DIPROPDWORD value{{sizeof value, sizeof value.diph, places[i], DIPH_BYOFFSET}, saturation ? 10000u : 0u};
            device.input->SetProperty(saturation ? DIPROP_SATURATION : DIPROP_DEADZONE, &value.diph);
        }
    }
}

BOOL CALLBACK Found(const DIDEVICEINSTANCEW* info, void* user) {
    auto& reader = *static_cast<Reader*>(user);
    auto device = std::make_unique<Device>();
    if(FAILED(reader.input->CreateDevice(info->guidInstance, &device->input, nullptr))) return DIENUM_CONTINUE;
    // An Xbox controller's second face: XInput below has it, and GRID leaves this one out too.
    DIPROPGUIDANDPATH path{{sizeof path, sizeof path.diph, 0, DIPH_DEVICE}, {}, {}};
    if(SUCCEEDED(device->input->GetProperty(DIPROP_GUIDANDPATH, &path.diph)) && (wcsstr(path.wszPath, L"IG_") || wcsstr(path.wszPath, L"ig_"))) return DIENUM_CONTINUE;
    if(FAILED(device->input->SetDataFormat(&c_dfDIJoystick2)) ||
       FAILED(device->input->SetCooperativeLevel(reader.window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND))) return DIENUM_CONTINUE;
    wchar_t id[40]{};
    StringFromGUID2(info->guidInstance, id, 40);
    device->id = id;
    device->name = info->tszProductName;
    device->instance = info->guidInstance;
    // Many wheels call themselves a joystick; what they can do is push back.
    DIDEVCAPS can{sizeof can};
    device->wheel = GET_DIDEVICE_TYPE(info->dwDevType) == DI8DEVTYPE_DRIVING || (SUCCEEDED(device->input->GetCapabilities(&can)) && (can.dwFlags & DIDC_FORCEFEEDBACK));
    ReadAxes(*device);
    device->input->Acquire();
    reader.devices.push_back(std::move(device));
    return DIENUM_CONTINUE;
}

Device* At(void* reader, unsigned index) {
    if(!reader || index >= static_cast<Reader*>(reader)->devices.size()) return nullptr;
    return static_cast<Reader*>(reader)->devices[index].get();
}

BOOL CALLBACK FirstMotor(const DIDEVICEOBJECTINSTANCEW* object, void* user) {
    *static_cast<DWORD*>(user) = object->dwOfs;
    return DIENUM_STOP;
}

} // namespace

extern "C" {

// The devices connected now. Opened again after a change. Null when Windows gives no access.
__declspec(dllexport) void* ControllersOpen(HWND window) {
    try {
        window = GetAncestor(window, GA_ROOT); // DirectInput wants a top-level window of this program
        DWORD owner = 0;
        if(!window || !GetWindowThreadProcessId(window, &owner) || owner != GetCurrentProcessId()) return nullptr;
        auto reader = std::make_unique<Reader>();
        reader->window = window;
        if(FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&reader->input), nullptr))) return nullptr;
        reader->input->EnumDevices(DI8DEVCLASS_GAMECTRL, Found, reader.get(), DIEDFL_ATTACHEDONLY);
        for(int pad = 0; pad < 4; ++pad) {
            XINPUT_STATE state{};
            if(XInputGetState(pad, &state) != ERROR_SUCCESS) continue;
            auto device = std::make_unique<Device>();
            device->pad = pad;
            device->axes = 0x3F;
            device->id = L"xinput:" + std::to_wstring(pad);
            device->name = L"Xbox controller";
            if(pad > 0) device->name += L" " + std::to_wstring(pad + 1);
            reader->devices.push_back(std::move(device));
        }
        return reader.release();
    } catch(...) { return nullptr; }
}

__declspec(dllexport) void ControllersClose(void* reader) { delete static_cast<Reader*>(reader); }

__declspec(dllexport) unsigned ControllersCount(void* reader) {
    return reader ? unsigned(static_cast<Reader*>(reader)->devices.size()) : 0;
}

// Returns 1, 2 for an Xbox controller, 3 for a wheel, 0 when there is no such device.
__declspec(dllexport) int ControllersName(void* reader, unsigned index, wchar_t* id, unsigned idSize, wchar_t* name, unsigned nameSize) {
    const Device* device = At(reader, index);
    if(!device || !id || !name || wcsncpy_s(id, idSize, device->id.c_str(), _TRUNCATE) || wcsncpy_s(name, nameSize, device->name.c_str(), _TRUNCATE)) return 0;
    return device->pad >= 0 ? 2 : device->wheel ? 3 : 1;
}

__declspec(dllexport) int ControllersRead(void* reader, unsigned index, Sample* sample) {
    if(!sample) return 0;
    *sample = {};
    std::fill(std::begin(sample->hats), std::end(sample->hats), 0xFFFFFFFFu);
    Device* device = At(reader, index);
    if(!device) return 0;
    sample->axes = device->axes;
    if(device->pad >= 0) {
        XINPUT_STATE state{};
        if(XInputGetState(device->pad, &state) != ERROR_SUCCESS) return 0;
        const XINPUT_GAMEPAD& pad = state.Gamepad;
        const auto stick = [](SHORT value) { return std::clamp(value / 32767.0f, -1.0f, 1.0f); };
        // Up is negative, as on a joystick: GRID reads the sticks this way too.
        const float values[6] = {stick(pad.sThumbLX), -stick(pad.sThumbLY), stick(pad.sThumbRX), -stick(pad.sThumbRY), pad.bLeftTrigger / 255.0f, pad.bRightTrigger / 255.0f};
        std::copy(std::begin(values), std::end(values), sample->values);
        for(unsigned i = 0; i < 16; ++i) sample->buttons[i] = (pad.wButtons & (1u << i)) ? 1 : 0;
    } else {
        DIJOYSTATE2 state{};
        if(FAILED(device->input->Poll())) {
            device->input->Acquire(); // for the next time
            return 0;
        }
        if(FAILED(device->input->GetDeviceState(sizeof state, &state))) return 0;
        const LONG values[8] = {state.lX, state.lY, state.lZ, state.lRx, state.lRy, state.lRz, state.rglSlider[0], state.rglSlider[1]};
        for(unsigned i = 0; i < 8; ++i) {
            if(!(device->axes & (1u << i))) continue;
            const Range& range = device->ranges[i];
            sample->values[i] = float(std::clamp((double(values[i]) - range.low) / (double(range.high) - range.low) * 2 - 1, -1.0, 1.0));
        }
        for(unsigned i = 0; i < 128; ++i) sample->buttons[i] = (state.rgbButtons[i] & 0x80) ? 1 : 0;
        std::copy(std::begin(state.rgdwPOV), std::end(state.rgdwPOV), sample->hats);
    }
    sample->connected = 1;
    return 1;
}

// A shake of the wheel or the controller's rumble for the given time; 0 stops it. S_OK, S_FALSE for
// a device without force feedback, or the error of the call that refused it.
__declspec(dllexport) HRESULT ControllersShake(void* reader, unsigned index, unsigned milliseconds) {
    Device* device = At(reader, index);
    if(!device || milliseconds > 5000) return E_INVALIDARG;
    if(device->pad >= 0) {
        XINPUT_VIBRATION motors{};
        if(milliseconds) motors.wLeftMotorSpeed = motors.wRightMotorSpeed = 32768;
        return HRESULT_FROM_WIN32(XInputSetState(device->pad, &motors));
    }
    device->shake.reset();
    if(!milliseconds) return S_OK;
    DIDEVCAPS caps{sizeof caps};
    HRESULT result = device->input->GetCapabilities(&caps);
    if(FAILED(result)) return result;
    if(!(caps.dwFlags & DIDC_FORCEFEEDBACK)) return S_FALSE;
    auto& owner = *static_cast<Reader*>(reader);
    auto shake = std::make_unique<Shake>();
    if(FAILED(result = owner.input->CreateDevice(device->instance, &shake->device, nullptr)) ||
       FAILED(result = shake->device->SetDataFormat(&c_dfDIJoystick2)) ||
       FAILED(result = shake->device->SetCooperativeLevel(owner.window, DISCL_EXCLUSIVE | DISCL_FOREGROUND)) ||
       FAILED(result = shake->device->Acquire())) return result;
    DWORD motor = DIJOFS_X;
    shake->device->EnumObjects(FirstMotor, &motor, DIDFT_AXIS | DIDFT_FFACTUATOR);
    // Drivers differ in what they take: a 10 Hz sine on the reported motor, on the X axis with a
    // direction, or a steady push.
    const struct { const GUID* type; DWORD axis; LONG direction; } shapes[] = {{&GUID_Sine, motor, 0}, {&GUID_Sine, DIJOFS_X, 1}, {&GUID_ConstantForce, DIJOFS_X, 1}};
    DIPERIODIC sine{5000, 0, 0, 100000};
    DICONSTANTFORCE push{3000};
    for(const auto& shape : shapes) {
        const bool constant = shape.type == &GUID_ConstantForce;
        DWORD axis = shape.axis;
        LONG direction = shape.direction;
        DIEFFECT effect{sizeof effect};
        effect.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
        effect.dwDuration = milliseconds * 1000;
        effect.dwGain = DI_FFNOMINALMAX;
        effect.dwTriggerButton = DIEB_NOTRIGGER;
        effect.cAxes = 1;
        effect.rgdwAxes = &axis;
        effect.rglDirection = &direction;
        effect.cbTypeSpecificParams = constant ? sizeof push : sizeof sine;
        effect.lpvTypeSpecificParams = constant ? static_cast<void*>(&push) : static_cast<void*>(&sine);
        result = shake->device->CreateEffect(*shape.type, &effect, &shake->effect, nullptr);
        if(SUCCEEDED(result)) break;
        shake->effect = nullptr;
    }
    if(FAILED(result) || FAILED(result = shake->effect->Start(1, 0))) return result;
    device->shake = std::move(shake);
    return S_OK;
}

} // extern "C"
