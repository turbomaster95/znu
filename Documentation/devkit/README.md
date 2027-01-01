# Znu DevKit

DevKit is Znu's device/service registry and driver binding framework. Hardware discovery belongs to bus backends; the registry and driver API do not include PCI, USB, or Tendril headers. A bus backend publishes a `DKDevice`, adds generic `DKResource` objects, and lets DevKit match a driver.

## Write a driver

Include the single public C++ header and derive from `DKDriver`:

```cpp
#include <devkit/devkit.hpp>

class ExamplePCI : public DKDriver {
public:
    DK_MATCH_PCI(0x1234, 0x5678)

    bool start(DKDevice& device) override {
        DKResource *bar = device.mmio(0);
        if (!bar || !bar->map()) return false;
        volatile uint32_t *registers = static_cast<volatile uint32_t *>(bar->map());
        registers[0] = 1;
        p_info("example", "device started");
        return true;
    }

    void stop() override {}
};

DK_REGISTER_DRIVER(ExamplePCI);
```

`DK_MATCH_PCI` and `DK_MATCH_USB` match exact IDs. `DK_MATCH_PCI_CLASS` and `DK_MATCH_USB_CLASS` match class tuples. `DK_MATCH_BUS` matches a bus type, while `DK_MATCH_COMPATIBLE` matches the device property named `compatible`. The probe score is used to choose the highest-scoring driver. The registration macro creates a factory and registers it during the late initcall stage. Devices discovered before that stage are rescanned when a driver registers.

## Resource access

- `device.mmio(index)` returns an MMIO resource or `nullptr`.
- `device.ioPort(index)` returns an I/O-port resource or `nullptr`.
- `device.interrupt(index)` returns an IRQ resource or `nullptr`.
- `resource->getAddress()` and `getLength()` expose the bus-neutral address and size.
- `resource->map()` returns a mapping supplied by the bus backend. It is `nullptr` when the backend has not mapped the resource.

Resources are reference-counted and owned by their device. Drivers should not free a resource returned by these accessors.

## Existing-device shims

A shim is an ordinary `DKDriver` that adapts an existing hardware library. Keep the library's private structures in the shim translation unit; do not add them to `core.hpp`. Store opaque backend state in the shim and translate the library's callbacks into generic device operations. For USB, the Tendril adapter remains in `drivers/hw/usb`; DevKit's public core only stores opaque backend handles and USB descriptor fields.

## Adding another bus

Derive a backend from `DKBus`, implement `getBusType()`, create a `DKDevice` subclass for bus-specific metadata, add generic resources with `setResource()`, call `registerBus()` once, and call `publish(device)` for each discovered device. The `DKBus` helpers consume the initial reference of heap-allocated service/device objects. A C discovery layer can use `devkit_publish_service(parent, service)` and `devkit_publish_device(parent, device)`; it must release its initial reference after publication. The core does not need to be edited when a bus implementation changes.

## Lifecycle

The current lifecycle is discovery, publication, probing, attachment, start, and removal. Driver registration rescans already-published devices and a later, higher-scoring match can replace the active driver. A failed start is detached and released. Removing a published device detaches it from its provider; service destruction stops and releases child drivers. Hotplug discovery is currently driven by the bus backend.
