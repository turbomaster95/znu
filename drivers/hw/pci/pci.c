#include <page.h>
#include <pci.h>
#include <kernel/initcall.h>
#include <stdlib.h>
#include <string.h>
#include <devkit/devkit.h>

pci_device_t pci_devices[PCI_MAX_DEVICES];
int pci_device_count = 0;
static struct pci_ops* g_ops = NULL;

static const pci_class_name_t pci_class_names[] = {
    {0x01, 0x01, 0x00, "IDE Controller"},
    {0x01, 0x06, 0x01, "SATA AHCI Controller"},
    {0x02, 0x00, 0x00, "Ethernet Controller"},
    {0x03, 0x00, 0x00, "VGA Compatible Controller"},
    {0x06, 0x00, 0x00, "Host Bridge"},
    {0x06, 0x01, 0x00, "ISA Bridge"},
    {0x0C, 0x03, 0x20, "USB2 (EHCI) Controller"},
    {0x0C, 0x03, 0x30, "USB3 (xHCI) Controller"},
    {0x0C, 0x05, 0x00, "SMBus Controller"},
    {0, 0, 0, NULL}
};

uint32_t pci_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return g_ops->read(bus, slot, func, offset, 4);
}

uint16_t pci_read_word(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return g_ops->read(bus, slot, func, offset, 2);
}

uint8_t pci_read_byte(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return g_ops->read(bus, slot, func, offset, 1);
}

void pci_write_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value) {
    g_ops->write(bus, slot, func, offset, value, 4);
}

void pci_write_word(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint16_t value) {
    g_ops->write(bus, slot, func, offset, value, 2);
}

static void pci_probe_bars(pci_device_t* dev) {
    uint8_t header = dev->header_type & 0x7F;
    uint8_t count = header == 0 ? 6 : header == 1 ? 2 : header == 2 ? 1 : 0;
    uint16_t command = pci_read_word(dev->bus, dev->slot, dev->func, 0x04);

    pci_write_dword(dev->bus, dev->slot, dev->func, 0x04, command & ~3U);

    for (uint8_t i = 0; i < count; i++) {
        uint8_t offset = 0x10 + i * 4;
        uint32_t original_low = pci_read_dword(dev->bus, dev->slot, dev->func, offset);
        uint32_t mask_low = 0;
        uint32_t original_high = 0;
        uint32_t mask_high = 0;
        bool is_io = (original_low & 1U) != 0;
        bool is_64 = !is_io && ((original_low >> 1) & 3U) == 2;

        dev->bar[i] = original_low;

        if (original_low == 0 || original_low == 0xFFFFFFFFU) continue;

        if (is_64) {
            if (i + 1 >= count) continue;
            original_high = pci_read_dword(dev->bus, dev->slot, dev->func, offset + 4);
            dev->bar[i + 1] = original_high;
            dev->bar_upper[i + 1] = true;
        }

        pci_write_dword(dev->bus, dev->slot, dev->func, offset, 0xFFFFFFFFU);
        if (is_64) pci_write_dword(dev->bus, dev->slot, dev->func, offset + 4, 0xFFFFFFFFU);

        mask_low = pci_read_dword(dev->bus, dev->slot, dev->func, offset);
        if (is_64) mask_high = pci_read_dword(dev->bus, dev->slot, dev->func, offset + 4);

        pci_write_dword(dev->bus, dev->slot, dev->func, offset, original_low);
        if (is_64) pci_write_dword(dev->bus, dev->slot, dev->func, offset + 4, original_high);

        if (is_io) {
            uint32_t mask = mask_low & ~3U;
            uint32_t size = ~mask + 1U;
            if (!mask || !size) continue;
            dev->bar_type[i] = PCI_BAR_IO;
            dev->bar_width[i] = 32;
            dev->bar_base[i] = original_low & ~3U;
            dev->bar_size[i] = size;
        } else if (is_64) {
            uint64_t mask = ((uint64_t)mask_high << 32) | (mask_low & ~0xFULL);
            uint64_t base = ((uint64_t)original_high << 32) | (original_low & ~0xFULL);
            uint64_t size = ~mask + 1ULL;
            if (!mask || !size) {
                i++;
                continue;
            }
            dev->bar_type[i] = PCI_BAR_MMIO;
            dev->bar_width[i] = 64;
            dev->bar_prefetchable[i] = (original_low & 8U) != 0;
            dev->bar_base[i] = base;
            dev->bar_size[i] = size;
            i++;
        } else {
            uint32_t mask = mask_low & ~0xFU;
            uint32_t size = ~mask + 1U;
            if (!mask || !size) continue;
            dev->bar_type[i] = PCI_BAR_MMIO;
            dev->bar_width[i] = 32;
            dev->bar_prefetchable[i] = (original_low & 8U) != 0;
            dev->bar_base[i] = original_low & ~0xFU;
            dev->bar_size[i] = size;
        }
	p_debug("pci", "PCI %02X:%02X.%u BAR%u: %s base=%016llX size=%016llX width=%u%s", dev->bus, dev->slot, dev->func, i, dev->bar_type[i] == PCI_BAR_MMIO ? "MMIO" : dev->bar_type[i] == PCI_BAR_IO ? "I/O" : "None", dev->bar_base[i], dev->bar_size[i], dev->bar_width[i], dev->bar_prefetchable[i] ? " prefetchable" : "");
    }

    pci_write_dword(dev->bus, dev->slot, dev->func, 0x04, command);
}

