#pragma once
#include <CoreMIDI/CoreMIDI.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>
#include <mach/mach_time.h>

using Byte4 = std::array<UInt8,4>;
constexpr int lengths[] = {0,0,2,3,3,1,2,3,3,3,3,3,2,2,3,1};
struct Encoder {
    UInt8 running=0, cin=0, count=0, data[3]={};
    bool sysex=false;
    void emit(std::vector<Byte4>& packets, int kind) {
        Byte4 p{static_cast<UInt8>(kind),0,0,0};
        memcpy(p.data()+1,data,count);
        packets.push_back(p);
        count=0;
    }
    void feed(UInt8 b, std::vector<Byte4>& packets) {
        if (b>=0xf8) { packets.push_back({15,b,0,0}); return; }
        if (sysex && b==0xf7) {
            data[count++]=b;
            emit(packets,4+count);
            sysex=false;
            return;
        }
        if (b&0x80) {
            count=0;
            sysex=b==0xf0;
            running=b<0xf0 ? b : 0;
            cin=running ? b>>4 : sysex ? 4 : b==0xf2 ? 3 : (b==0xf1 || b==0xf3) ? 2 : 5;
            data[count++]=b;
        } else {
            if (!count && !sysex) {
                if (!running) return;
                cin=running>>4;
                data[count++]=running;
            }
            data[count++]=b;
        }
        if (count==lengths[cin]) emit(packets,cin);
    }
};
