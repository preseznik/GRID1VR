#pragma once
#include <windows.h>
#include <xinput.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

// Controller rumble arithmetic (pad_rumble.cpp). The engine and braking effects are the ones DiRT 1 VR
// and the other mods have.
namespace grid1vr::rumble {

// A motor's level at PERCENT of GRID's own. Up to 100: that share of it. Above: 1 - (1 - x)^(PERCENT / 100),
// so weak rumble is about PERCENT / 100 times as strong and strong rumble eases towards full. A motor
// GRID stops stays stopped.
inline WORD Level(WORD own, unsigned percent) {
    const double x = own / 65535.0, by = percent / 100.0;
    return WORD(std::lround((by <= 1 ? x * by : 1 - std::pow(1 - x, by)) * 65535.0));
}

// A motor's level: the stronger of GRID's (after the strength) and the added rumble (0..1).
inline WORD Mixed(WORD own, double extra) {
    return (std::max)(own, WORD(std::clamp(std::lround(extra * 65535.0), 0L, 65535L)));
}

// The player's car now: the engine's speed and its top in rad/s, the gear, throttle and brake 0..1, the
// car's speed and each wheel's rolling speed in m/s.
struct Car {
    float rpm, rpmMax, throttle, brake, speed, wheel[4];
    int gear;
};

// The range the engine turns in: the top is the car's own, idle the lowest seen standing still off the
// throttle with the engine running (13% of the top before that).
struct EngineRange {
    double idle{}, top{};
    void Observe(const Car& car) {
        if(car.rpmMax > 1 && car.rpmMax < 5000) {
            if(top != car.rpmMax) idle = 0; // another car
            top = car.rpmMax;
        }
        if(!(top > 0) || !(car.rpm > 0.05 * top)) return;
        if(std::fabs(car.speed) < 0.5 && car.throttle < 0.05f && (!idle || car.rpm < idle)) idle = car.rpm;
    }
    double Idle() const { return idle ? idle : 0.13 * top; }
    double Max() const { return top; }
};

// The added rumble: the heavy (left) and the light (right) motor, 0..1. engineShare and brakeShare are
// the player's settings (0..1); nowMs drives the pulses.
struct Extra {
    double heavy, light, engine, brake;
    bool locked, spin;
};
inline Extra Compute(const Car& car, double idle, double max, double engineShare, double brakeShare, unsigned long long nowMs) {
    Extra extra{};
    const double speed = std::fabs(double(car.speed)), throttle = std::clamp(double(car.throttle), 0.0, 1.0),
                 brake = std::clamp(double(car.brake), 0.0, 1.0);
    if(engineShare > 0 && max > idle + 1 && car.rpm > 0) {
        const double r = std::clamp((car.rpm - idle) / (max - idle), 0.0, 1.0);
        extra.engine = engineShare * (0.15 + 0.85 * r * r);
        extra.light = extra.engine;
        extra.heavy = 0.6 * extra.engine; // many controllers barely turn the light motor at these levels
        // The limiter: an 8 Hz pulse.
        if(r > 0.97 && throttle > 0.8 && (nowMs / 62) % 2) extra.heavy = (std::max)(extra.heavy, engineShare * 0.35 + 0.2);
        // Wheelspin: on the throttle, a wheel over 40% (and 2 m/s) faster than the car. 15 Hz.
        double fastest = 0;
        for(float wheel : car.wheel) fastest = (std::max)(fastest, std::fabs(double(wheel)));
        if(throttle > 0.5 && fastest > 3 && fastest > 1.4 * speed + 2) {
            const double pulse = engineShare * ((nowMs / 33) % 2 ? 0.9 : 0.4);
            extra.heavy = (std::max)(extra.heavy, pulse);
            extra.light = (std::max)(extra.light, pulse);
            extra.spin = true;
        }
    }
    if(brakeShare > 0 && brake > 0.05 && speed > 1) {
        extra.brake = brakeShare * 0.6 * brake * (std::min)(1.0, speed / 20);
        double slowest = 1e9;
        for(float wheel : car.wheel) slowest = (std::min)(slowest, std::fabs(double(wheel)));
        // A locked wheel: one at under 60% of the car's speed. 12 Hz.
        if(brake > 0.2 && speed > 3 && slowest < 0.6 * speed) {
            extra.locked = true;
            const double pulse = brakeShare * ((nowMs / 40) % 2 ? 1.0 : 0.35);
            extra.brake = (std::max)(extra.brake, pulse);
            extra.light = (std::max)(extra.light, pulse * 0.8);
        }
        extra.heavy = (std::max)(extra.heavy, extra.brake);
    }
    return extra;
}

// A controller is in use when its buttons, triggers or sticks moved in the last 20 s. GRID's own rumble
// is no sign of it: it may go to a controller that lies there while the player drives with a wheel.
constexpr unsigned long long kInUseMs = 20000;
inline bool Moved(const XINPUT_GAMEPAD& pad) {
    return pad.wButtons || pad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD || pad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ||
           std::abs(int(pad.sThumbLX)) > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE || std::abs(int(pad.sThumbLY)) > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE ||
           std::abs(int(pad.sThumbRX)) > XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE || std::abs(int(pad.sThumbRY)) > XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE;
}
inline bool InUse(unsigned long long lastInputMs, unsigned long long nowMs) {
    return lastInputMs && nowMs - lastInputMs < kInUseMs;
}

} // namespace grid1vr::rumble
