#include "midi.hpp"
#include <CoreMIDI/MIDIDriver.h>
#include <cassert>
#include <unistd.h>
int main() {
    Encoder encoder;
    std::vector<Byte4> events;
    for (UInt8 b : {0x90,60,100,61,0,0xf0,1,0xf8,2,3,0xf7,0xc0,4})
        encoder.feed(b, events);
    const std::vector<Byte4> expected{{9,0x90,60,100},{9,0x90,61,0},{15,0xf8,0,0},
                                     {4,0xf0,1,2},{6,3,0xf7,0},{12,0xc0,4,0}};
    assert(events == expected);
    for (int n : {0, 1, 2, 3, 65537}) {
        events.clear();
        std::vector<UInt8> bytes{0xf0};
        for (int i = 0; i < n; ++i) bytes.push_back(i & 127);
        bytes.push_back(0xf7);
        for (auto b : bytes) encoder.feed(b, events);
        std::vector<UInt8> decoded;
        for (auto& p : events) decoded.insert(decoded.end(), p.begin()+1, p.begin()+1+lengths[p[0]]);
        assert(bytes == decoded);
    }
    auto url = CFURLCreateWithFileSystemPath(nullptr, CFSTR("Fantom-X.plugin"), kCFURLPOSIXPathStyle, true);
    auto plugin = CFPlugInCreate(nullptr, url);
    assert(plugin);
    auto factories = CFPlugInFindFactoriesForPlugInTypeInPlugIn(kMIDIDriverTypeID, plugin);
    assert(factories && CFArrayGetCount(factories) == 1);
    auto id = (CFUUIDRef)CFArrayGetValueAtIndex(factories, 0);
    auto self = (MIDIDriverRef)CFPlugInInstanceCreate(nullptr, id, kMIDIDriverTypeID);
    assert(self);
    void *result = nullptr;
    assert((*self)->QueryInterface(self, CFUUIDGetUUIDBytes(kMIDIDriverInterface2ID), &result) == S_OK);
    assert(result == self);
    (*self)->Release(self);
    MIDIDeviceListRef list = 0;
    for (int i = 0; i < 2; ++i) {
        assert((*self)->Start(self, list) == 0);
        usleep(150000);
        assert((*self)->Flush(self, 0, nullptr, nullptr) == 0);
        assert((*self)->Stop(self) == 0);
    }
    assert((*self)->Release(self) == 0);
    CFRelease(factories);
    CFRelease(plugin);
    CFRelease(url);
    puts("MIDI encoding, CFPlugIn discovery, interface negotiation and two start/stop cycles passed.");
}
