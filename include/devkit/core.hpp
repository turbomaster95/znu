#pragma once

#include <stdint.h>
#include <stddef.h>

extern "C" void devkit_publish_service(void *parent_service, void *service);
extern "C" void devkit_publish_device(void *parent_service, void *device);

class DKObject {
    volatile int refCount = 1;
public:
    virtual ~DKObject() = default;

    void retain() {
        __atomic_add_fetch(&refCount, 1, __ATOMIC_RELAXED);
    }

    void release() {
        if (__atomic_sub_fetch(&refCount, 1, __ATOMIC_ACQ_REL) == 0)
            delete this;
    }
};

template<typename T>
class DKRef {
    T *ptr = nullptr;
public:
    DKRef() = default;

    DKRef(T *object) : ptr(object) {
        if (ptr)
            ptr->retain();
    }

    DKRef(const DKRef &other) : ptr(other.ptr) {
        if (ptr)
            ptr->retain();
    }

    DKRef(DKRef &&other) : ptr(other.ptr) {
        other.ptr = nullptr;
    }

    ~DKRef() {
        if (ptr)
            ptr->release();
    }

    DKRef &operator=(const DKRef &other) {
        if (this != &other) {
            T *next = other.ptr;
            if (next)
                next->retain();
            if (ptr)
                ptr->release();
            ptr = next;
        }
        return *this;
    }

    DKRef &operator=(DKRef &&other) {
        if (this != &other) {
            if (ptr)
                ptr->release();
            ptr = other.ptr;
            other.ptr = nullptr;
        }
        return *this;
    }

    static DKRef adopt(T *object) {
        DKRef ref;
        ref.ptr = object;
        return ref;
    }

    void reset() {
        if (ptr)
            ptr->release();
        ptr = nullptr;
    }

    T *get() const {
        return ptr;
    }

    T *operator->() const {
        return ptr;
    }

    T &operator*() const {
        return *ptr;
    }

    explicit operator bool() const {
        return ptr != nullptr;
    }
};

template<typename T>
class DKPtr {
    T *ptr = nullptr;
public:
    DKPtr() = default;

    DKPtr(T *object) : ptr(object) {
    }

    T *get() const {
        return ptr;
    }

    T *operator->() const {
        return ptr;
    }

    T &operator*() const {
        return *ptr;
    }

    explicit operator bool() const {
        return ptr != nullptr;
    }

    void reset() {
        ptr = nullptr;
    }
};

enum class DKBusType : uint8_t {
    Unknown,
    Platform,
    PCI,
    USB,
    ACPI,
    I2C,
    SPI,
    VirtIO
};

enum class DKDeviceState : uint8_t {
    Discovered,
    Published,
    Probing,
    Attached,
    Started,
    Stopped,
    Removed,
    Failed
};

enum class DKResourceType : uint8_t {
    None,
    MMIO,
    IOPort,
    IRQ,
    DMA,
    BusSpecific
};

