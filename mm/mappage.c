#include <page.h>
#include <stdint.h>
#include <stdlib.h>

extern uint64_t hhdm_offset;
extern bool nx_supported;

#define PTE_PS (1ULL << 7)

static uint64_t* get_pdp(uint64_t* pml4, uint64_t virt, uint64_t flags) {
    uint64_t pml4_idx = PML4_IDX(virt);
    if (!(pml4[pml4_idx] & PTE_PRESENT)) {
       pml4[pml4_idx] = (uint64_t)palloc_zero() | PTE_PRESENT | PTE_WRITABLE | (flags & PTE_USER);
    } else {
       pml4[pml4_idx] |= (flags & PTE_USER);
    }
    return (uint64_t*)((pml4[pml4_idx] & ~0xFFF) + hhdm_offset);
}

static uint64_t* get_pd(uint64_t* pml4, uint64_t virt, uint64_t flags) {
    uint64_t* pdp = get_pdp(pml4, virt, flags);
    uint64_t pdp_idx = PDP_IDX(virt);
    uint64_t entry = pdp[pdp_idx];

    if ((entry & (PTE_PRESENT | PTE_PS)) == (PTE_PRESENT | PTE_PS)) {
        uint64_t pd_phys = (uint64_t)palloc_zero();
        uint64_t* pd = (uint64_t*)(pd_phys + hhdm_offset);
        uint64_t base = entry & ~0x3FFFFFFFULL;
        uint64_t eflags = ((entry & 0xFFF) & ~PTE_PS) | (entry & PTE_NX);
        for (int i = 0; i < 512; i++) {
            pd[i] = base + ((uint64_t)i << 21) | eflags | PTE_PS;
        }
        pdp[pdp_idx] = pd_phys | PTE_PRESENT | PTE_WRITABLE | (eflags & PTE_USER);
    } else if (!(entry & PTE_PRESENT)) {
        pdp[pdp_idx] = (uint64_t)palloc_zero() | PTE_PRESENT | PTE_WRITABLE | (flags & PTE_USER);
    } else {
        pdp[pdp_idx] |= (flags & PTE_USER);
    }
    return (uint64_t*)((pdp[pdp_idx] & ~0xFFF) + hhdm_offset);
}

static uint64_t* get_pt(uint64_t* pml4, uint64_t virt, uint64_t flags) {
    uint64_t* pd = get_pd(pml4, virt, flags);
    uint64_t pd_idx = PD_IDX(virt);
    uint64_t entry = pd[pd_idx];

    if ((entry & (PTE_PRESENT | PTE_PS)) == (PTE_PRESENT | PTE_PS)) {
        uint64_t pt_phys = (uint64_t)palloc_zero();
        uint64_t* pt = (uint64_t*)(pt_phys + hhdm_offset);
        uint64_t base = entry & ~0x1FFFFFULL;
        uint64_t eflags = ((entry & 0xFFF) & ~PTE_PS) | (entry & PTE_NX);
        for (int i = 0; i < 512; i++) {
            pt[i] = base + ((uint64_t)i << 12) | eflags;
        }
        pd[pd_idx] = pt_phys | PTE_PRESENT | PTE_WRITABLE | (eflags & PTE_USER);
    } else if (!(entry & PTE_PRESENT)) {
        pd[pd_idx] = (uint64_t)palloc_zero() | PTE_PRESENT | PTE_WRITABLE | (flags & PTE_USER);
    } else {
        pd[pd_idx] |= (flags & PTE_USER);
    }
    return (uint64_t*)((pd[pd_idx] & ~0xFFF) + hhdm_offset);
}

void map_page(uint64_t* pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t pt_idx = PT_IDX(virt);
    uint64_t* pt = get_pt(pml4, virt, flags);

    uint64_t final_flags = flags;
    if (!nx_supported) {
        final_flags &= ~PTE_NX;
    }

    pt[pt_idx] = (phys & ~0xFFF) | final_flags | PTE_PRESENT;

    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

void map_page_huge(uint64_t* pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t pd_idx = PD_IDX(virt);
    uint64_t* pd = get_pd(pml4, virt, flags);

    uint64_t final_flags = flags;
    if (!nx_supported) {
        final_flags &= ~PTE_NX;
    }

    pd[pd_idx] = (phys & ~0x1FFFFF) | final_flags | PTE_PRESENT | PTE_PS;

    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}
