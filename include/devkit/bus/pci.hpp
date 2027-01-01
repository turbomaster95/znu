#pragma once

#include <devkit/core.hpp>
#include <devkit/devkit.h>

class DKPCIResource {
public:
    enum Type : uint8_t {
        None = DEVKIT_PCI_BAR_NONE,
        MMIO = DEVKIT_PCI_BAR_MMIO,
        IO = DEVKIT_PCI_BAR_IO
    };

    Type type = None;
    uint64_t base = 0;
    uint64_t size = 0;
    uint8_t width = 0;
    bool prefetchable = false;

    DKPCIResource() = default;

    DKPCIResource(Type t, uint64_t b, uint64_t s, uint8_t w, bool p)
        : type(t), base(b), size(s), width(w), prefetchable(p) {
    }

    bool isValid() const {
        return type != None && size != 0;
    }
};

class DKPCIDevice : public DKDevice {
    DKPCIResource bars[6];
public:
    uint8_t bus, slot, func, irq;
    uint16_t vendorID, deviceID;
    uint8_t classCode = 0, subClass = 0, progIf = 0, revision = 0;

    DKPCIDevice(uint8_t b, uint8_t s, uint8_t f, uint16_t vid, uint16_t did,
                const devkit_pci_bar_t resources[6], uint8_t i,
                uint8_t cls = 0, uint8_t sub = 0, uint8_t pi = 0,
                uint8_t rev = 0)
        : bus(b), slot(s), func(f), irq(i), vendorID(vid), deviceID(did),
          classCode(cls), subClass(sub), progIf(pi), revision(rev) {
        name = "DKPCIDevice";
        setBusType(DKBusType::PCI);

        for (unsigned n = 0; n < 6; ++n) {
            bars[n] = DKPCIResource(
                static_cast<DKPCIResource::Type>(resources[n].type),
                resources[n].base, resources[n].size, resources[n].width,
                resources[n].prefetchable != 0);
            if (bars[n].isValid()) {
                DKResource *r = new DKResource(
                    bars[n].type == DKPCIResource::MMIO
                        ? DKResourceType::MMIO
                        : DKResourceType::IOPort,
                    bars[n].base, bars[n].size, bars[n].width,
                    bars[n].prefetchable, resources[n].mapped);
                setResource(n, r);
                r->release();
            }
        }

        if (irq) {
            DKResource *r = new DKResource(DKResourceType::IRQ, irq, 1, 8);
            setResource(6, r);
            r->release();
        }
    }

    const DKPCIResource *getBAR(unsigned index) const {
        return index < 6 ? &bars[index] : nullptr;
    }

    uint16_t getVendorID() const override {
        return vendorID;
    }

    uint16_t getProductID() const override {
        return deviceID;
    }

    uint8_t getDeviceClass() const override {
        return classCode;
    }

    uint8_t getDeviceSubClass() const override {
        return subClass;
    }

    uint8_t getDeviceProtocol() const override {
        return progIf;
    }
};