static inline bool dk_string_equal(const char *a, const char *b) {
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static inline void dk_copy_string(char *out, size_t capacity, const char *in) {
    if (!capacity)
        return;
    size_t i = 0;
    if (in) {
        while (in[i] && i + 1 < capacity) {
            out[i] = in[i];
            ++i;
        }
    }
    out[i] = 0;
}

class DKService : public DKObject {
protected:
    DKService *provider = nullptr;
    DKService *firstChild = nullptr;
    DKService *nextSibling = nullptr;
    const char *name = "DKService";
public:
    virtual bool init() {
        return true;
    }

    virtual int probe(DKService *prov) {
        (void)prov;
        return 0;
    }

    virtual bool start(DKService *prov) {
        provider = prov;
        return true;
    }

    virtual void stop(DKService *prov) {
        (void)prov;
    }

    virtual bool isDevice() const {
        return false;
    }

    virtual bool isDriver() const {
        return false;
    }

    ~DKService() override {
        destroyChildren();
    }

    void destroyChildren() {
        while (firstChild) {
            DKService *child = firstChild;
            firstChild = child->nextSibling;
            child->nextSibling = nullptr;
            child->provider = nullptr;
            if (child->isDriver())
                child->stop(this);
            child->release();
        }
    }

    bool attachChild(DKService *child) {
        if (!child || child == this || child->provider)
            return false;
        child->retain();
        child->provider = this;
        child->nextSibling = firstChild;
        firstChild = child;
        return true;
    }

    bool detachChild(DKService *child) {
        if (!child)
            return false;
        DKService **link = &firstChild;
        while (*link && *link != child)
            link = &((*link)->nextSibling);
        if (!*link)
            return false;
        *link = child->nextSibling;
        child->nextSibling = nullptr;
        child->provider = nullptr;
        child->release();
        return true;
    }

    const char *getName() const {
        return name;
    }

    void setName(const char *value) {
        if (value)
            name = value;
    }

    DKService *getProvider() const {
        return provider;
    }

    DKService *getFirstChild() const {
        return firstChild;
    }

    DKService *getNextSibling() const {
        return nextSibling;
    }
};

class DKResource : public DKObject {
    DKResourceType type;
    uint64_t address;
    uint64_t length;
    uint8_t width;
    bool prefetchable;
    void *mapped;
public:
    DKResource(DKResourceType t = DKResourceType::None, uint64_t a = 0,
               uint64_t l = 0, uint8_t w = 0, bool p = false,
               void *m = nullptr)
        : type(t), address(a), length(l), width(w), prefetchable(p),
          mapped(m) {
    }

    bool isValid() const {
        return type != DKResourceType::None && length != 0;
    }

    DKResourceType getType() const {
        return type;
    }

    uint64_t getAddress() const {
        return address;
    }

    uint64_t getLength() const {
        return length;
    }

    uint8_t getWidth() const {
        return width;
    }

    bool isPrefetchable() const {
        return prefetchable;
    }

    void *map() const {
        return mapped;
    }

    void setMapped(void *p) {
        mapped = p;
    }
};

class DKDevice : public DKService {
    DKBusType busType = DKBusType::Unknown;
    DKDeviceState state = DKDeviceState::Discovered;
    DKResource *resources[16] = {};
    char propertyKeys[8][32] = {};
    char propertyValues[8][96] = {};
public:
    DKDevice() {
        name = "DKDevice";
    }

    ~DKDevice() override {
        destroyChildren();
        for (unsigned i = 0; i < 16; ++i) {
            if (resources[i])
                resources[i]->release();
        }
    }

    virtual const char *getDeviceType() const {
        return "Generic";
    }

    bool isDevice() const override {
        return true;
    }

    DKBusType getBusType() const {
        return busType;
    }

    void setBusType(DKBusType value) {
        busType = value;
    }

    DKDeviceState getState() const {
        return state;
    }

    void setState(DKDeviceState value) {
        state = value;
    }

    bool setResource(unsigned index, DKResource *resource) {
        if (index >= 16 || !resource)
            return false;
        if (resources[index] == resource)
            return true;
        if (resources[index])
            resources[index]->release();
        resource->retain();
        resources[index] = resource;
        return true;
    }

    DKResource *getResource(unsigned index) const {
        return index < 16 ? resources[index] : nullptr;
    }

    DKResource *resource(DKResourceType type, unsigned index = 0) const {
        for (unsigned i = 0; i < 16; ++i) {
            if (resources[i] && resources[i]->getType() == type) {
                if (!index)
                    return resources[i];
                --index;
            }
        }
        return nullptr;
    }

    bool setProperty(const char *key, const char *value) {
        if (!key || !value)
            return false;
        for (unsigned i = 0; i < 8; ++i) {
            if (propertyKeys[i][0] && dk_string_equal(propertyKeys[i], key)) {
                dk_copy_string(propertyValues[i],
                               sizeof(propertyValues[i]), value);
                return true;
            }
        }
        for (unsigned i = 0; i < 8; ++i) {
            if (!propertyKeys[i][0]) {
                dk_copy_string(propertyKeys[i], sizeof(propertyKeys[i]), key);
                dk_copy_string(propertyValues[i],
                               sizeof(propertyValues[i]), value);
                return true;
            }
        }
        return false;
    }

    const char *getProperty(const char *key) const {
        if (!key)
            return nullptr;
        for (unsigned i = 0; i < 8; ++i) {
            if (dk_string_equal(propertyKeys[i], key) && propertyKeys[i][0])
                return propertyValues[i];
        }
        return nullptr;
    }

    DKResource *mmio(unsigned index) const {
        return resource(DKResourceType::MMIO, index);
    }

    DKResource *ioPort(unsigned index) const {
        return resource(DKResourceType::IOPort, index);
    }

    DKResource *interrupt(unsigned index = 0) const {
        return resource(DKResourceType::IRQ, index);
    }

    DKResource *dma(unsigned index = 0) const {
        return resource(DKResourceType::DMA, index);
    }

    virtual uint16_t getVendorID() const {
        return 0;
    }

    virtual uint16_t getProductID() const {
        return 0;
    }

    virtual uint8_t getDeviceClass() const {
        return 0;
    }

    virtual uint8_t getDeviceSubClass() const {
        return 0;
    }

    virtual uint8_t getDeviceProtocol() const {
        return 0;
    }
};

class DKBus : public DKService {
public:
    DKBus() {
        name = "DKBus";
    }

    virtual DKBusType getBusType() const = 0;

    virtual bool startBus() {
        return true;
    }

    bool start(DKService *parent) override {
        return DKService::start(parent) && startBus();
    }

    bool registerBus() {
        devkit_publish_service(nullptr, this);
        bool published = provider != nullptr;
        release();
        return published;
    }

    bool publish(DKDevice *device) {
        if (!device)
            return false;
        device->setBusType(getBusType());
        devkit_publish_device(this, device);
        bool published = device->getProvider() == this;
        device->release();
        return published;
    }
};

class DKDriver : public DKService {
protected:
    DKDevice *device = nullptr;
public:
    DKDriver() {
        name = "DKDriver";
    }

    virtual bool attach(DKDevice *target) {
        if (!target || device)
            return false;
        device = target;
        return true;
    }

    virtual bool start(DKDevice &target) {
        (void)target;
        return true;
    }

    virtual void stop() {
    }

    bool start(DKService *provider) override {
        (void)provider;
        return device && start(*device);
    }

    void stop(DKService *provider) override {
        (void)provider;
        stop();
    }

    bool isDriver() const override {
        return true;
    }

    virtual void detach() {
        device = nullptr;
    }

    ~DKDriver() override {
        detach();
    }

    DKPtr<DKDevice> getDevice() const {
        return DKPtr<DKDevice>(device);
    }
};

struct DKDriverFactory {
    const char *driverName;
    DKDriver *(*create)();
    DKDriverFactory *next;
};

void dk_register_driver(DKDriverFactory *factory);

#define DK_MATCH_PCI(vid, did)                                              \
    int probe(DKService *provider) override {                               \
        DKDevice *d = static_cast<DKDevice *>(provider);                    \
        return d && d->getBusType() == DKBusType::PCI &&                    \
                   d->getVendorID() == (vid) &&                             \
                   d->getProductID() == (did) ? 100 : 0;                    \
    }

#define DK_MATCH_USB(vid, pid)                                              \
    int probe(DKService *provider) override {                               \
        DKDevice *d = static_cast<DKDevice *>(provider);                    \
        return d && d->getBusType() == DKBusType::USB &&                    \
                   d->getVendorID() == (vid) &&                             \
                   d->getProductID() == (pid) ? 100 : 0;                    \
    }

#define DK_MATCH_BUS(bus)                                                   \
    int probe(DKService *provider) override {                               \
        DKDevice *d = static_cast<DKDevice *>(provider);                    \
        return d && d->getBusType() == (bus) ? 10 : 0;                      \
    }

#define DK_MATCH_COMPATIBLE(value)                                          \
    int probe(DKService *provider) override {                               \
        DKDevice *d = static_cast<DKDevice *>(provider);                    \
        return d && dk_string_equal(d->getProperty("compatible"),           \
                                    (value)) ? 100 : 0;                     \
    }

#define DK_MATCH_PCI_CLASS(cls, sub, pi)                                    \
    int probe(DKService *provider) override {                               \
        DKDevice *d = static_cast<DKDevice *>(provider);                    \
        return d && d->getBusType() == DKBusType::PCI &&                    \
                   d->getDeviceClass() == (cls) &&                          \
                   d->getDeviceSubClass() == (sub) &&                       \
                   d->getDeviceProtocol() == (pi) ? 60 : 0;                 \
    }

#define DK_MATCH_USB_CLASS(cls, sub, proto)                                 \
    int probe(DKService *provider) override {                               \
        DKDevice *d = static_cast<DKDevice *>(provider);                    \
        return d && d->getBusType() == DKBusType::USB &&                    \
                   d->getDeviceClass() == (cls) &&                          \
                   d->getDeviceSubClass() == (sub) &&                       \
                   d->getDeviceProtocol() == (proto) ? 50 : 0;              \
    }

#define DK_REGISTER_DRIVER(Type)                                            \
    static DKDriver *dk_create_##Type() {                                   \
        return new Type();                                                  \
    }                                                                       \
    static DKDriverFactory dk_factory_##Type = {                            \
        #Type, dk_create_##Type, nullptr                                    \
    };                                                                      \
    static int dk_register_##Type() {                                       \
        dk_register_driver(&dk_factory_##Type);                             \
        return 0;                                                           \
    }                                                                       \
    __attribute__((used, section(".initcall7.init")))                       \
        static int (*dk_initcall_##Type)(void) = dk_register_##Type