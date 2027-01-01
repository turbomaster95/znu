#include <devkit/devkit.h>
#include <devkit/core.hpp>
#include <devkit/bus/pci.hpp>
#include <devkit/bus/usb.hpp>
#include <string.h>

extern "C" {
#include <sync.h>
}

static DKService *gRootService = nullptr;
static DKDriverFactory *gDriverList = nullptr;
static mutex_t gDevKitLock;

static void dk_match_and_attach(DKDevice *device);

static void dk_rescan(DKService *node) {
    if (!node)
        return;
    if (node->isDevice())
        dk_match_and_attach(static_cast<DKDevice *>(node));
    for (DKService *child = node->getFirstChild(); child;
         child = child->getNextSibling())
        dk_rescan(child);
}

void dk_register_driver(DKDriverFactory *factory) {
    if (!factory || !factory->create)
        return;
    mutex_lock(&gDevKitLock);
    for (DKDriverFactory *it = gDriverList; it; it = it->next) {
        if (it == factory) {
            mutex_unlock(&gDevKitLock);
            return;
        }
    }
    factory->next = gDriverList;
    gDriverList = factory;
    if (gRootService)
        dk_rescan(gRootService);
    mutex_unlock(&gDevKitLock);
}

static void dk_match_and_attach(DKDevice *device) {
    if (!device || device->getState() == DKDeviceState::Removed)
        return;

    DKDriver *currentDriver = nullptr;
    int currentScore = 0;
    for (DKService *child = device->getFirstChild(); child;
         child = child->getNextSibling()) {
        if (child->isDriver()) {
            currentDriver = static_cast<DKDriver *>(child);
            currentScore = currentDriver->probe(device);
            break;
        }
    }

    DKDriverFactory *bestFactory = nullptr;
    DKDriver *bestDriver = nullptr;
    int bestScore = currentScore;

    device->setState(DKDeviceState::Probing);
    for (DKDriverFactory *factory = gDriverList; factory; factory = factory->next) {
        DKDriver *candidate = factory->create();
        if (!candidate || !candidate->init()) {
            if (candidate)
                candidate->release();
            continue;
        }
        int score = candidate->probe(device);
        if (score > bestScore) {
            if (bestDriver)
                bestDriver->release();
            bestDriver = candidate;
            bestFactory = factory;
            bestScore = score;
        } else {
            candidate->release();
        }
    }

    if (!bestDriver) {
        device->setState(currentDriver ? DKDeviceState::Started
                                       : DKDeviceState::Published);
        return;
    }

    if (currentDriver) {
        currentDriver->stop(device);
        currentDriver->detach();
        device->detachChild(currentDriver);
    }

    if (!bestDriver->attach(device)) {
        bestDriver->release();
        device->setState(DKDeviceState::Failed);
        return;
    }

    if (!device->attachChild(bestDriver)) {
        bestDriver->detach();
        bestDriver->release();
        device->setState(DKDeviceState::Failed);
        return;
    }

    device->setState(DKDeviceState::Attached);

    if (!bestDriver->start(device)) {
        bestDriver->stop(device);
        bestDriver->detach();
        device->detachChild(bestDriver);
        bestDriver->release();
        device->setState(DKDeviceState::Failed);
        p_error("DevKit", "driver '%s' failed to start on %s",
                bestFactory->driverName, device->getName());
        return;
    }

    device->setState(DKDeviceState::Started);
    p_info("DevKit", "matched '%s' -> '%s' (score=%d)", device->getName(),
           bestFactory->driverName, bestScore);
    bestDriver->release();
}

static const char *dk_usb_speed_str(DKUSBSpeed speed) {
    switch (speed) {
    case DKUSBSpeed::Low:       return "1.5M";
    case DKUSBSpeed::Full:      return "12M";
    case DKUSBSpeed::High:      return "480M";
    case DKUSBSpeed::Super:     return "5G";
    case DKUSBSpeed::SuperPlus: return "10G";
    default:                    return "?";
    }
}

static unsigned int dk_count_children(DKService *node) {
    unsigned int count = 0;
    for (DKService *child = node->getFirstChild(); child;
         child = child->getNextSibling())
        count++;
    return count;
}

static unsigned int dk_count_bars(const DKPCIDevice *device) {
    unsigned int count = 0;
    for (unsigned i = 0; i < 6; ++i) {
        const DKPCIResource *bar = device->getBAR(i);
        if (bar && bar->isValid())
            count++;
    }
    return count;
}

static void dk_make_prefix(char *out, const char *parent, bool last) {
    unsigned i = 0;
    while (parent[i] && i < 112) {
        out[i] = parent[i];
        ++i;
    }
    const char *branch = last ? "`-- " : "|-- ";
    for (unsigned j = 0; branch[j] && i < 124; ++j)
        out[i++] = branch[j];
    out[i] = '\0';
}

