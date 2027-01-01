#pragma once

#include <devkit/core.hpp>

enum class DKUSBSpeed : uint8_t {
    Unknown = 0,
    Low = 1,
    Full = 2,
    High = 3,
    Super = 4,
    SuperPlus = 5
};

class DKUSBHostController : public DKService {
public:
    void *backendController = nullptr;
    void *backendContext = nullptr;
    int hcType = 0;
    uint32_t quirks = 0;
    size_t portCount = 0;

    DKUSBHostController(void *hc = nullptr, void *context = nullptr,
                        int type = 0, uint32_t q = 0, size_t ports = 0)
        : backendController(hc), backendContext(context), hcType(type),
          quirks(q), portCount(ports) {
        name = "DKUSBHostController";
    }
};

class DKUSBDevice : public DKDevice {
public:
    void *backendDevice = nullptr;
    uint8_t port = 0, address = 0;
    DKUSBSpeed speed = DKUSBSpeed::Unknown;
    uint16_t vendorID = 0, productID = 0, hidKinds = 0;
    uint8_t deviceClass = 0, deviceSubClass = 0, deviceProtocol = 0,
            hidBootProtocol = 0;

    DKUSBDevice(void *dev = nullptr, uint8_t p = 0, uint8_t a = 0,
                DKUSBSpeed s = DKUSBSpeed::Unknown, uint16_t vid = 0,
                uint16_t pid = 0, uint8_t cls = 0, uint8_t sub = 0,
                uint8_t proto = 0)
        : backendDevice(dev), port(p), address(a), speed(s), vendorID(vid),
          productID(pid), deviceClass(cls), deviceSubClass(sub),
          deviceProtocol(proto) {
        name = "DKUSBDevice";
        setBusType(DKBusType::USB);
    }

    const char *getDeviceType() const override {
        return "USB";
    }

    uint16_t getVendorID() const override {
        return vendorID;
    }

    uint16_t getProductID() const override {
        return productID;
    }

    uint8_t getDeviceClass() const override {
        return deviceClass;
    }

    uint8_t getDeviceSubClass() const override {
        return deviceSubClass;
    }

    uint8_t getDeviceProtocol() const override {
        return deviceProtocol;
    }
};

class DKUSBDriver : public DKDriver {
public:
    DKUSBDriver() {
        name = "DKUSBDriver";
    }

    bool attach(DKDevice *target) override {
        return target && target->getBusType() == DKBusType::USB &&
               DKDriver::attach(target);
    }

    DKPtr<DKUSBDevice> getUSBDevice() const {
        return DKPtr<DKUSBDevice>(static_cast<DKUSBDevice *>(device));
    }
};