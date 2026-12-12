#include <CoreServices/CoreServices.h>
#include "midi.hpp"
#include <CoreMIDI/MIDIDriver.h>
#include <libusb.h>
#include <os/log.h>
#include <thread>
#include <condition_variable>
#include <queue>
#include <algorithm>

struct Pipe {
    int address = 0, type = 0, size = 0;
};

struct USB {
    libusb_device_handle *handle = nullptr;
    Pipe input, output;
    bool claimed = false;

    ~USB() {
        if (claimed) libusb_release_interface(handle, 0);
        if (handle) libusb_close(handle);
    }

    int open(libusb_context *ctx) {
        handle = libusb_open_device_with_vid_pid(ctx, 0x0582, 0x006d);
        if (!handle) return LIBUSB_ERROR_NO_DEVICE;
        auto dev = libusb_get_device(handle);
        libusb_config_descriptor *config = nullptr;
        int rc = libusb_get_active_config_descriptor(dev, &config);
        if (rc == LIBUSB_ERROR_NOT_FOUND) {
            libusb_device_descriptor info{};
            rc = libusb_get_device_descriptor(dev, &info);
            if (rc) return rc;
            if (info.bNumConfigurations != 1) return LIBUSB_ERROR_NOT_SUPPORTED;
            rc = libusb_get_config_descriptor(dev, 0, &config);
            if (rc) return rc;
            rc = libusb_set_configuration(handle, config->bConfigurationValue);
            if (rc) {
                libusb_free_config_descriptor(config);
                return rc;
            }
        }
        if (rc) return rc;
        int alt = selectEndpoints(*config);
        libusb_free_config_descriptor(config);
        if (alt < 0) return LIBUSB_ERROR_NOT_SUPPORTED;
        rc = libusb_claim_interface(handle, 0);
        if (rc) return rc;
        claimed = true;
        return alt ? libusb_set_interface_alt_setting(handle, 0, alt) : 0;
    }

    int selectEndpoints(const libusb_config_descriptor& config) {
        for (int i = 0; i < config.bNumInterfaces; ++i) {
            auto& iface = config.interface[i];
            for (int j = 0; j < iface.num_altsetting; ++j) {
                auto& desc = iface.altsetting[j];
                if (desc.bInterfaceNumber != 0) continue;
                Pipe in, out;
                for (int k = 0; k < desc.bNumEndpoints; ++k) {
                    auto& ep = desc.endpoint[k];
                    int type = ep.bmAttributes & 3;
                    if (type != LIBUSB_TRANSFER_TYPE_BULK && type != LIBUSB_TRANSFER_TYPE_INTERRUPT) continue;
                    Pipe& pipe = (ep.bEndpointAddress & 0x80) ? in : out;
                    pipe = {ep.bEndpointAddress, type, ep.wMaxPacketSize & 2047};
                }
                if (in.size >= 4 && out.size >= 4 && out.size % 4 == 0) {
                    input = in;
                    output = out;
                    return desc.bAlternateSetting;
                }
            }
        }
        return -1;
    }

    int transfer(Pipe pipe, UInt8 *bytes, int size, int& done, unsigned timeout) {
        auto fn = pipe.type == LIBUSB_TRANSFER_TYPE_BULK ? libusb_bulk_transfer : libusb_interrupt_transfer;
        return fn(handle, pipe.address, bytes, size, &done, timeout);
    }
};

struct Message {
    uint64_t time, sequence;
    std::vector<UInt8> bytes;
    bool operator<(const Message& other) const {
        return time == other.time ? sequence > other.sequence : time > other.time;
    }
};

// Only the server run loop changes the CoreMIDI setup. USB work lives on
// separate threads so scheduled output cannot stall the server's Send callback.
struct Driver {
    MIDIDriverRef owner = nullptr;
    std::atomic<ULONG> refs{1};
    CFRunLoopTimerRef timer = nullptr;
    MIDIDeviceRef device = 0;
    std::atomic<MIDIEndpointRef> source{0};
    std::thread worker;
    std::atomic<bool> stopping{false}, connected{false};
    std::mutex lock;
    std::condition_variable wake;
    std::priority_queue<Message> pending;
    uint64_t sequence = 0, generation = 0;
    size_t queued = 0;


