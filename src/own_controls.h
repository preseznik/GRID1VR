#pragma once
#include <cstring>

// The launcher's driving controls as a whole scheme, for what GRID's own files cannot do (own_controls.cpp).
namespace grid1vr::own_controls {

void Install() noexcept; // when GRID's code is ready

// What GRID's save has of the controls: the player's own scheme as XML, ended by a zero, and the name of
// the scheme in use.
struct Record {
    char scheme[0x4400];
    char name[0x20];
};
inline constexpr char kOwnScheme[] = "customScheme"; // the name of the player's own

// The part of GRID's file object that its controls are written and read with; both return 0 when it went well.
struct File {
    virtual void* Unused() = 0;
    virtual int Write(const void* data, unsigned size) = 0;
    virtual int Read(void* data, unsigned size) = 0;
};

// A record in the place of such a file.
struct InMemory final : File {
    explicit InMemory(Record& r) : record(reinterpret_cast<char*>(&r)) {}
    void* Unused() override { return nullptr; }
    int Write(const void* data, unsigned size) override {
        if(size > sizeof(Record) - at) return 1;
        memcpy(record + at, data, size);
        at += size;
        return 0;
    }
    int Read(void* data, unsigned size) override {
        if(size > sizeof(Record) - at) return 1;
        memcpy(data, record + at, size);
        at += size;
        return 0;
    }
    char* record;
    unsigned at = 0;
};

// The three functions GRID keeps its controls in the save with, and what is made of them. The launcher's
// scheme goes to GRID the way the save's does, each time after GRID has loaded the player's or gone back to
// its defaults. `theirs` is what GRID had then, and that is what goes into the save as long as the launcher's
// scheme is in use: nothing of the launcher's gets there, and a change made to it in GRID's options is gone
// with the session.
struct Schemes {
    using SaveFn = int(__fastcall*)(void* controls, void* edx, File* file);
    using LoadFn = int(__fastcall*)(void* controls, void* edx, File* file);
    using ResetFn = int(__fastcall*)(void* controls, void* edx);
    SaveFn save{};
    LoadFn load{};
    ResetFn reset{};
    Record ours{}, theirs{};
    bool inUse = false;

    int Load(void* controls, File* file) {
        const int result = load(controls, nullptr, file);
        TakeOurs(controls);
        return result;
    }
    int Reset(void* controls) {
        const int result = reset(controls, nullptr);
        TakeOurs(controls);
        return result;
    }
    int Save(void* controls, File* file) {
        if(!inUse) return save(controls, nullptr, file);
        const int error = file->Write(theirs.scheme, sizeof theirs.scheme);
        return error ? error : file->Write(theirs.name, sizeof theirs.name);
    }

private:
    void TakeOurs(void* controls) {
        inUse = false;
        memset(&theirs, 0, sizeof theirs);
        InMemory theirFile(theirs), ourFile(ours);
        if(save(controls, nullptr, &theirFile) != 0 || theirFile.at != sizeof theirs) return;
        inUse = load(controls, nullptr, &ourFile) == 0 && ourFile.at == sizeof ours;
        if(inUse) return;
        InMemory back(theirs);
        load(controls, nullptr, &back);
    }
};

} // namespace grid1vr::own_controls
