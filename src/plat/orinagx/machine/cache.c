/*
 * Copyright 2024, Technology Innovation Institute
 *
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Tegra-specific cache operations using dc civac instead of dc cisw.
 *
 * ARCHITECTURAL BACKGROUND:
 *
 * Set/way cache operations (dc cisw, dc csw) are broken on ALL modern ARM64
 * SoCs, not just Tegra. Linux ARM64 removed flush_cache_all() in 2015 because:
 *
 *   "The documented semantics of flush_cache_all are not possible to provide
 *    for arm64 (short of flushing the entire physical address space by VA)."
 *    - Mark Rutland, ARM Ltd
 *
 * Why set/way operations are broken:
 *   1. Race with CPU speculation - background behavior may hide lines
 *   2. Not broadcast - don't affect other CPUs
 *   3. Don't affect system caches - only respect VA-based maintenance
 *   4. Only work with caches disabled
 *
 * TEGRA-SPECIFIC ISSUE:
 *
 * On Tegra Xavier/Orin, dc cisw additionally exhibits incorrect behavior:
 * it invalidates cache lines without properly writing dirty data to DRAM,
 * causing immediate data corruption.
 *
 * SOLUTION:
 *
 * This implementation uses dc civac (clean and invalidate by VA to PoC).
 * Since we can't enumerate "all cache lines", we flush known memory regions
 * that need to be coherent during boot.
 *
 * For runtime whole-cache operations (benchmark syscall), ARM64 now returns
 * an error since these operations cannot be implemented correctly.
 *
 * See: projects/tii-sel4-vm/docs/reference/tegra-whole-cache-operations.md
 */

#include <arch/machine/hardware.h>
#include <machine.h>
#include <kernel/boot.h>

/* Linker symbols for kernel image boundaries */
extern char ki_boot_end[];
extern char ki_end[];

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
 * Calculate the boot region that needs to be flushed.
 *
 * During boot, we need to flush:
 *   - Kernel image (ki_boot to ki_end)
 *   - Kernel page tables (armKSGlobalKernelPGD, etc.)
 *   - Rootserver allocations (paging structures, TCB, etc.)
 *
 * The rootserver.paging.end marks the end of boot allocations. If it's not
 * yet initialized, we fall back to a conservative estimate.
 */
static void get_boot_flush_region(word_t *start, word_t *end)
{
    /* Start from physBase */
    *start = (word_t)ptrFromPAddr(physBase());

    /* Use rootserver.paging.end if available, otherwise use fallback */
    if (rootserver.paging.end != 0) {
        /* rootserver.paging.end is already a virtual address (pptr) */
        *end = rootserver.paging.end;
        /* Add margin for any other boot allocations */
        *end += (2 * 1024 * 1024); /* 2MB margin */
    } else {
        /*
         * Fallback for early boot when rootserver isn't initialized yet.
         * Use a conservative 32MB from physBase.
         */
        *end = *start + (32 * 1024 * 1024);
    }

    /* Ensure we at least cover the kernel image */
    word_t kernel_end = (word_t)ki_end;
    if (kernel_end > *end) {
        *end = kernel_end + (2 * 1024 * 1024); /* 2MB margin */
    }
}

/*
 * Clean D-cache to Point of Unification.
 *
 * Used to ensure instruction fetch coherency (e.g., after writing code).
 *
 * NOTE: This is only meaningful during boot on ARM64. The benchmark syscall
 * now returns an error for runtime whole-cache operations.
 */
void clean_D_PoU(void)
{
    word_t start, end;
    get_boot_flush_region(&start, &end);
    clean_by_va_range(start, end);
}

/*
 * Clean and invalidate D-cache to Point of Coherency.
 *
 * Used before switching page tables or when memory needs to be visible to
 * other masters (e.g., DMA).
 *
 * NOTE: This is only meaningful during boot on ARM64. The benchmark syscall
 * now returns an error for runtime whole-cache operations.
 */
void cleanInvalidate_D_PoC(void)
{
    word_t start, end;
    get_boot_flush_region(&start, &end);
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