    void update() {
        if (!connected) {
            if (source.exchange(0) && device) MIDIObjectSetIntegerProperty(device, kMIDIPropertyOffline, 1);
            return;
        }
        if (source) return;
        if (!device) {
            MIDIDeviceRef fresh = 0;
            MIDIEntityRef entity = 0;
            OSStatus rc = MIDIDeviceCreate(owner, CFSTR("Fantom-X"), CFSTR("Roland"), CFSTR("Fantom-X"), &fresh);
            if (!rc) rc = MIDIDeviceAddEntity(fresh, CFSTR("Fantom-X"), false, 1, 1, &entity);
            if (!rc) rc = MIDISetupAddDevice(fresh);
            if (rc) {
                if (fresh) MIDIDeviceDispose(fresh);
                os_log_error(OS_LOG_DEFAULT, "Fantom-X MIDI device creation failed: %d", (int)rc);
                return;
            }
            device = fresh;
        }
        auto entity = MIDIDeviceGetEntity(device, 0);
        if (!entity) return;
        source = MIDIEntityGetSource(entity, 0);
        if (source) MIDIObjectSetIntegerProperty(device, kMIDIPropertyOffline, 0);
    }

    void flush() {
        std::lock_guard<std::mutex> guard(lock);
        ++generation;
        pending = {};
        queued = 0;
        wake.notify_all();
    }

    OSStatus send(const MIDIPacketList *list) {
        std::lock_guard<std::mutex> guard(lock);
        if (!connected || stopping) return kMIDIUnknownEndpoint;
        auto packet = list->packet;
        size_t total = 0;
        for (UInt32 i = 0; i < list->numPackets; ++i, packet = MIDIPacketNext(packet))
            total += packet->length + sizeof(Message);
        if (total + queued > 4 * 1024 * 1024) return memFullErr;
        packet = list->packet;
        const auto now = mach_absolute_time();
        for (UInt32 i = 0; i < list->numPackets; ++i, packet = MIDIPacketNext(packet)) {
            Message msg{packet->timeStamp ? packet->timeStamp : now, sequence++, {}};
            msg.bytes.assign(packet->data, packet->data + packet->length);
            pending.push(std::move(msg));
        }
        queued += total;
        wake.notify_one();
        return 0;
    }

    void writeLoop(USB& usb) {
        mach_timebase_info_data_t scale{};
        mach_timebase_info(&scale);
        Encoder encoder;
        uint64_t last = 0;
        std::unique_lock<std::mutex> guard(lock);
        while (connected && !stopping) {
            if (pending.empty()) {
                wake.wait(guard);
                continue;
            }
            auto now = mach_absolute_time();
            if (pending.top().time > now) {
                double ns = double(pending.top().time - now) * scale.numer / scale.denom;
                wake.wait_for(guard, std::chrono::nanoseconds((int64_t)std::min(ns, 1e9)));
                continue;
            }
            auto msg = pending.top();
            pending.pop();
            queued -= msg.bytes.size() + sizeof(Message);
            if (generation != last) encoder = Encoder{};
            last = generation;
            guard.unlock();
            std::vector<Byte4> events;
            for (auto b : msg.bytes) encoder.feed(b, events);
            guard.lock();
            size_t offset = 0;
            while (offset < events.size() && connected && !stopping && last == generation) {
                int size = std::min(events.size() - offset, size_t(usb.output.size / 4)) * 4;
                int done = 0;
                guard.unlock();
                int rc = usb.transfer(usb.output, events[offset].data(), size, done, 300);
                guard.lock();
                if (rc || size != done) {
                    os_log_error(OS_LOG_DEFAULT, "Fantom-X USB write failed: %d", rc);
                    connected = false;
                    break;
                }
                offset += size / 4;
            }
        }
    }

    void session(USB& usb) {
        connected = true;
        os_log(OS_LOG_DEFAULT, "Fantom-X USB interface opened");
        std::thread writer;
        try {
            writer = std::thread(&Driver::writeLoop, this, std::ref(usb));
        } catch (const std::system_error&) {
            connected = false;
            flush();
            os_log_error(OS_LOG_DEFAULT, "Fantom-X could not start USB writer");
            return;
        }
        std::vector<UInt8> buf(usb.input.size);
        while (!stopping && connected) {
            int done = 0;
            int rc = usb.transfer(usb.input, buf.data(), buf.size(), done, 50);
            if (rc && rc != LIBUSB_ERROR_TIMEOUT) {
                os_log_error(OS_LOG_DEFAULT, "Fantom-X USB read ended: %d", rc);
                break;
            }
            auto endpoint = source.load();
            if (!endpoint) continue;
            for (int i = 0; i + 3 < done; i += 4) {
                if (buf[i] >> 4) continue;
                int length = lengths[buf[i] & 15];
                if (!length) continue;
                MIDIPacketList list{};
                auto packet = MIDIPacketListInit(&list);
                MIDIPacketListAdd(&list, sizeof(list), packet, mach_absolute_time(), length, &buf[i+1]);
                MIDIReceived(endpoint, &list);
            }
        }
        connected = false;
        flush();
        writer.join();
    }