static void dk_make_child_prefix(char *out, const char *parent, bool last) {
    unsigned i = 0;
    while (parent[i] && i < 112) {
        out[i] = parent[i];
        ++i;
    }
    const char *branch = last ? "    " : "|   ";
    for (unsigned j = 0; branch[j] && i < 124; ++j)
        out[i++] = branch[j];
    out[i] = '\0';
}

static void dk_print_bar(const char *prefix, const DKPCIResource *bar,
                         unsigned index, bool last) {
    char linePrefix[128];
    const char *type = bar->type == DKPCIResource::MMIO ? "MMIO" : "I/O";
    const char *unit = "B";
    unsigned long long size = (unsigned long long)bar->size;

    dk_make_prefix(linePrefix, prefix, last);

    if (bar->size >= 1073741824ULL && bar->size % 1073741824ULL == 0) {
        size = bar->size / 1073741824ULL;
        unit = "GiB";
    } else if (bar->size >= 1048576ULL && bar->size % 1048576ULL == 0) {
        size = bar->size / 1048576ULL;
        unit = "MiB";
    } else if (bar->size >= 1024ULL && bar->size % 1024ULL == 0) {
        size = bar->size / 1024ULL;
        unit = "KiB";
    }

    debugln("%sBAR%u %-4s 0x%016llX (%llu %s, %u-bit%s)", linePrefix, index,
            type, (unsigned long long)bar->base, size, unit,
            (unsigned)bar->width,
            bar->prefetchable ? ", prefetchable" : "");
}

static void dk_print_tree(DKService *node, const char *parentPrefix,
                          bool isLast, bool isRoot) {
    if (!node)
        return;

    char linePrefix[128], childPrefix[128];

    if (isRoot) {
        debugln("DKService");
    } else {
        dk_make_prefix(linePrefix, parentPrefix, isLast);
        if (strcmp(node->getName(), "DKPCIDevice") == 0) {
            DKPCIDevice *d = static_cast<DKPCIDevice *>(node);
            debugln("%sPCI %02X:%02X.%u [%04X:%04X] IRQ %u", linePrefix,
                    d->bus, d->slot, d->func, d->vendorID, d->deviceID,
                    (unsigned)d->irq);
        } else if (strcmp(node->getName(), "DKUSBHostController") == 0) {
            DKUSBHostController *d = static_cast<DKUSBHostController *>(node);
            debugln("%sUSB-HC type=%d ports=%zu quirks=0x%X", linePrefix,
                    d->hcType, d->portCount, d->quirks);
        } else if (strcmp(node->getName(), "DKUSBDevice") == 0) {
            DKUSBDevice *d = static_cast<DKUSBDevice *>(node);
            debugln("%sUSB port=%u addr=%u [%04X:%04X] cls=%02X/%02X/%02X speed=%s",
                    linePrefix, (unsigned)d->port, (unsigned)d->address,
                    d->vendorID, d->productID, (unsigned)d->deviceClass,
                    (unsigned)d->deviceSubClass, (unsigned)d->deviceProtocol,
                    dk_usb_speed_str(d->speed));
        } else {
            debugln("%s%s", linePrefix, node->getName());
        }
    }

    if (isRoot)
        childPrefix[0] = '\0';
    else
        dk_make_child_prefix(childPrefix, parentPrefix, isLast);

    DKPCIDevice *pci = (!isRoot && strcmp(node->getName(), "DKPCIDevice") == 0)
                           ? static_cast<DKPCIDevice *>(node)
                           : nullptr;
    unsigned bars = pci ? dk_count_bars(pci) : 0;
    unsigned children = dk_count_children(node);
    unsigned total = bars + children;
    unsigned current = 0;

    if (pci) {
        for (unsigned i = 0; i < 6; ++i) {
            const DKPCIResource *bar = pci->getBAR(i);
            if (bar && bar->isValid()) {
                ++current;
                dk_print_bar(childPrefix, bar, i, current == total);
            }
        }
    }

    for (DKService *child = node->getFirstChild(); child;
         child = child->getNextSibling()) {
        ++current;
        dk_print_tree(child, childPrefix, current == total, false);
    }
}

extern "C" void devkit_init(void) {
    if (!gRootService) {
        mutex_init(&gDevKitLock);
        gRootService = new DKService();
        p_info("DevKit", "generic device registry initialized");
    }
}

extern "C" void devkit_publish_service(void *parent_service, void *handle) {
    if (!gRootService)
        devkit_init();
    mutex_lock(&gDevKitLock);
    DKService *parent = parent_service
                           ? static_cast<DKService *>(parent_service)
                           : gRootService;
    DKService *service = static_cast<DKService *>(handle);
    if (service && service->init() && parent->attachChild(service) &&
        !service->start(parent))
        parent->detachChild(service);
    mutex_unlock(&gDevKitLock);
}

