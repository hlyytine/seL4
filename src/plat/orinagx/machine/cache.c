/*
 * Copyright 2024, Technology Innovation Institute
 *
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Tegra-specific cache operations using dc civac instead of dc cisw.
 *
 * The dc cisw (clean and invalidate by set/way) instruction does not work
 * correctly on NVIDIA Tegra Xavier and Orin SoCs - it invalidates cache lines
 * without properly writing data to DRAM first, causing data corruption.
 *
 * This implementation uses dc civac (clean and invalidate by VA to PoC) which
 * works correctly on all ARM platforms.
 *
 * IMPORTANT: We must flush more than just the kernel image region. During boot,
 * the elfloader loads both kernel and rootserver images, and the kernel makes
 * allocations for page tables, TCBs, etc. All of this must be flushed to RAM
 * before the rootserver starts executing.
 *
 * See: projects/tii-sel4-vm/docs/reference/tegra-cache-operations.md
 */

#include <arch/machine/hardware.h>
#include <machine.h>

/* Linker symbols for kernel image boundaries */
extern char ki_boot_end[];
extern char ki_end[];

/*
 * Size of the boot region to flush (from physBase).
 * This must cover: kernel image + rootserver image + boot allocations.
 *
 * Typical sizes (from sel4test boot output):
 *   - Kernel: ~2.5MB (0x80000000 to 0x80250fff)
 *   - Rootserver: ~4MB (0x80252000 to 0x80667fff)
 *   - Boot allocations: varies
 *
 * 32MB should be plenty for any reasonable boot configuration.
 * This results in ~500K cache line operations (32MB / 64 bytes).
 */
#define ORIN_BOOT_REGION_SIZE (32 * 1024 * 1024)

/* Clean by VA to Point of Coherency */
static inline void dcache_clean_va(word_t va)
{
    asm volatile("dc cvac, %0" : : "r"(va) : "memory");
}

/* Clean and invalidate by VA to Point of Coherency */
static inline void dcache_clean_invalidate_va(word_t va)
{
    asm volatile("dc civac, %0" : : "r"(va) : "memory");
}

/* Clean a range of memory by VA */
static void clean_by_va_range(word_t start, word_t end)
{
    word_t line_size = L1_CACHE_LINE_SIZE;
    word_t addr;

    /* Align start down and end up to cache line boundaries */
    start = ROUND_DOWN(start, L1_CACHE_LINE_SIZE_BITS);
    end = ROUND_UP(end, L1_CACHE_LINE_SIZE_BITS);

    for (addr = start; addr < end; addr += line_size) {
        dcache_clean_va(addr);
    }
    dsb();
}

/* Clean and invalidate a range of memory by VA */
static void clean_invalidate_by_va_range(word_t start, word_t end)
{
    word_t line_size = L1_CACHE_LINE_SIZE;
    word_t addr;

    /* Align start down and end up to cache line boundaries */
    start = ROUND_DOWN(start, L1_CACHE_LINE_SIZE_BITS);
    end = ROUND_UP(end, L1_CACHE_LINE_SIZE_BITS);

    for (addr = start; addr < end; addr += line_size) {
        dcache_clean_invalidate_va(addr);
    }
    dsb();
}

/*
 * Get the virtual address of the boot region start.
 *
 * The boot region starts at physBase() (physical) which maps to
 * physBase() + PPTR_BASE_OFFSET (virtual) in the kernel's address space.
 */
static inline word_t boot_region_start_va(void)
{
    return (word_t)ptrFromPAddr(physBase());
}

/*
 * Clean D-cache to Point of Unification.
 *
 * This is used to ensure instruction fetch coherency (e.g., after writing
 * code). On Tegra, we clean the entire boot region to ensure all loaded
 * code is visible for instruction fetch.
 */
void clean_D_PoU(void)
{
    word_t start = boot_region_start_va();
    word_t end = start + ORIN_BOOT_REGION_SIZE;
    clean_by_va_range(start, end);
}

/*
 * Clean and invalidate D-cache to Point of Coherency.
 *
 * This is used before switching page tables or when memory needs to be
 * visible to other masters (e.g., DMA). On Tegra, we clean and invalidate
 * the entire boot region to ensure all data written during boot is visible.
 *
 * This is critical for rootserver startup - the rootserver image and all
 * boot allocations must be flushed to RAM before the rootserver executes.
 */
void cleanInvalidate_D_PoC(void)
{
    word_t start = boot_region_start_va();
    word_t end = start + ORIN_BOOT_REGION_SIZE;
    clean_invalidate_by_va_range(start, end);
}

/*
 * Clean and invalidate L1 D-cache.
 *
 * On Tegra with dc civac, this is the same as PoC since civac goes to
 * the Point of Coherency.
 */
void cleanInvalidate_L1D(void)
{
    cleanInvalidate_D_PoC();
}
