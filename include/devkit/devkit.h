#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVKIT_PCI_BAR_NONE 0
#define DEVKIT_PCI_BAR_MMIO 1
#define DEVKIT_PCI_BAR_IO 2

typedef struct {
    uint64_t base;
    uint64_t size;
    uint8_t type;
    uint8_t width;
    uint8_t prefetchable;
    void *mapped;
} devkit_pci_bar_t;

void devkit_init(void);

void devkit_publish_service(void *parent_service, void *service);
void devkit_publish_device(void *parent_service, void *device);

void devkit_publish_pci_device(uint8_t bus, uint8_t slot, uint8_t func,
                               uint16_t vendor_id, uint16_t device_id,
                               const devkit_pci_bar_t bars[6], uint8_t irq);

void devkit_publish_pci_device_ex(uint8_t bus, uint8_t slot, uint8_t func,
                                  uint16_t vendor_id, uint16_t device_id,
                                  const devkit_pci_bar_t bars[6], uint8_t irq,
                                  uint8_t class_code, uint8_t subclass,
                                  uint8_t prog_if, uint8_t revision);

void *devkit_publish_usb_controller(void *controller, void *context,
                                    int hc_type, uint32_t quirks,
                                    size_t port_count);

void devkit_publish_usb_device(void *parent_controller, void *backend_device,
                               uint8_t port, uint8_t address, uint8_t speed,
                               uint16_t vendor_id, uint16_t product_id,
                               uint8_t device_class, uint8_t device_subclass,
                               uint8_t device_protocol);

void *devkit_publish_usb_device_ex(void *parent_controller,
                                   void *backend_device, uint8_t port,
                                   uint8_t address, uint8_t speed,
                                   uint16_t vendor_id, uint16_t product_id,
                                   uint8_t device_class, uint8_t device_subclass,
                                   uint8_t device_protocol);

void devkit_remove_device(void *device);

void devkit_dump_registry(void);

#ifdef __cplusplus
}
#endif