    void run() {
        libusb_context *ctx = nullptr;
        int rc = libusb_init(&ctx);
        if (rc) {
            os_log_error(OS_LOG_DEFAULT, "Fantom-X USB initialization failed: %d", rc);
            return;
        }
        while (!stopping) {
            {
                USB usb;
                rc = usb.open(ctx);
                if (!rc) session(usb);
                else if (rc != LIBUSB_ERROR_NO_DEVICE)
                    os_log_error(OS_LOG_DEFAULT, "Fantom-X interface unavailable: %d", rc);
            }
            std::unique_lock<std::mutex> guard(lock);
            wake.wait_for(guard, std::chrono::seconds(1), [this]{ return stopping.load(); });
        }
        libusb_exit(ctx);
    }

    void stop() {
        if (!timer) return;
        CFRunLoopTimerInvalidate(timer);
        CFRelease(timer);
        timer = nullptr;
        stopping = true;
        flush();
        if (worker.joinable()) worker.join();
        update();
        device = 0;
    }
};

static CFUUIDRef factoryID() {
    return CFUUIDGetConstantUUIDWithBytes(nullptr, 0x36,0x60,0xee,0xa4,0x53,0x64,0x4b,0x63,
                                           0xbd,0x8a,0xba,0x9d,0x95,0x1d,0xd0,0xf1);
}

struct Instance {
    MIDIDriverInterface *api;
    Driver driver;
    explicit Instance(MIDIDriverInterface *v) : api(v) {}
};
static Driver& get(MIDIDriverRef self) {
    return reinterpret_cast<Instance*>(self)->driver;
}
static ULONG retain(void *self) {
    return ++get((MIDIDriverRef)self).refs;
}
static ULONG release(void *self) {
    auto instance = static_cast<Instance*>(self);
    auto count = --instance->driver.refs;
    if (!count) {
        instance->driver.stop();
        delete instance;
        CFPlugInRemoveInstanceForFactory(factoryID());
    }
    return count;
}
static HRESULT query(void *self, REFIID iid, LPVOID *result) {
    auto id = CFUUIDCreateFromUUIDBytes(nullptr, iid);
    bool ok = CFEqual(id, kMIDIDriverInterface2ID) || CFEqual(id, IUnknownUUID);
    CFRelease(id);
    *result = ok ? self : nullptr;
    if (!ok) return E_NOINTERFACE;
    retain(self);
    return S_OK;
}
static OSStatus start(MIDIDriverRef self, MIDIDeviceListRef list) {
    auto& d = get(self);
    d.stop();
    d.owner = self;
    for (ItemCount i = 0; list && i < MIDIDeviceListGetNumberOfDevices(list); ++i) {
        auto device = MIDIDeviceListGetDevice(list, i);
        MIDIObjectSetIntegerProperty(device, kMIDIPropertyOffline, 1);
        if (!d.device) d.device = device;
    }
    CFRunLoopTimerContext context{0, &d, nullptr, nullptr, nullptr};
    d.timer = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent(), 0.2, 0, 0,
        [](CFRunLoopTimerRef, void *info) { static_cast<Driver*>(info)->update(); }, &context);
    if (!d.timer) return memFullErr;
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), d.timer, kCFRunLoopCommonModes);
    d.stopping = false;
    try {
        d.worker = std::thread(&Driver::run, &d);
    } catch (const std::system_error&) {
        d.stop();
        return memFullErr;
    }
    os_log(OS_LOG_DEFAULT, "Fantom-X CoreMIDI driver started");
    return 0;
}

static MIDIDriverInterface api = {
    nullptr, query, retain, release,
    [](MIDIDriverRef, MIDIDeviceListRef) -> OSStatus { return 0; },
    start,
    [](MIDIDriverRef self) -> OSStatus { get(self).stop(); return 0; },
    [](MIDIDriverRef, MIDIDeviceRef) -> OSStatus { return 0; },
    [](MIDIDriverRef self, const MIDIPacketList *list, void*, void*) -> OSStatus {
        return get(self).send(list);
    },
    [](MIDIDriverRef, MIDIEndpointRef, Boolean) -> OSStatus { return 0; },
    [](MIDIDriverRef self, MIDIEndpointRef, void*, void*) -> OSStatus {
        get(self).flush();
        return 0;
    },
    [](MIDIDriverRef, MIDIEndpointRef, const MIDIPacketList*) -> OSStatus { return 0; },
    nullptr, nullptr
};
extern "C" __attribute__((visibility("default")))
void *FantomFactory(CFAllocatorRef, CFUUIDRef type) {
    if (!CFEqual(type, kMIDIDriverTypeID)) return nullptr;
    auto instance = new (std::nothrow) Instance(&api);
    if (instance) CFPlugInAddInstanceForFactory(factoryID());
    return instance;
}