extern "C" void devkit_publish_device(void *parent_service, void *handle) {
    if (!gRootService)
        devkit_init();
    mutex_lock(&gDevKitLock);
    DKService *parent = parent_service
                           ? static_cast<DKService *>(parent_service)
                           : gRootService;
    DKDevice *device = static_cast<DKDevice *>(handle);
    if (device && device->init() && parent->attachChild(device)) {
        if (device->start(parent)) {
            device->setState(DKDeviceState::Published);
            dk_match_and_attach(device);
        } else {
            parent->detachChild(device);
        }
    }
    mutex_unlock(&gDevKitLock);
}

extern "C" void devkit_publish_pci_device_ex(uint8_t bus, uint8_t slot,
                                             uint8_t func, uint16_t vid,
                                             uint16_t did,
                                             const devkit_pci_bar_t bars[6],
                                             uint8_t irq, uint8_t cls,
                                             uint8_t sub, uint8_t pi,
                                             uint8_t rev) {
    if (!gRootService)
        devkit_init();
    mutex_lock(&gDevKitLock);
    DKPCIDevice *device = new DKPCIDevice(bus, slot, func, vid, did, bars,
                                          irq, cls, sub, pi, rev);
    if (device->init() && gRootService->attachChild(device)) {
        if (device->start(gRootService)) {
            device->setState(DKDeviceState::Published);
            dk_match_and_attach(device);
        } else {
            gRootService->detachChild(device);
        }
    }
    device->release();
    mutex_unlock(&gDevKitLock);
}

extern "C" void devkit_publish_pci_device(uint8_t bus, uint8_t slot,
                                          uint8_t func, uint16_t vid,
                                          uint16_t did,
                                          const devkit_pci_bar_t bars[6],
                                          uint8_t irq) {
    devkit_publish_pci_device_ex(bus, slot, func, vid, did, bars, irq,
                                 0, 0, 0, 0);
}

extern "C" void *devkit_publish_usb_controller(void *hc, void *ctx, int type,
                                               uint32_t quirks,
                                               size_t ports) {
    if (!gRootService)
        devkit_init();
    mutex_lock(&gDevKitLock);
    DKUSBHostController *device = new DKUSBHostController(hc, ctx, type,
                                                           quirks, ports);
    bool published = device->init() && gRootService->attachChild(device);
    if (published && !device->start(gRootService)) {
        gRootService->detachChild(device);
        published = false;
    }
    device->release();
    mutex_unlock(&gDevKitLock);
    return published ? device : nullptr;
}

extern "C" void *devkit_publish_usb_device_ex(void *parent_hc, void *backend,
                                              uint8_t port, uint8_t address,
                                              uint8_t speed, uint16_t vid,
                                              uint16_t pid, uint8_t cls,
                                              uint8_t sub, uint8_t proto) {
    if (!gRootService)
        devkit_init();
    mutex_lock(&gDevKitLock);
    DKService *parent = parent_hc
                           ? static_cast<DKService *>(parent_hc)
                           : gRootService;
    DKUSBDevice *device = new DKUSBDevice(backend, port, address,
                                          static_cast<DKUSBSpeed>(speed),
                                          vid, pid, cls, sub, proto);
    bool published = device->init() && parent->attachChild(device);
    if (published && !device->start(parent)) {
        parent->detachChild(device);
        published = false;
    }
    if (published) {
        device->setState(DKDeviceState::Published);
        dk_match_and_attach(device);
    }
    device->release();
    mutex_unlock(&gDevKitLock);
    return published ? device : nullptr;
}

extern "C" void devkit_publish_usb_device(void *parent_hc, void *backend,
                                          uint8_t port, uint8_t address,
                                          uint8_t speed, uint16_t vid,
                                          uint16_t pid, uint8_t cls,
                                          uint8_t sub, uint8_t proto) {
    devkit_publish_usb_device_ex(parent_hc, backend, port, address, speed,
                                 vid, pid, cls, sub, proto);
}

extern "C" void devkit_remove_device(void *handle) {
    DKService *device = static_cast<DKService *>(handle);
    if (!device)
        return;
    mutex_lock(&gDevKitLock);
    if (device->getProvider()) {
        DKService *parent = device->getProvider();
        for (DKService *child = device->getFirstChild(); child;) {
            DKService *next = child->getNextSibling();
            if (child->isDriver()) {
                child->stop(device);
                static_cast<DKDriver *>(child)->detach();
                device->detachChild(child);
            }
            child = next;
        }
        if (device->isDevice())
            static_cast<DKDevice *>(device)->setState(DKDeviceState::Removed);
        device->stop(parent);
        parent->detachChild(device);
    }
    mutex_unlock(&gDevKitLock);
}

extern "C" void devkit_dump_registry(void) {
    mutex_lock(&gDevKitLock);
    debugln("=== DevKit Device Registry ===");
    if (!gRootService)
        debugln("(registry not initialized)");
    else
        dk_print_tree(gRootService, "", true, true);
    mutex_unlock(&gDevKitLock);
}