const char* pci_get_class_name(uint8_t class_code, uint8_t subclass, uint8_t prog_if) {
    for (int i = 0; pci_class_names[i].name != NULL; i++) {
        if (pci_class_names[i].class_code == class_code &&
            pci_class_names[i].subclass == subclass) {
            return pci_class_names[i].name;
        }
    }
    return "Unknown Device";
}

const char* pci_get_vendor_name(uint16_t vendor_id) {
    switch (vendor_id) {
        case 0x8086: return "Intel Corp";
        case 0x1234: return "Bochs/QEMU";
        case 0x10EC: return "Realtek";
        case 0x1AF4: return "VirtIO";
        default:     return "Unknown Vendor";
    }
}

static void pci_add_device(uint8_t bus, uint8_t slot, uint8_t func) {
    if (pci_device_count >= PCI_MAX_DEVICES) return;

    uint16_t vendor_id = pci_read_word(bus, slot, func, 0x00);
    if (vendor_id == 0xFFFF) return;

    pci_device_t* dev = &pci_devices[pci_device_count++];
    memset(dev, 0, sizeof(pci_device_t));

    dev->bus = bus;
    dev->slot = slot;
    dev->func = func;

    dev->vendor_id   = vendor_id;
    dev->device_id   = pci_read_word(bus, slot, func, 0x02);
    dev->revision    = pci_read_byte(bus, slot, func, 0x08);
    dev->prog_if     = pci_read_byte(bus, slot, func, 0x09);
    dev->subclass    = pci_read_byte(bus, slot, func, 0x0A);
    dev->class_code  = pci_read_byte(bus, slot, func, 0x0B);
    dev->header_type = pci_read_byte(bus, slot, func, 0x0E);
    dev->irq         = pci_read_byte(bus, slot, func, 0x3C);

    pci_probe_bars(dev);

    dev->present = true;

    devkit_pci_bar_t bars[6] = {0};
    for (uint8_t i = 0; i < 6; i++) {
       bars[i].base = dev->bar_base[i];
       bars[i].size = dev->bar_size[i];
       bars[i].type = dev->bar_type[i];
       bars[i].width = dev->bar_width[i];
       bars[i].prefetchable = dev->bar_prefetchable[i];
       bars[i].mapped = (dev->bar_type[i] == PCI_BAR_MMIO && dev->bar_base[i])
                            ? PHYS_TO_VIRT(dev->bar_base[i])
                            : NULL;
    }

    p_debug("pci", "PCI %02X:%02X.%u class=%02X subclass=%02X progif=%02X vendor=%04X device=%04X [%s %s]",
            bus, slot, func, dev->class_code, dev->subclass, dev->prog_if,
            dev->vendor_id, dev->device_id,
            pci_get_vendor_name(dev->vendor_id),
            pci_get_class_name(dev->class_code, dev->subclass, dev->prog_if));

    devkit_publish_pci_device_ex(dev->bus, dev->slot, dev->func,
                                 dev->vendor_id, dev->device_id, bars,
                                 dev->irq, dev->class_code, dev->subclass,
                                 dev->prog_if, dev->revision);
}

static void pci_scan_device(uint8_t bus, uint8_t slot) {
    uint16_t vendor = pci_read_word(bus, slot, 0, 0x00);
    if (vendor == 0xFFFF) return;

    pci_add_device(bus, slot, 0);

    uint8_t header_type = pci_read_byte(bus, slot, 0, 0x0E);
    if (header_type & 0x80) {
        for (uint8_t func = 1; func < 8; func++) {
            if (pci_read_word(bus, slot, func, 0x00) != 0xFFFF) {
                pci_add_device(bus, slot, func);
            }
        }
    }
}

void pci_init(void) {
    g_ops = arch_pci_get_ops();
    pci_device_count = 0;

    p_info("pci", "scanning bus...");
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            pci_scan_device((uint8_t)bus, slot);
        }
    }
    p_info("pci", "found %d devices", pci_device_count);
}

pci_device_t* pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if) {
    for (int i = 0; i < pci_device_count; i++) {
        pci_device_t* dev = &pci_devices[i];
        if (dev->class_code == class_code && dev->subclass == subclass && dev->prog_if == prog_if) {
            return dev;
        }
    }
    return NULL;
}

pci_device_t* pci_find_device(uint16_t vendor_id, uint16_t device_id) {
    for (int i = 0; i < pci_device_count; i++) {
        if (pci_devices[i].vendor_id == vendor_id && pci_devices[i].device_id == device_id) {
            return &pci_devices[i];
        }
    }
    return NULL;
}

pci_device_t* pci_find_device_by_class(uint8_t class_code, uint8_t subclass) {
    for (int i = 0; i < pci_device_count; i++) {
        if (pci_devices[i].class_code == class_code && pci_devices[i].subclass == subclass) {
            return &pci_devices[i];
        }
    }
    return NULL;
}

void pci_enable_busmaster(pci_device_t* dev) {
    uint16_t cmd = pci_read_word(dev->bus, dev->slot, dev->func, 0x04);
    cmd |= (1 << 2);
    uint32_t val = pci_read_dword(dev->bus, dev->slot, dev->func, 0x04);
    val = (val & 0xFFFF0000) | cmd;
    pci_write_dword(dev->bus, dev->slot, dev->func, 0x04, val);
}

void pci_enable_memory_space(pci_device_t* dev) {
    uint32_t cmd = pci_read_dword(dev->bus, dev->slot, dev->func, 0x04);
    cmd |= (1 << 1);
    pci_write_dword(dev->bus, dev->slot, dev->func, 0x04, cmd);
}

static int pci_subsys_init(void) {
    pci_init();
    return 0;
}

subsys_initcall(pci_subsys_init);
