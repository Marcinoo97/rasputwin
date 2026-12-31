/*
 * RasPutWin - WDDM 2.7 V3D 7.1.6 4-KB GpuMmu & 3-Tier _CCA=0 Coherency (vc7_mmu.c)
 *
 * Implements:
 *   - Segment 1 physically-contiguous 40-bit AXI Write-Combined Scanout Carveout
 *   - 2-level 31-bit VidMm GpuMmu (Level 1: 9-bit 4 KB Root PD; Level 0: 10-bit 4 KB Leaf PT)
 *     materialized into V3D 7.1.6's single flat 4 MB hardware MMU page table with full
 *     4 GB guard coverage (unmapped PDEs zeroed; 0x7E000000..0x7FFFF000 KMD internal)
 *   - Strict user GPU VA bounds & PTE Valid/Writeable validation
 *   - ARM64 _CCA=0 64-byte cache maintenance (CTR_EL0 + DC CIVAC / DC IVAC)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "vc7km.h"

#define VC7_ARM64_DC_CIVAC      ARM64_SYSINSTR(1, 3, 7, 14, 1)
#define VC7_ARM64_DC_IVAC       ARM64_SYSINSTR(1, 0, 7, 6, 1)

/* Non-paged open-addressed hash table mapping 4-KB page-table PhysAddr -> CpuVa */
FORCEINLINE ULONG
Vc7PtHash(
    _In_ ULONGLONG PhysPage
)
{
    ULONGLONG k = (PhysPage >> 12);
    k ^= (k >> 11);
    k *= 2654435761ULL;
    return (ULONG)(k & (VC7_PT_MAP_CAPACITY - 1UL));
}

_Use_decl_annotations_
NTSTATUS
Vc7MmuFullInitialize(
    PVC7_DEVICE_EXTENSION Ext
)
{
    if (Ext == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    Ext->PtMapTable = (PVC7_PT_MAP_ENTRY)ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        sizeof(VC7_PT_MAP_ENTRY) * VC7_PT_MAP_CAPACITY,
        VC7_POOL_TAG
    );
    if (Ext->PtMapTable == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Ext->CacheMaintMdl = ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        sizeof(MDL) + (sizeof(PFN_NUMBER) * 1024UL),
        VC7_POOL_TAG
    );
    Ext->CacheMaintMdlBusy = 0L;

    /* Allocate Segment 1 physically contiguous 40-bit AXI Write-Combined scanout carveout
     * (prefer 256 MB >= 4 GB so dual-monitor 4K + 720p triple-buffered Flip swapchains always fit) */
    {
        static const SIZE_T s_VramLadder[] = {
            (SIZE_T)VC7_LOCAL_VRAM_PREF_BYTES,
            (SIZE_T)(256ULL * 1024ULL * 1024ULL),
            (SIZE_T)(192ULL * 1024ULL * 1024ULL),
            (SIZE_T)(128ULL * 1024ULL * 1024ULL),
            (SIZE_T)(64ULL  * 1024ULL * 1024ULL),
            (SIZE_T)VC7_LOCAL_VRAM_MIN_BYTES
        };
        for (ULONG i = 0; i < RTL_NUMBER_OF(s_VramLadder); i++) {
            Ext->LocalVramVirt = Vc7AllocContiguous40Bit(
                s_VramLadder[i],
                MmWriteCombined,
                &Ext->LocalVramPhys
            );
            if (Ext->LocalVramVirt != NULL) {
                Ext->LocalVramBytes = s_VramLadder[i];
                break;
            }
        }
    }

    if (Ext->LocalVramVirt == NULL) {
        if (Ext->CacheMaintMdl != NULL) {
            ExFreePoolWithTag(Ext->CacheMaintMdl, VC7_POOL_TAG);
            Ext->CacheMaintMdl = NULL;
        }
        ExFreePoolWithTag(Ext->PtMapTable, VC7_POOL_TAG);
        Ext->PtMapTable = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Ext->ActiveRootPdPhys   = 0;
    Ext->MmuGlobalGen       = 1;
    Ext->MmuUnscopedGen     = 1;
    Ext->MmuUnmapGen        = 1;
    Ext->ActiveMmuGen       = 0;
    Ext->ActivePdWriteGen   = 0UL;
    Ext->ActiveUnscopedGen  = 0L;
    Ext->PtNextWriteGen     = 1UL;
    Ext->HwPtSlots          = NULL;
    Ext->HwPtSlotsAllocated = 0UL;
    Ext->HwPtSlotCount      = 0UL;
    Ext->HwPtUseCounter     = 0ULL;
    RtlZeroMemory(Ext->HwPdePhys, sizeof(Ext->HwPdePhys));
    RtlZeroMemory(Ext->HwPdeGen, sizeof(Ext->HwPdeGen));
    InitializeListHead(&Ext->ProcessList);
    return STATUS_SUCCESS;
}

#define VC7_HW_PT_BYTES         (1048576UL * sizeof(ULONG))
#define VC7_HW_PT_ALIGN         65536ULL
#define VC7_KMD_PDE_START_IDX   ((ULONG)(VC7_KMD_GPU_VA_START >> 22)) /* 504 */

_Use_decl_annotations_
VOID
Vc7MmuInitHwPtPool(
    PVC7_DEVICE_EXTENSION Ext
)
{
    SIZE_T kmdTailOffsetBytes;
    SIZE_T kmdTailBytes;

    if (Ext == NULL || Ext->MmuPtVirt == NULL) {
        return;
    }
    if (Ext->HwPtSlotCount > 0UL || Ext->HwPtSlots != NULL) {
        return;
    }

    kmdTailOffsetBytes = (SIZE_T)VC7_KMD_PDE_START_IDX * VC7_L0_PTE_COUNT * sizeof(ULONG);
    kmdTailBytes       = (SIZE_T)(VC7_L1_PDE_COUNT - VC7_KMD_PDE_START_IDX) * VC7_L0_PTE_COUNT * sizeof(ULONG);

    {
        ULONG targetSlots = (Ext->SysApertureBytes >= VC7_SYS_APERTURE_BYTES_8GB)
                                ? VC7_HW_PT_SLOTS
                                : VC7_HW_PT_SLOTS_4GB;
        if (targetSlots > VC7_HW_PT_SLOTS) {
            targetSlots = VC7_HW_PT_SLOTS;
        }
        Ext->HwPtSlots = (PVC7_HW_PT_SLOT)ExAllocatePool2(
            POOL_FLAG_NON_PAGED,
            sizeof(VC7_HW_PT_SLOT) * (SIZE_T)targetSlots,
            VC7_POOL_TAG
        );
        if (Ext->HwPtSlots == NULL) {
            return;
        }
        Ext->HwPtSlotsAllocated = targetSlots;

        for (ULONG s = 0; s < targetSlots; s++) {
            PHYSICAL_ADDRESS rawPhys = { 0 };
            SIZE_T allocBytes = (SIZE_T)VC7_HW_PT_BYTES + (SIZE_T)VC7_HW_PT_ALIGN;
            PVOID allocVirt = Vc7AllocContiguous40Bit(allocBytes, MmWriteCombined, &rawPhys);
            ULONGLONG alignedPhys;
            SIZE_T delta;
            PVC7_HW_PT_SLOT slot;

            if (allocVirt == NULL) {
                break;
            }
            alignedPhys = ((ULONGLONG)rawPhys.QuadPart + (VC7_HW_PT_ALIGN - 1ULL)) & ~(VC7_HW_PT_ALIGN - 1ULL);
            delta       = (SIZE_T)(alignedPhys - (ULONGLONG)rawPhys.QuadPart);

            slot                  = &Ext->HwPtSlots[Ext->HwPtSlotCount];
            RtlZeroMemory(slot, sizeof(*slot));
            slot->AllocVirt       = allocVirt;
            slot->AllocBytes      = allocBytes;
            slot->PtPhys.QuadPart = (LONGLONG)alignedPhys;
            slot->PtVirt          = (PULONG)((PUCHAR)allocVirt + delta);

            /* Replicate permanent KMD internal PDEs [504..511] (0x7E000000..0x7FFFFFFF) */
            RtlCopyMemory(
                (PUCHAR)slot->PtVirt + kmdTailOffsetBytes,
                (const UCHAR *)Ext->MmuPtVirt + kmdTailOffsetBytes,
                kmdTailBytes
            );
            Ext->HwPtSlotCount++;
        }

        if (Ext->HwPtSlotCount == 0UL) {
            ExFreePoolWithTag(Ext->HwPtSlots, VC7_POOL_TAG);
            Ext->HwPtSlots          = NULL;
            Ext->HwPtSlotsAllocated = 0UL;
            return;
        }
    }
    __dsb(_ARM64_BARRIER_SY);
}

_Use_decl_annotations_
VOID
Vc7MmuFreeHwPtPool(
    PVC7_DEVICE_EXTENSION Ext
)
{
    if (Ext == NULL) {
        return;
    }

    Ext->ActiveHwPtPhys   = Ext->MmuPtPhys;
    Ext->ActiveRootPdPhys = 0;

    if (Ext->HwPtSlots != NULL) {
        for (ULONG s = 0; s < Ext->HwPtSlotsAllocated; s++) {
            if (Ext->HwPtSlots[s].AllocVirt != NULL) {
                MmFreeContiguousMemorySpecifyCache(
                    Ext->HwPtSlots[s].AllocVirt,
                    Ext->HwPtSlots[s].AllocBytes,
                    MmWriteCombined
                );
            }
        }
        ExFreePoolWithTag(Ext->HwPtSlots, VC7_POOL_TAG);
        Ext->HwPtSlots = NULL;
    }
    Ext->HwPtSlotsAllocated = 0UL;
    Ext->HwPtSlotCount      = 0UL;
    Ext->HwPtUseCounter     = 0ULL;
}

_Use_decl_annotations_
VOID
Vc7MmuFullShutdown(
    PVC7_DEVICE_EXTENSION Ext
)
{
    if (Ext == NULL) {
        return;
    }

    Vc7MmuFreeHwPtPool(Ext);

    if (Ext->LocalVramVirt != NULL) {
        MmFreeContiguousMemorySpecifyCache(Ext->LocalVramVirt, Ext->LocalVramBytes, MmWriteCombined);
        Ext->LocalVramVirt          = NULL;
        Ext->LocalVramPhys.QuadPart = 0;
        Ext->LocalVramBytes         = 0;
    }

    if (Ext->CacheMaintMdl != NULL) {
        ExFreePoolWithTag(Ext->CacheMaintMdl, VC7_POOL_TAG);
        Ext->CacheMaintMdl = NULL;
    }
    Ext->CacheMaintMdlBusy = 0L;

    if (Ext->PtMapTable != NULL) {
        for (ULONG i = 0; i < VC7_PT_MAP_CAPACITY; i++) {
            if (Ext->PtMapTable[i].ShadowKva != NULL) {
                ExFreePoolWithTag(Ext->PtMapTable[i].ShadowKva, VC7_POOL_TAG);
                Ext->PtMapTable[i].ShadowKva = NULL;
            }
        }
        ExFreePoolWithTag(Ext->PtMapTable, VC7_POOL_TAG);
        Ext->PtMapTable = NULL;
    }

    Ext->ActiveRootPdPhys = 0;
}

static ULONG
Vc7MmuNextWriteGenLocked(
    _Inout_ PVC7_DEVICE_EXTENSION Ext
)
{
    Ext->PtNextWriteGen++;
    if (Ext->PtNextWriteGen == 0UL) {
        Ext->PtNextWriteGen = 1UL;
    }
    return Ext->PtNextWriteGen;
}

_Use_decl_annotations_
VOID
Vc7MmuRegisterPtPage(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG PhysAddr,
    PVOID CpuVa,
    ULONG Level
)
{
    KIRQL oldIrql;
    ULONGLONG aligned = PhysAddr & ~0xFFFULL;
    ULONG idx;
    ULONG firstFree = VC7_PT_MAP_CAPACITY;
    BOOLEAN foundWithShadow = FALSE;
    PVOID newShadow = NULL;

    if (Ext == NULL || Ext->PtMapTable == NULL || aligned == 0) {
        return;
    }

    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    idx = Vc7PtHash(aligned);
    for (ULONG probe = 0; probe < VC7_PT_MAP_CAPACITY; probe++) {
        ULONG slot = (idx + probe) & (VC7_PT_MAP_CAPACITY - 1UL);
        PVC7_PT_MAP_ENTRY e = &Ext->PtMapTable[slot];
        if (e->InUse == VC7_PT_SLOT_EMPTY) {
            break;
        }
        if (e->InUse == VC7_PT_SLOT_ACTIVE && e->PhysAddr == aligned) {
            if (e->ShadowKva != NULL) {
                if (e->Level != Level) {
                    RtlZeroMemory(e->ShadowKva, V3D_MMU_PAGE_SIZE);
                    e->Level    = Level;
                    e->WriteGen = Vc7MmuNextWriteGenLocked(Ext);
                }
                if (CpuVa != NULL) {
                    e->CpuVa = CpuVa;
                }
                foundWithShadow = TRUE;
            }
            break;
        }
    }
    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

    if (foundWithShadow) {
        return;
    }

    newShadow = ExAllocatePool2(POOL_FLAG_NON_PAGED, V3D_MMU_PAGE_SIZE, VC7_POOL_TAG);
    if (newShadow == NULL) {
        return;
    }
    if (CpuVa != NULL && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        RtlCopyMemory(newShadow, CpuVa, V3D_MMU_PAGE_SIZE);
    }

    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    idx = Vc7PtHash(aligned);
    firstFree = VC7_PT_MAP_CAPACITY;
    for (ULONG probe = 0; probe < VC7_PT_MAP_CAPACITY; probe++) {
        ULONG slot = (idx + probe) & (VC7_PT_MAP_CAPACITY - 1UL);
        PVC7_PT_MAP_ENTRY e = &Ext->PtMapTable[slot];
        if (e->InUse == VC7_PT_SLOT_ACTIVE && e->PhysAddr == aligned) {
            if (e->ShadowKva == NULL) {
                e->ShadowKva = newShadow;
                e->WriteGen  = Vc7MmuNextWriteGenLocked(Ext);
                newShadow    = NULL;
            }
            if (e->Level != Level) {
                RtlZeroMemory(e->ShadowKva, V3D_MMU_PAGE_SIZE);
                e->Level    = Level;
                e->WriteGen = Vc7MmuNextWriteGenLocked(Ext);
            }
            if (CpuVa != NULL) {
                e->CpuVa = CpuVa;
            }
            firstFree = VC7_PT_MAP_CAPACITY;
            break;
        }
        if (e->InUse != VC7_PT_SLOT_ACTIVE && firstFree == VC7_PT_MAP_CAPACITY) {
            firstFree = slot;
        }
        if (e->InUse == VC7_PT_SLOT_EMPTY) {
            break;
        }
    }

    if (newShadow != NULL && firstFree < VC7_PT_MAP_CAPACITY) {
        PVC7_PT_MAP_ENTRY e = &Ext->PtMapTable[firstFree];
        e->PhysAddr  = aligned;
        e->CpuVa     = CpuVa;
        e->ShadowKva = newShadow;
        e->Level     = Level;
        e->InUse     = VC7_PT_SLOT_ACTIVE;
        e->WriteGen  = Vc7MmuNextWriteGenLocked(Ext);
        newShadow    = NULL;
    }
    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

    if (newShadow != NULL) {
        ExFreePoolWithTag(newShadow, VC7_POOL_TAG);
    }
}

static PVOID
Vc7MmuRemovePtEntryLocked(
    _Inout_ PVC7_DEVICE_EXTENSION Ext,
    _In_ ULONGLONG AlignedPhys,
    _Out_opt_ PULONG OutLevel
)
{
    const ULONG mask = VC7_PT_MAP_CAPACITY - 1UL;
    ULONG idx = Vc7PtHash(AlignedPhys);
    PVOID toFree = NULL;

    if (OutLevel != NULL) {
        *OutLevel = 0UL;
    }

    for (ULONG probe = 0; probe < VC7_PT_MAP_CAPACITY; probe++) {
        ULONG slot = (idx + probe) & mask;
        PVC7_PT_MAP_ENTRY e = &Ext->PtMapTable[slot];
        if (e->InUse == VC7_PT_SLOT_EMPTY) {
            return NULL;
        }
        if (e->InUse == VC7_PT_SLOT_ACTIVE && e->PhysAddr == AlignedPhys) {
            ULONG emptySlot = slot;
            ULONG scan = (emptySlot + 1UL) & mask;
            toFree = e->ShadowKva;
            if (OutLevel != NULL) {
                *OutLevel = e->Level;
            }
            RtlZeroMemory(e, sizeof(*e));

            /* Backward-shift linear-probe compaction (zero tombstones, O(1) steady-state lookup) */
            while (scan != slot) {
                PVC7_PT_MAP_ENTRY cand = &Ext->PtMapTable[scan];
                ULONG natural;
                if (cand->InUse == VC7_PT_SLOT_EMPTY) {
                    break;
                }
                natural = Vc7PtHash(cand->PhysAddr);
                if (((emptySlot - natural) & mask) < ((scan - natural) & mask)) {
                    Ext->PtMapTable[emptySlot] = *cand;
                    RtlZeroMemory(cand, sizeof(*cand));
                    emptySlot = scan;
                }
                scan = (scan + 1UL) & mask;
            }
            return toFree;
        }
    }
    return NULL;
}

_Use_decl_annotations_
VOID
Vc7MmuUnregisterPtPage(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG PhysAddr
)
{
    KIRQL oldIrql;
    ULONGLONG aligned = PhysAddr & ~0xFFFULL;
    PVOID toFree = NULL;
    ULONG removedLevel = 0UL;

    if (Ext == NULL || Ext->PtMapTable == NULL || aligned == 0) {
        return;
    }

    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    toFree = Vc7MmuRemovePtEntryLocked(Ext, aligned, &removedLevel);
    if (Ext->ActiveRootPdPhys == aligned) {
        Ext->ActiveRootPdPhys = 0ULL;
    }
    if (Ext->HwPtSlots != NULL) {
        for (ULONG s = 0; s < Ext->HwPtSlotCount; s++) {
            if (Ext->HwPtSlots[s].OwnerRootPdPhys == aligned) {
                Ext->HwPtSlots[s].OwnerRootPdPhys   = 0ULL;
                Ext->HwPtSlots[s].SyncedGlobalGen   = 0L;
                Ext->HwPtSlots[s].SyncedPdWriteGen  = 0UL;
                Ext->HwPtSlots[s].SyncedUnscopedGen = 0L;
                Ext->HwPtSlots[s].LastUseTick       = 0ULL;
            }
        }
    }
    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
    (VOID)InterlockedIncrement(&Ext->MmuUnscopedGen);
    (VOID)InterlockedIncrement(&Ext->MmuUnmapGen);

    if (toFree != NULL) {
        /* When a Level-1 Root PD is destroyed, release all child Level-0 leaf PT shadows too */
        if (removedLevel == 1UL) {
            const ULONGLONG *pdes = (const ULONGLONG *)toFree;
            for (ULONG i = 0; i < VC7_L1_PDE_COUNT; i++) {
                if ((pdes[i] & 1ULL) != 0ULL) {
                    ULONGLONG childLeafPhys = pdes[i] & ~0xFFFULL;
                    if (childLeafPhys != 0ULL && childLeafPhys != aligned) {
                        PVOID leafShadow = NULL;
                        KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
                        leafShadow = Vc7MmuRemovePtEntryLocked(Ext, childLeafPhys, NULL);
                        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
                        if (leafShadow != NULL) {
                            ExFreePoolWithTag(leafShadow, VC7_POOL_TAG);
                        }
                    }
                }
            }
        }
        ExFreePoolWithTag(toFree, VC7_POOL_TAG);
    }
}

_Use_decl_annotations_
ULONGLONG
Vc7MmuNormalizePtAddr(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG AddrOrVa,
    ULONG Level
)
{
    ULONGLONG aligned = AddrOrVa & ~0xFFFULL;
    if (aligned == 0) {
        return 0;
    }
    if (aligned >= 0xFFFF000000000000ULL) {
        PVOID va = (PVOID)(ULONG_PTR)aligned;
        ULONGLONG phys = (ULONGLONG)MmGetPhysicalAddress(va).QuadPart & ~0xFFFULL;
        if (phys != 0 && Ext != NULL) {
            Vc7MmuRegisterPtPage(Ext, phys, va, Level);
        }
        return phys;
    }
    return aligned;
}

static PVC7_PT_MAP_ENTRY
Vc7MmuResolvePtEntryLocked(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONGLONG PhysAddr
)
{
    ULONGLONG aligned = PhysAddr & ~0xFFFULL;
    ULONG idx;

    if (aligned == 0 || Ext->PtMapTable == NULL) {
        return NULL;
    }

    idx = Vc7PtHash(aligned);
    for (ULONG probe = 0; probe < VC7_PT_MAP_CAPACITY; probe++) {
        ULONG slot = (idx + probe) & (VC7_PT_MAP_CAPACITY - 1UL);
        PVC7_PT_MAP_ENTRY e = &Ext->PtMapTable[slot];
        if (e->InUse == VC7_PT_SLOT_EMPTY) {
            break;
        }
        if (e->InUse == VC7_PT_SLOT_ACTIVE && e->PhysAddr == aligned) {
            return e;
        }
    }

    return NULL;
}

static PVOID
Vc7MmuResolvePtCpuVaLocked(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONGLONG PhysAddr
)
{
    const VC7_PT_MAP_ENTRY *e = Vc7MmuResolvePtEntryLocked(Ext, PhysAddr);
    return (e != NULL) ? e->ShadowKva : NULL;
}

static VOID
Vc7MmuBumpProcessUnmapGen(
    _Inout_ PVC7_DEVICE_EXTENSION Ext,
    _In_opt_ HANDLE hProcess
)
{
    KIRQL oldIrql;
    BOOLEAN matched = FALSE;

    if (hProcess != NULL) {
        KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
        for (PLIST_ENTRY le = Ext->ProcessList.Flink; le != &Ext->ProcessList; le = le->Flink) {
            PVC7_PROCESS_CTX proc = CONTAINING_RECORD(le, VC7_PROCESS_CTX, ListEntry);
            if ((HANDLE)proc == hProcess || proc->DxgkProcessHandle == hProcess) {
                (VOID)InterlockedIncrement(&proc->Generation);
                matched = TRUE;
                break;
            }
        }
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
    }
    if (!matched) {
        (VOID)InterlockedIncrement(&Ext->MmuUnmapGen);
    }
}

static VOID
Vc7MmuBumpProcessPteGen(
    _Inout_ PVC7_DEVICE_EXTENSION Ext,
    _In_opt_ HANDLE hProcess
)
{
    KIRQL oldIrql;
    BOOLEAN scoped = FALSE;

    if (hProcess != NULL) {
        KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
        for (PLIST_ENTRY le = Ext->ProcessList.Flink; le != &Ext->ProcessList; le = le->Flink) {
            PVC7_PROCESS_CTX proc = CONTAINING_RECORD(le, VC7_PROCESS_CTX, ListEntry);
            if ((HANDLE)proc == hProcess || proc->DxgkProcessHandle == hProcess) {
                if (!proc->MultiRootPd && proc->RootPdPhys != 0ULL) {
                    PVC7_PT_MAP_ENTRY pdEntry = Vc7MmuResolvePtEntryLocked(Ext, proc->RootPdPhys);
                    if (pdEntry != NULL) {
                        pdEntry->WriteGen = Vc7MmuNextWriteGenLocked(Ext);
                        scoped            = TRUE;
                    }
                }
                break;
            }
        }
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
    }
    if (!scoped) {
        (VOID)InterlockedIncrement(&Ext->MmuUnscopedGen);
    }
}

_Use_decl_annotations_
NTSTATUS
Vc7MmuUpdatePageTable(
    PVC7_DEVICE_EXTENSION Ext,
    const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *Update
)
{
    PVOID ptCpuVa;
    ULONGLONG ptPhys;
    KIRQL oldIrql;

    if (Ext == NULL || Update == NULL || Update->pPageTableEntries == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Update->UpdateMode != DXGK_PAGETABLEUPDATE_CPU_VIRTUAL ||
        Update->PageTableAddress.CpuVirtual == NULL) {
        return STATUS_NOT_SUPPORTED;
    }

    ptCpuVa = Update->PageTableAddress.CpuVirtual;
    ptPhys  = (ULONGLONG)MmGetPhysicalAddress(ptCpuVa).QuadPart & ~0xFFFULL;
    Vc7MmuRegisterPtPage(Ext, ptPhys, ptCpuVa, Update->PageTableLevel);

    if (Update->PageTableLevel == 0) {
        PULONG leafPt = (PULONG)ptCpuVa;
        ULONG chunkBuf[64];
        BOOLEAN anyUnmapOrRo = FALSE;
        if (Update->StartIndex >= VC7_L0_PTE_COUNT ||
            Update->NumPageTableEntries > (VC7_L0_PTE_COUNT - Update->StartIndex)) {
            return STATUS_INVALID_PARAMETER;
        }

        KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
        {
            PVC7_PT_MAP_ENTRY leafEntry = Vc7MmuResolvePtEntryLocked(Ext, ptPhys);
            PULONG shadowLeaf = (leafEntry != NULL) ? (PULONG)leafEntry->ShadowKva : NULL;
            const ULONG *oldBase = (shadowLeaf != NULL)
                                       ? (const ULONG *)shadowLeaf
                                       : (const ULONG *)leafPt;

            for (UINT base = 0; base < Update->NumPageTableEntries; base += 64U) {
                UINT n = min(64U, Update->NumPageTableEntries - base);
                for (UINT k = 0; k < n; k++) {
                    UINT idx = base + k;
                    const DXGK_PTE *srcPte = Update->Flags.Repeat
                                                 ? &Update->pPageTableEntries[0]
                                                 : &Update->pPageTableEntries[idx];
                    ULONG hwPte = 0;
                    if (srcPte->Valid && !srcPte->Zero) {
                        /* DXGK_PTE.PageAddress stores the 4-KB PFN (PhysAddr >> 12, or Segment-1 page offset) */
                        ULONGLONG pa = srcPte->PageAddress << V3D_MMU_PAGE_SHIFT;
                        BOOLEAN paValid = TRUE;
                        if (srcPte->Segment == 1ULL) {
                            /* Segment 1: LocalVram contiguous scanout carveout — reject OOB offsets */
                            if (Ext->LocalVramPhys.QuadPart != 0 && pa < (ULONGLONG)Ext->LocalVramBytes) {
                                pa += (ULONGLONG)Ext->LocalVramPhys.QuadPart;
                            } else {
                                paValid = FALSE;
                            }
                        }
                        if (paValid && ((pa >> 40) == 0ULL)) {
                            ULONG pfn = (ULONG)((pa >> V3D_MMU_PAGE_SHIFT) & 0x0FFFFFFFUL);
                            hwPte = V3D_PTE_VALID | pfn;
                            if (!srcPte->ReadOnly) {
                                hwPte |= V3D_PTE_WRITEABLE;
                            }
                        }
                    } else if (srcPte->Valid && srcPte->Zero && Ext->MmuScratchPhys.QuadPart != 0) {
                        /* Zero-in-PTE: point read-only to dedicated upper zero page (disjoint from 0x0000 illegal write sink!) */
                        ULONGLONG zeroPhys = (ULONGLONG)Ext->MmuScratchPhys.QuadPart + (ULONGLONG)VC7_MMU_ZERO_PAGE_OFFSET;
                        ULONG zeroPfn = (ULONG)((zeroPhys >> V3D_MMU_PAGE_SHIFT) & 0x0FFFFFFFUL);
                        hwPte = V3D_PTE_VALID | zeroPfn;
                    }
                    chunkBuf[k] = hwPte;
                }

                for (UINT k = 0; k < n; k++) {
                    ULONG oldPte = oldBase[Update->StartIndex + base + k];
                    ULONG hwPte  = chunkBuf[k];
                    if ((oldPte & V3D_PTE_VALID) != 0UL &&
                        (((oldPte & ~hwPte) & (V3D_PTE_VALID | V3D_PTE_WRITEABLE)) != 0UL ||
                         ((hwPte & V3D_PTE_VALID) != 0UL && ((oldPte ^ hwPte) & 0x0FFFFFFFUL) != 0UL))) {
                        anyUnmapOrRo = TRUE;
                    }
                }
                if (shadowLeaf != NULL) {
                    RtlCopyMemory(&shadowLeaf[Update->StartIndex + base], chunkBuf, (SIZE_T)n * sizeof(ULONG));
                }
                RtlCopyMemory(&leafPt[Update->StartIndex + base], chunkBuf, (SIZE_T)n * sizeof(ULONG));
            }
            if (leafEntry != NULL && shadowLeaf != NULL) {
                leafEntry->WriteGen = Vc7MmuNextWriteGenLocked(Ext);
            }
        }
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        if (anyUnmapOrRo) {
            Vc7MmuBumpProcessUnmapGen(Ext, Update->hProcess);
        }
        Vc7MmuBumpProcessPteGen(Ext, Update->hProcess);
    } else if (Update->PageTableLevel == 1) {
        PULONGLONG rootPd = (PULONGLONG)ptCpuVa;
        ULONGLONG chunkBuf[64];
        BOOLEAN anyPdeClear = FALSE;
        BOOLEAN bumpedPdGen = FALSE;
        if (Update->StartIndex >= VC7_L1_PDE_COUNT ||
            Update->NumPageTableEntries > (VC7_L1_PDE_COUNT - Update->StartIndex)) {
            return STATUS_INVALID_PARAMETER;
        }

        for (UINT base = 0; base < Update->NumPageTableEntries; base += 64U) {
            UINT n = min(64U, Update->NumPageTableEntries - base);
            for (UINT k = 0; k < n; k++) {
                UINT idx = base + k;
                const DXGK_PTE *srcPde = Update->Flags.Repeat
                                             ? &Update->pPageTableEntries[0]
                                             : &Update->pPageTableEntries[idx];
                ULONGLONG pdVal = 0ULL;
                if (srcPde->Valid && !srcPde->Zero) {
                    /* DXGK_PTE.PageTableAddress stores the 4-KB PFN of the leaf page table (PhysAddr >> 12) */
                    ULONGLONG leafPhys = (srcPde->PageTableAddress << V3D_MMU_PAGE_SHIFT) & ~0xFFFULL;
                    pdVal = (leafPhys != 0ULL) ? (leafPhys | 1ULL) : 0ULL;
                }
                chunkBuf[k] = pdVal;
            }

            {
                PVOID retiredLeaves[64];
                ULONG retiredCount = 0UL;

                KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
                {
                    PVC7_PT_MAP_ENTRY pdEntry = Vc7MmuResolvePtEntryLocked(Ext, ptPhys);
                    PULONGLONG shadowPd = (pdEntry != NULL) ? (PULONGLONG)pdEntry->ShadowKva : NULL;
                    const ULONGLONG *oldBase = (shadowPd != NULL) ? (const ULONGLONG *)shadowPd : (const ULONGLONG *)rootPd;
                    ULONGLONG replacedLeaf[64];
                    ULONG replacedCnt = 0UL;

                    for (UINT k = 0; k < n; k++) {
                        ULONGLONG oldPd = oldBase[Update->StartIndex + base + k];
                        if ((oldPd & 1ULL) != 0ULL && chunkBuf[k] != oldPd) {
                            anyPdeClear = TRUE;
                            replacedLeaf[replacedCnt++] = oldPd & ~0xFFFULL;
                        }
                    }
                    if (shadowPd != NULL) {
                        RtlCopyMemory(&shadowPd[Update->StartIndex + base], chunkBuf, (SIZE_T)n * sizeof(ULONGLONG));
                        pdEntry->WriteGen = Vc7MmuNextWriteGenLocked(Ext);
                        bumpedPdGen       = TRUE;

                        for (ULONG r = 0; r < replacedCnt; r++) {
                            ULONGLONG candPhys = replacedLeaf[r];
                            BOOLEAN stillReferenced = FALSE;
                            if (candPhys == 0ULL) {
                                continue;
                            }
                            for (ULONG pde = 0; pde < VC7_L1_PDE_COUNT; pde++) {
                                if ((shadowPd[pde] & 1ULL) != 0ULL &&
                                    (shadowPd[pde] & ~0xFFFULL) == candPhys) {
                                    stillReferenced = TRUE;
                                    break;
                                }
                            }
                            if (!stillReferenced && retiredCount < RTL_NUMBER_OF(retiredLeaves)) {
                                PVOID leafSh = Vc7MmuRemovePtEntryLocked(Ext, candPhys, NULL);
                                if (leafSh != NULL) {
                                    retiredLeaves[retiredCount++] = leafSh;
                                }
                            }
                        }
                    }
                }
                KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

                for (ULONG r = 0; r < retiredCount; r++) {
                    ExFreePoolWithTag(retiredLeaves[r], VC7_POOL_TAG);
                }
            }
            RtlCopyMemory(&rootPd[Update->StartIndex + base], chunkBuf, (SIZE_T)n * sizeof(ULONGLONG));
        }
        if (!bumpedPdGen) {
            (VOID)InterlockedIncrement(&Ext->MmuUnscopedGen);
        }
        if (anyPdeClear) {
            Vc7MmuBumpProcessUnmapGen(Ext, Update->hProcess);
        }

        if (Update->hProcess != NULL && ptPhys != 0) {
            BOOLEAN multiPd = FALSE;
            KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
            for (PLIST_ENTRY le = Ext->ProcessList.Flink; le != &Ext->ProcessList; le = le->Flink) {
                PVC7_PROCESS_CTX proc = CONTAINING_RECORD(le, VC7_PROCESS_CTX, ListEntry);
                if ((HANDLE)proc == Update->hProcess || proc->DxgkProcessHandle == Update->hProcess) {
                    if (proc->RootPdPhys != 0ULL && proc->RootPdPhys != ptPhys) {
                        proc->MultiRootPd = TRUE;
                        multiPd           = TRUE;
                    }
                    proc->RootPdPhys  = ptPhys;
                    proc->RootPdCpuVa = ptCpuVa;
                    break;
                }
            }
            KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
            if (multiPd) {
                (VOID)InterlockedIncrement(&Ext->MmuUnscopedGen);
            }
        }
    } else {
        return STATUS_INVALID_PARAMETER;
    }

    __dsb(_ARM64_BARRIER_SY);
    (VOID)InterlockedIncrement(&Ext->MmuGlobalGen);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
Vc7MmuFlushTlb(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys
)
{
    if (Ext == NULL) {
        return;
    }

    if (RootPdPhys != 0ULL) {
        KIRQL oldIrql;
        BOOLEAN scoped = FALSE;
        KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
        {
            PVC7_PT_MAP_ENTRY pdEntry = Vc7MmuResolvePtEntryLocked(Ext, RootPdPhys);
            if (pdEntry != NULL) {
                pdEntry->WriteGen = Vc7MmuNextWriteGenLocked(Ext);
                scoped            = TRUE;
            }
        }
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        if (!scoped) {
            (VOID)InterlockedIncrement(&Ext->MmuUnscopedGen);
        }
    } else {
        (VOID)InterlockedIncrement(&Ext->MmuUnscopedGen);
    }

    /* Bump global MMU generation; Vc7MmuSyncProcessToHw flushes V3D Hub MMU/TLB
     * serially on CPU 2 before every Node 0 hardware packet without racing
     * Vc7Node0DpcProcess or Vc7InterruptRoutine on V3D MMIO. */
    (VOID)InterlockedIncrement(&Ext->MmuGlobalGen);
}

_Requires_lock_held_(Ext->MmuLock)
static BOOLEAN
Vc7MmuApplyActiveDetileLocked(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONGLONG RootPdPhys,
    _Inout_updates_(VC7_USER_PDE_COUNT * VC7_L0_PTE_COUNT) PULONG PtVirt
)
{
    ULONG pteFlags;
    ULONG startPage;
    ULONG pageCount;
    const ULONG maxPages = VC7_USER_PDE_COUNT * VC7_L0_PTE_COUNT;

    if (!Ext->ActiveDetileBindValid || Ext->ActiveDetileRootPd != RootPdPhys || PtVirt == NULL) {
        return FALSE;
    }

    pteFlags  = V3D_PTE_VALID | (Ext->ActiveDetileReadOnly ? 0UL : V3D_PTE_WRITEABLE);
    startPage = (ULONG)(Ext->ActiveDetileTargetVa >> V3D_MMU_PAGE_SHIFT);
    pageCount = (ULONG)(Ext->ActiveDetileByteLen >> V3D_MMU_PAGE_SHIFT);
    if (pageCount == 0UL || startPage >= maxPages || pageCount > (maxPages - startPage)) {
        return FALSE;
    }

    {
        ULONG endPage = startPage + pageCount;
        for (ULONG idx = startPage; idx < endPage && idx < maxPages; idx++) {
            ULONGLONG relOff = (ULONGLONG)Ext->ActiveDetileSrcOff +
                               ((ULONGLONG)(idx - startPage) << V3D_MMU_PAGE_SHIFT);
            ULONGLONG pa = Vc7MapSliceRelOffToPhys(
                Ext->ActiveDetileSlicePhys,
                Ext->ActiveDetileChromaPhys,
                Ext->ActiveDetileColMvPhys,
                Ext->ActiveDetileChromaOff,
                Ext->ActiveDetileColMvOff,
                relOff
            );
            PtVirt[idx] = (ULONG)(pa >> V3D_MMU_PAGE_SHIFT) | pteFlags;
        }
    }
    return TRUE;
}

_Use_decl_annotations_
BOOLEAN
Vc7MmuSyncProcessToHw(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    BOOLEAN ForceFullSync
)
{
    KIRQL oldIrql;
    LONG curGen;
    LONG unscopedGen;
    ULONG pdWriteGen;
    PVC7_PT_MAP_ENTRY rootEntry;
    PULONGLONG rootPd;

    if (Ext == NULL || Ext->MmuPtVirt == NULL || RootPdPhys == 0) {
        return FALSE;
    }

    curGen = InterlockedCompareExchange(&Ext->MmuGlobalGen, 0, 0);
    if (!ForceFullSync && Ext->ActiveRootPdPhys == RootPdPhys && Ext->ActiveMmuGen == curGen) {
        return TRUE;
    }

    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    rootEntry = Vc7MmuResolvePtEntryLocked(Ext, RootPdPhys);
    rootPd    = (rootEntry != NULL) ? (PULONGLONG)rootEntry->ShadowKva : NULL;
    if (rootPd == NULL) {
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        return FALSE;
    }
    pdWriteGen  = rootEntry->WriteGen;
    unscopedGen = InterlockedCompareExchange(&Ext->MmuUnscopedGen, 0L, 0L);

    if (Ext->HwPtSlots != NULL && Ext->HwPtSlotCount > 0UL) {
        PVC7_HW_PT_SLOT chosen = NULL;
        BOOLEAN sameOwner = FALSE;

        for (ULONG s = 0; s < Ext->HwPtSlotCount; s++) {
            if (Ext->HwPtSlots[s].OwnerRootPdPhys == RootPdPhys) {
                chosen    = &Ext->HwPtSlots[s];
                sameOwner = TRUE;
                break;
            }
        }
        if (chosen == NULL) {
            for (ULONG s = 0; s < Ext->HwPtSlotCount; s++) {
                if (Ext->HwPtSlots[s].OwnerRootPdPhys == 0ULL) {
                    chosen = &Ext->HwPtSlots[s];
                    break;
                }
            }
        }
        if (chosen == NULL) {
            chosen = &Ext->HwPtSlots[0];
            for (ULONG s = 1; s < Ext->HwPtSlotCount; s++) {
                if (Ext->HwPtSlots[s].LastUseTick < chosen->LastUseTick) {
                    chosen = &Ext->HwPtSlots[s];
                }
            }
        }

        Ext->HwPtUseCounter++;
        chosen->LastUseTick = Ext->HwPtUseCounter;

        /* O(1) zero-copy context switch when process's dedicated HW PT slot has zero PTE changes! */
        if (sameOwner && !ForceFullSync &&
            (chosen->SyncedGlobalGen == curGen ||
             (pdWriteGen != 0UL &&
              chosen->SyncedPdWriteGen == pdWriteGen &&
              chosen->SyncedUnscopedGen == unscopedGen))) {
            BOOLEAN detileApplied = Vc7MmuApplyActiveDetileLocked(Ext, RootPdPhys, chosen->PtVirt);
            chosen->SyncedGlobalGen = curGen;
            if (!detileApplied &&
                Ext->ActiveRootPdPhys == RootPdPhys &&
                Ext->ActiveHwPtPhys.QuadPart == chosen->PtPhys.QuadPart &&
                Ext->ActivePdWriteGen == pdWriteGen &&
                Ext->ActiveUnscopedGen == unscopedGen) {
                Ext->ActiveMmuGen = curGen;
                KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
                return TRUE;
            }
            Ext->ActiveHwPtPhys    = chosen->PtPhys;
            Ext->ActiveRootPdPhys  = RootPdPhys;
            Ext->ActiveMmuGen      = curGen;
            Ext->ActivePdWriteGen  = pdWriteGen;
            Ext->ActiveUnscopedGen = unscopedGen;
            __dsb(_ARM64_BARRIER_SY);
            KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

            if (InterlockedCompareExchange(&Ext->V3dMmioActive, 0, 0) != 0) {
                Vc7V3dMmuConfigureAndFlush(Ext, V3D_MMU_PAGE_SHIFT);
            }
            (VOID)InterlockedIncrement64(&Ext->MmuSyncCount);
            return TRUE;
        }

        if (ForceFullSync) {
            RtlZeroMemory(chosen->HwPdePhys, sizeof(chosen->HwPdePhys));
            RtlZeroMemory(chosen->HwPdeGen, sizeof(chosen->HwPdeGen));
        }

        for (ULONG pde = 0; pde < VC7_USER_PDE_COUNT; pde++) {
            ULONGLONG entry = rootPd[pde];
            if ((entry & 1ULL) != 0) {
                ULONGLONG leafPhys = entry & ~0xFFFULL;
                const VC7_PT_MAP_ENTRY *leafEntry = Vc7MmuResolvePtEntryLocked(Ext, leafPhys);
                if (leafEntry != NULL && leafEntry->ShadowKva != NULL) {
                    ULONG leafGen = leafEntry->WriteGen;
                    if (!ForceFullSync &&
                        chosen->HwPdePhys[pde] == leafPhys &&
                        chosen->HwPdeGen[pde] == leafGen) {
                        continue;
                    }
                    RtlCopyMemory(
                        &chosen->PtVirt[pde * VC7_L0_PTE_COUNT],
                        leafEntry->ShadowKva,
                        VC7_L0_PTE_COUNT * sizeof(ULONG)
                    );
                    chosen->HwPdePhys[pde] = leafPhys;
                    chosen->HwPdeGen[pde]  = leafGen;
                    continue;
                }
            }

            if (ForceFullSync || chosen->HwPdePhys[pde] != 0ULL) {
                RtlZeroMemory(
                    &chosen->PtVirt[pde * VC7_L0_PTE_COUNT],
                    VC7_L0_PTE_COUNT * sizeof(ULONG)
                );
                chosen->HwPdePhys[pde] = 0ULL;
                chosen->HwPdeGen[pde]  = 0UL;
            }
        }

        (VOID)Vc7MmuApplyActiveDetileLocked(Ext, RootPdPhys, chosen->PtVirt);
        chosen->OwnerRootPdPhys   = RootPdPhys;
        chosen->SyncedGlobalGen   = curGen;
        chosen->SyncedPdWriteGen  = pdWriteGen;
        chosen->SyncedUnscopedGen = unscopedGen;
        Ext->ActiveHwPtPhys       = chosen->PtPhys;
        Ext->ActiveRootPdPhys     = RootPdPhys;
        Ext->ActiveMmuGen         = curGen;
        Ext->ActivePdWriteGen     = pdWriteGen;
        Ext->ActiveUnscopedGen    = unscopedGen;
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

        __dsb(_ARM64_BARRIER_SY);
        if (InterlockedCompareExchange(&Ext->V3dMmioActive, 0, 0) != 0) {
            Vc7V3dMmuConfigureAndFlush(Ext, V3D_MMU_PAGE_SHIFT);
        }
        (VOID)InterlockedIncrement64(&Ext->MmuSyncCount);
        return TRUE;
    }

    /* Fallback single-table path if 8-slot pool could not be allocated */
    if (ForceFullSync) {
        RtlZeroMemory(Ext->HwPdePhys, sizeof(Ext->HwPdePhys));
        RtlZeroMemory(Ext->HwPdeGen, sizeof(Ext->HwPdeGen));
    }

    for (ULONG pde = 0; pde < VC7_USER_PDE_COUNT; pde++) {
        ULONGLONG entry = rootPd[pde];
        if ((entry & 1ULL) != 0) {
            ULONGLONG leafPhys = entry & ~0xFFFULL;
            const VC7_PT_MAP_ENTRY *leafEntry = Vc7MmuResolvePtEntryLocked(Ext, leafPhys);
            if (leafEntry != NULL && leafEntry->ShadowKva != NULL) {
                ULONG leafGen = leafEntry->WriteGen;
                if (!ForceFullSync &&
                    Ext->HwPdePhys[pde] == leafPhys &&
                    Ext->HwPdeGen[pde] == leafGen) {
                    continue;
                }
                RtlCopyMemory(
                    &Ext->MmuPtVirt[pde * VC7_L0_PTE_COUNT],
                    leafEntry->ShadowKva,
                    VC7_L0_PTE_COUNT * sizeof(ULONG)
                );
                Ext->HwPdePhys[pde] = leafPhys;
                Ext->HwPdeGen[pde]  = leafGen;
                continue;
            }
        }

        if (ForceFullSync || Ext->HwPdePhys[pde] != 0ULL) {
            volatile ULONGLONG *dst64 =
                (volatile ULONGLONG *)&Ext->MmuPtVirt[pde * VC7_L0_PTE_COUNT];
            for (ULONG j = 0; j < (VC7_L0_PTE_COUNT / 2UL); j++) {
                dst64[j] = 0ULL;
            }
            Ext->HwPdePhys[pde] = 0ULL;
            Ext->HwPdeGen[pde]  = 0UL;
        }
    }

    (VOID)Vc7MmuApplyActiveDetileLocked(Ext, RootPdPhys, Ext->MmuPtVirt);
    Ext->ActiveHwPtPhys   = Ext->MmuPtPhys;
    Ext->ActiveRootPdPhys = RootPdPhys;
    Ext->ActiveMmuGen     = curGen;
    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

    __dsb(_ARM64_BARRIER_SY);
    if (InterlockedCompareExchange(&Ext->V3dMmioActive, 0, 0) != 0) {
        Vc7V3dMmuConfigureAndFlush(Ext, V3D_MMU_PAGE_SHIFT);
    }
    (VOID)InterlockedIncrement64(&Ext->MmuSyncCount);
    return TRUE;
}

_Use_decl_annotations_
VOID
Vc7MmuInspectFaultPtes(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONG FaultVioReg,
    PULONG OutHwPte,
    PULONG OutShadowPte
)
{
    KIRQL oldIrql;
    ULONG hwPte = 0xFFFFFFFFUL;
    ULONG shadowPte = 0xEEEEEEEEUL;
    ULONGLONG fullFaultVa;
    ULONG vaBits;
    ULONG vaShift;
    ULONG flatIdx;

    if (OutHwPte != NULL) {
        *OutHwPte = hwPte;
    }
    if (OutShadowPte != NULL) {
        *OutShadowPte = shadowPte;
    }
    if (Ext == NULL) {
        return;
    }

    /* Per Linux v3d_irq.c: V3D_MMU_VIO_ADDR is shifted right by (va_width - 32)
     * (on BCM2712 V3D 7.1, VA_WIDTH=36 -> shift left by 4 bits). */
    vaBits      = 30UL + ((Ext->V3dMmuDebugInfo >> 4) & 0xFUL);
    vaShift     = (vaBits > 32UL && vaBits <= 48UL) ? (vaBits - 32UL) : 0UL;
    fullFaultVa = ((ULONGLONG)FaultVioReg) << vaShift;
    if ((fullFaultVa >> V3D_MMU_PAGE_SHIFT) >= 1048576ULL) {
        if (OutHwPte != NULL) {
            *OutHwPte = 0xBBBBBBBBUL; /* Fault VA >= 4 GB */
        }
        if (OutShadowPte != NULL) {
            *OutShadowPte = 0xBBBBBBBBUL;
        }
        return;
    }
    flatIdx = (ULONG)(fullFaultVa >> V3D_MMU_PAGE_SHIFT);

    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    {
        PULONG activePtVirt = Ext->MmuPtVirt;
        if (Ext->HwPtSlots != NULL && Ext->ActiveHwPtPhys.QuadPart != 0) {
            for (ULONG s = 0; s < Ext->HwPtSlotCount; s++) {
                if (Ext->HwPtSlots[s].PtPhys.QuadPart == Ext->ActiveHwPtPhys.QuadPart &&
                    Ext->HwPtSlots[s].PtVirt != NULL) {
                    activePtVirt = Ext->HwPtSlots[s].PtVirt;
                    break;
                }
            }
        }
        if (activePtVirt != NULL) {
            hwPte = activePtVirt[flatIdx];
        }

        if (fullFaultVa >= VC7_KMD_GPU_VA_START) {
            shadowPte = (Ext->MmuPtVirt != NULL) ? Ext->MmuPtVirt[flatIdx] : 0xFFFFFFFFUL;
        } else if (RootPdPhys != 0ULL && fullFaultVa < (1ULL << VC7_GPU_VA_BITS)) {
            PULONGLONG rootPd = (PULONGLONG)Vc7MmuResolvePtCpuVaLocked(Ext, RootPdPhys);
            if (rootPd != NULL) {
                ULONG pdeIdx = (ULONG)((fullFaultVa >> 22) & (VC7_L1_PDE_COUNT - 1UL));
                ULONG pteIdx = (ULONG)((fullFaultVa >> 12) & (VC7_L0_PTE_COUNT - 1UL));
                ULONGLONG pdEntry = rootPd[pdeIdx];
                if ((pdEntry & 1ULL) == 0ULL) {
                    shadowPte = 0xDDDDDDDDUL; /* PDE not present */
                } else {
                    PULONG leafPt = (PULONG)Vc7MmuResolvePtCpuVaLocked(Ext, pdEntry & ~0xFFFULL);
                    if (leafPt == NULL) {
                        shadowPte = 0xCCCCCCCCUL; /* Leaf shadow missing */
                    } else {
                        shadowPte = leafPt[pteIdx];
                    }
                }
            }
        }
    }
    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

    if (OutHwPte != NULL) {
        *OutHwPte = hwPte;
    }
    if (OutShadowPte != NULL) {
        *OutShadowPte = shadowPte;
    }
}

_Use_decl_annotations_
BOOLEAN
Vc7MmuLookupGpuVa(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG GpuVa,
    PULONGLONG OutPhysAddr,
    PBOOLEAN OutWriteable
)
{
    KIRQL oldIrql;
    PULONGLONG rootPd;
    ULONG pdeIdx;
    ULONG pteIdx;
    ULONGLONG pdEntry;
    PULONG leafPt;
    ULONG hwPte;

    if (OutPhysAddr != NULL) {
        *OutPhysAddr = 0;
    }
    if (OutWriteable != NULL) {
        *OutWriteable = FALSE;
    }
    if (Ext == NULL || RootPdPhys == 0 || GpuVa >= (1ULL << VC7_GPU_VA_BITS)) {
        return FALSE;
    }

    /* Check KMD internal VA range directly from hardware PT if requested */
    if (GpuVa >= VC7_KMD_GPU_VA_START) {
        ULONG idx = (ULONG)(GpuVa >> V3D_MMU_PAGE_SHIFT);
        if (Ext->MmuPtVirt == NULL || idx >= 1048576UL) {
            return FALSE;
        }
        hwPte = Ext->MmuPtVirt[idx];
        if ((hwPte & V3D_PTE_VALID) == 0) {
            return FALSE;
        }
        if (OutPhysAddr != NULL) {
            *OutPhysAddr = (((ULONGLONG)(hwPte & 0x0FFFFFFFUL)) << V3D_MMU_PAGE_SHIFT) | (GpuVa & 0xFFFULL);
        }
        if (OutWriteable != NULL) {
            *OutWriteable = ((hwPte & V3D_PTE_WRITEABLE) != 0) ? TRUE : FALSE;
        }
        return TRUE;
    }

    pdeIdx = (ULONG)((GpuVa >> 22) & (VC7_L1_PDE_COUNT - 1UL));
    pteIdx = (ULONG)((GpuVa >> 12) & (VC7_L0_PTE_COUNT - 1UL));

    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    rootPd = (PULONGLONG)Vc7MmuResolvePtCpuVaLocked(Ext, RootPdPhys);
    if (rootPd == NULL) {
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        return FALSE;
    }
    pdEntry = rootPd[pdeIdx];
    if ((pdEntry & 1ULL) == 0) {
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        return FALSE;
    }
    leafPt = (PULONG)Vc7MmuResolvePtCpuVaLocked(Ext, pdEntry & ~0xFFFULL);
    if (leafPt == NULL) {
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        return FALSE;
    }
    hwPte = leafPt[pteIdx];
    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

    if ((hwPte & V3D_PTE_VALID) == 0) {
        return FALSE;
    }

    if (OutPhysAddr != NULL) {
        *OutPhysAddr = (((ULONGLONG)(hwPte & 0x0FFFFFFFUL)) << V3D_MMU_PAGE_SHIFT) | (GpuVa & 0xFFFULL);
    }
    if (OutWriteable != NULL) {
        *OutWriteable = ((hwPte & V3D_PTE_WRITEABLE) != 0) ? TRUE : FALSE;
    }
    return TRUE;
}

_Use_decl_annotations_
BOOLEAN
Vc7MmuValidateUserRange(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG GpuVa,
    ULONGLONG LengthBytes,
    BOOLEAN RequireWrite
)
{
    ULONGLONG endVa;
    ULONGLONG curPage;
    ULONGLONG lastPage;
    ULONG reqMask;
    KIRQL oldIrql;
    PULONGLONG rootPd;
    BOOLEAN ok = TRUE;

    if (Ext == NULL || RootPdPhys == 0 || LengthBytes == 0) {
        return FALSE;
    }
    if (GpuVa < VC7_USER_GPU_VA_MIN || GpuVa >= VC7_USER_GPU_VA_LIMIT) {
        return FALSE;
    }
    if (LengthBytes > (VC7_USER_GPU_VA_LIMIT - GpuVa)) {
        return FALSE;
    }
    endVa = GpuVa + LengthBytes;

    curPage  = GpuVa & ~0xFFFULL;
    lastPage = (endVa - 1ULL) & ~0xFFFULL;
    reqMask  = RequireWrite ? (V3D_PTE_VALID | V3D_PTE_WRITEABLE) : V3D_PTE_VALID;

    /* Batch validation under a single MmuLock acquisition & per-4MB PDE leaf resolution */
    KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
    rootPd = (PULONGLONG)Vc7MmuResolvePtCpuVaLocked(Ext, RootPdPhys);
    if (rootPd == NULL) {
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
        return FALSE;
    }

    while (curPage <= lastPage) {
        ULONG pdeIdx            = (ULONG)((curPage >> 22) & (VC7_L1_PDE_COUNT - 1UL));
        ULONG startPte          = (ULONG)((curPage >> 12) & (VC7_L0_PTE_COUNT - 1UL));
        ULONGLONG pdeEndPage    = ((curPage >> 22) << 22) + (((ULONGLONG)(VC7_L0_PTE_COUNT - 1UL)) << 12);
        ULONGLONG chunkLastPage = (lastPage < pdeEndPage) ? lastPage : pdeEndPage;
        ULONG endPte            = (ULONG)((chunkLastPage >> 12) & (VC7_L0_PTE_COUNT - 1UL));
        ULONGLONG pdEntry       = rootPd[pdeIdx];
        PULONG leafPt;

        if ((pdEntry & 1ULL) == 0) {
            ok = FALSE;
            break;
        }
        leafPt = (PULONG)Vc7MmuResolvePtCpuVaLocked(Ext, pdEntry & ~0xFFFULL);
        if (leafPt == NULL) {
            ok = FALSE;
            break;
        }
        {
            ULONG pte = startPte;
            ULONGLONG reqMask64 = ((ULONGLONG)reqMask << 32) | (ULONGLONG)reqMask;
            if ((pte & 1UL) != 0) {
                if ((leafPt[pte] & reqMask) != reqMask) {
                    ok = FALSE;
                }
                pte++;
            }
            if (ok) {
                for (; (pte + 1UL) <= endPte; pte += 2UL) {
                    ULONGLONG pair = *(const ULONGLONG *)&leafPt[pte];
                    if ((pair & reqMask64) != reqMask64) {
                        ok = FALSE;
                        break;
                    }
                }
            }
            if (ok && pte <= endPte) {
                if ((leafPt[pte] & reqMask) != reqMask) {
                    ok = FALSE;
                }
            }
        }
        if (!ok) {
            break;
        }
        curPage = chunkLastPage + V3D_MMU_PAGE_SIZE;
    }

    KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
    return ok;
}

_Use_decl_annotations_
BOOLEAN
Vc7MmuValidateUserRangeCached(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG GpuVa,
    ULONGLONG LengthBytes,
    BOOLEAN RequireWrite,
    PVC7_PKT_VALID_CACHE Cache
)
{
    ULONGLONG endVa;
    ULONGLONG pageBase;
    ULONGLONG pageEnd;

    if (Ext == NULL || RootPdPhys == 0ULL || LengthBytes == 0ULL ||
        GpuVa < VC7_USER_GPU_VA_MIN || GpuVa >= VC7_USER_GPU_VA_LIMIT ||
        LengthBytes > (VC7_USER_GPU_VA_LIMIT - GpuVa)) {
        return FALSE;
    }

    endVa = GpuVa + LengthBytes;
    if (Cache != NULL) {
        for (ULONG s = 0UL; s < VC7_VALID_SPAN_SLOTS; s++) {
            const VC7_VALID_VA_SPAN *sp = &Cache->Spans[s];
            if (sp->EndVa > sp->BaseVa &&
                GpuVa >= sp->BaseVa &&
                endVa <= sp->EndVa &&
                (!RequireWrite || sp->Writeable)) {
                return TRUE;
            }
        }
    }

    if (!Vc7MmuValidateUserRange(Ext, RootPdPhys, GpuVa, LengthBytes, RequireWrite)) {
        return FALSE;
    }

    if (Cache != NULL) {
        ULONG slot;
        pageBase = GpuVa & ~0xFFFULL;
        pageEnd  = ((endVa - 1ULL) & ~0xFFFULL) + (ULONGLONG)V3D_MMU_PAGE_SIZE;
        /* Upgrade existing matching span to writeable if re-validated with RequireWrite */
        for (ULONG s = 0UL; s < VC7_VALID_SPAN_SLOTS; s++) {
            if (Cache->Spans[s].BaseVa == pageBase && Cache->Spans[s].EndVa == pageEnd) {
                if (RequireWrite) {
                    Cache->Spans[s].Writeable = TRUE;
                }
                return TRUE;
            }
        }
        slot = Cache->NextSpanSlot % VC7_VALID_SPAN_SLOTS;
        Cache->NextSpanSlot          = slot + 1UL;
        Cache->Spans[slot].BaseVa    = pageBase;
        Cache->Spans[slot].EndVa     = pageEnd;
        Cache->Spans[slot].Writeable = RequireWrite;
    }

    return TRUE;
}

/* =========================================================================
 * ARM64 _CCA=0 Explicit Cache Maintenance (DC CIVAC / DC IVAC)
 * ========================================================================= */

_Use_decl_annotations_
VOID
Vc7CacheCleanInvalidateRange(
    PVC7_DEVICE_EXTENSION Ext,
    PVOID Va,
    SIZE_T Bytes
)
{
    ULONG line;
    ULONG_PTR start;
    ULONG_PTR end;

    if (Ext == NULL || Va == NULL || Bytes == 0) {
        return;
    }

    line  = (Ext->DcacheLineBytes >= 16UL) ? Ext->DcacheLineBytes : 64UL;
    start = ((ULONG_PTR)Va) & ~((ULONG_PTR)line - 1ULL);
    end   = ((ULONG_PTR)Va) + Bytes;

    __dsb(_ARM64_BARRIER_SY);
    for (ULONG_PTR addr = start; addr < end; addr += line) {
        (VOID)__sys(VC7_ARM64_DC_CIVAC, (__int64)addr);
    }
    __dsb(_ARM64_BARRIER_SY);
    (VOID)InterlockedAdd64(&Ext->CachedCleanBytes, (LONGLONG)Bytes);
}

_Use_decl_annotations_
VOID
Vc7CacheInvalidateRange(
    PVC7_DEVICE_EXTENSION Ext,
    PVOID Va,
    SIZE_T Bytes
)
{
    ULONG line;
    ULONG_PTR rawStart;
    ULONG_PTR rawEnd;
    ULONG_PTR alignedStart;
    ULONG_PTR alignedEnd;

    if (Ext == NULL || Va == NULL || Bytes == 0) {
        return;
    }

    line         = (Ext->DcacheLineBytes >= 16UL) ? Ext->DcacheLineBytes : 64UL;
    rawStart     = (ULONG_PTR)Va;
    rawEnd       = rawStart + Bytes;
    alignedStart = (rawStart + (line - 1ULL)) & ~((ULONG_PTR)line - 1ULL);
    alignedEnd   = rawEnd & ~((ULONG_PTR)line - 1ULL);

    __dsb(_ARM64_BARRIER_SY);
    /* Clean+Invalidate unaligned head/tail boundary lines so adjacent unrelated data is preserved */
    if (rawStart < alignedStart) {
        (VOID)__sys(VC7_ARM64_DC_CIVAC, (__int64)(rawStart & ~((ULONG_PTR)line - 1ULL)));
    }
    for (ULONG_PTR addr = alignedStart; addr < alignedEnd; addr += line) {
        (VOID)__sys(VC7_ARM64_DC_IVAC, (__int64)addr);
    }
    if (alignedEnd < rawEnd && (alignedEnd >= alignedStart || (rawStart & ~((ULONG_PTR)line - 1ULL)) != alignedEnd)) {
        (VOID)__sys(VC7_ARM64_DC_CIVAC, (__int64)alignedEnd);
    }
    __dsb(_ARM64_BARRIER_SY);
    (VOID)InterlockedAdd64(&Ext->CachedInvalBytes, (LONGLONG)Bytes);
}

#define VC7_MDL_BATCH_PAGES     32UL
#define VC7_MDL_STORAGE_BYTES   (sizeof(MDL) + (sizeof(PFN_NUMBER) * VC7_MDL_BATCH_PAGES))

static BOOLEAN
Vc7PhysIsInLocalVram(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONGLONG PhysAddr
)
{
    ULONGLONG vramBase = (ULONGLONG)Ext->LocalVramPhys.QuadPart;
    return (Ext->LocalVramVirt != NULL &&
            PhysAddr >= vramBase &&
            PhysAddr < (vramBase + (ULONGLONG)Ext->LocalVramBytes))
               ? TRUE
               : FALSE;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
FORCEINLINE VOID
Vc7YieldWhileDxgkDpcActive(
    _In_ const VC7_DEVICE_EXTENSION *Ext
)
{
    for (ULONG sp = 0UL;
         sp < 512UL && InterlockedCompareExchange((volatile LONG *)&Ext->InDxgkDpc, 0L, 0L) != 0L;
         sp++) {
        __yield();
    }
}

static NTSTATUS
Vc7MmuMapGpuBatch(
    _In_ PVC7_DEVICE_EXTENSION Ext,
    _In_ ULONGLONG RootPdPhys,
    _In_ ULONGLONG GpuVa,
    _In_ ULONGLONG MaxBytes,
    _In_ BOOLEAN RequireWrite,
    _In_ BOOLEAN CacheMaintOnly,
    _Out_writes_bytes_to_(VC7_MDL_STORAGE_BYTES, 0) PVOID MdlStorage,
    _Out_ PVOID *OutAccessVa,
    _Out_ PVOID *OutMdlBaseVa,
    _Out_ PSIZE_T OutBatchBytes,
    _Out_ PBOOLEAN OutIsWc,
    _Out_ PBOOLEAN OutMdlMapped
)
{
    ULONGLONG pa0 = 0;
    BOOLEAN w0 = FALSE;
    ULONG firstOff = (ULONG)(GpuVa & 0xFFFULL);
    ULONGLONG pagePhys[VC7_MDL_BATCH_PAGES];
    ULONG pageCount = 0;
    SIZE_T accumBytes = 0;
    PMDL mdl;
    PPFN_NUMBER pfns;
    PVOID baseVa;

    *OutAccessVa   = NULL;
    *OutMdlBaseVa  = NULL;
    *OutBatchBytes = 0;
    *OutIsWc       = FALSE;
    *OutMdlMapped  = FALSE;

    if (MaxBytes == 0 || Ext == NULL || RootPdPhys == 0 || GpuVa >= VC7_USER_GPU_VA_LIMIT) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Resolve up to 32 contiguous GPU VA pages under a single MmuLock acquisition */
    {
        KIRQL oldIrql;
        ULONG reqMask = RequireWrite ? (V3D_PTE_VALID | V3D_PTE_WRITEABLE) : V3D_PTE_VALID;
        const ULONGLONG *rootPd;
        ULONG curPdeIdx = 0xFFFFFFFFUL;
        const ULONG *leaf = NULL;

        KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
        rootPd = (const ULONGLONG *)Vc7MmuResolvePtCpuVaLocked(Ext, RootPdPhys);
        if (rootPd != NULL) {
            ULONG pde0 = (ULONG)((GpuVa >> 22) & (VC7_L1_PDE_COUNT - 1UL));
            ULONG pte0 = (ULONG)((GpuVa >> 12) & (VC7_L0_PTE_COUNT - 1UL));
            ULONGLONG pdeVal0 = rootPd[pde0];
            if ((pdeVal0 & 1ULL) != 0ULL) {
                leaf = (const ULONG *)Vc7MmuResolvePtCpuVaLocked(Ext, pdeVal0 & ~0xFFFULL);
                curPdeIdx = pde0;
            }
            if (leaf != NULL && (leaf[pte0] & reqMask) == reqMask) {
                pa0 = (((ULONGLONG)(leaf[pte0] & 0x0FFFFFFFUL)) << V3D_MMU_PAGE_SHIFT) | (GpuVa & 0xFFFULL);
                w0  = TRUE;
                if (!Vc7PhysIsInLocalVram(Ext, pa0)) {
                    pagePhys[0] = pa0 & ~0xFFFULL;
                    pageCount   = 1UL;
                    accumBytes  = (SIZE_T)min(MaxBytes, (ULONGLONG)(V3D_MMU_PAGE_SIZE - firstOff));

                    while (pageCount < VC7_MDL_BATCH_PAGES && (ULONGLONG)accumBytes < MaxBytes) {
                        ULONGLONG nextVa = (GpuVa & ~0xFFFULL) + ((ULONGLONG)pageCount * V3D_MMU_PAGE_SIZE);
                        ULONG pdeIdx, pteIdx, hwPte;
                        ULONGLONG paN;

                        if (nextVa >= VC7_USER_GPU_VA_LIMIT) {
                            break;
                        }
                        pdeIdx = (ULONG)((nextVa >> 22) & (VC7_L1_PDE_COUNT - 1UL));
                        pteIdx = (ULONG)((nextVa >> 12) & (VC7_L0_PTE_COUNT - 1UL));
                        if (pdeIdx != curPdeIdx) {
                            ULONGLONG pdeVal = rootPd[pdeIdx];
                            leaf = ((pdeVal & 1ULL) != 0ULL)
                                       ? (const ULONG *)Vc7MmuResolvePtCpuVaLocked(Ext, pdeVal & ~0xFFFULL)
                                       : NULL;
                            curPdeIdx = pdeIdx;
                        }
                        if (leaf == NULL) {
                            break;
                        }
                        hwPte = leaf[pteIdx];
                        if ((hwPte & reqMask) != reqMask) {
                            break;
                        }
                        paN = ((ULONGLONG)(hwPte & 0x0FFFFFFFUL)) << V3D_MMU_PAGE_SHIFT;
                        if (Vc7PhysIsInLocalVram(Ext, paN)) {
                            break;
                        }
                        pagePhys[pageCount] = paN;
                        pageCount++;
                        accumBytes += (SIZE_T)min(MaxBytes - (ULONGLONG)accumBytes, (ULONGLONG)V3D_MMU_PAGE_SIZE);
                    }
                } else {
                    /* Coalesce physically contiguous LocalVram (Segment 1) pages up to 128 KB under one MmuLock */
                    ULONGLONG prevPagePa = pa0 & ~0xFFFULL;
                    ULONG vramPages      = 1UL;
                    accumBytes           = (SIZE_T)min(MaxBytes, (ULONGLONG)(V3D_MMU_PAGE_SIZE - firstOff));

                    while (vramPages < VC7_MDL_BATCH_PAGES && (ULONGLONG)accumBytes < MaxBytes) {
                        ULONGLONG nextVa = (GpuVa & ~0xFFFULL) + ((ULONGLONG)vramPages * V3D_MMU_PAGE_SIZE);
                        ULONG pdeIdx, pteIdx, hwPte;
                        ULONGLONG paN;

                        if (nextVa >= VC7_USER_GPU_VA_LIMIT) {
                            break;
                        }
                        pdeIdx = (ULONG)((nextVa >> 22) & (VC7_L1_PDE_COUNT - 1UL));
                        pteIdx = (ULONG)((nextVa >> 12) & (VC7_L0_PTE_COUNT - 1UL));
                        if (pdeIdx != curPdeIdx) {
                            ULONGLONG pdeVal = rootPd[pdeIdx];
                            leaf = ((pdeVal & 1ULL) != 0ULL)
                                       ? (const ULONG *)Vc7MmuResolvePtCpuVaLocked(Ext, pdeVal & ~0xFFFULL)
                                       : NULL;
                            curPdeIdx = pdeIdx;
                        }
                        if (leaf == NULL) {
                            break;
                        }
                        hwPte = leaf[pteIdx];
                        if ((hwPte & reqMask) != reqMask) {
                            break;
                        }
                        paN = ((ULONGLONG)(hwPte & 0x0FFFFFFFUL)) << V3D_MMU_PAGE_SHIFT;
                        if (paN != (prevPagePa + V3D_MMU_PAGE_SIZE) || !Vc7PhysIsInLocalVram(Ext, paN)) {
                            break;
                        }
                        prevPagePa = paN;
                        vramPages++;
                        accumBytes += (SIZE_T)min(MaxBytes - (ULONGLONG)accumBytes, (ULONGLONG)V3D_MMU_PAGE_SIZE);
                    }
                }
            }
        }
        KeReleaseSpinLock(&Ext->MmuLock, oldIrql);
    }

    if (!w0) {
        return STATUS_ACCESS_VIOLATION;
    }

    if (pageCount == 0UL) {
        ULONGLONG vramBase = (ULONGLONG)Ext->LocalVramPhys.QuadPart;
        SIZE_T chunk = (accumBytes > 0)
                           ? accumBytes
                           : (SIZE_T)min(MaxBytes, (ULONGLONG)(V3D_MMU_PAGE_SIZE - firstOff));
        *OutIsWc       = TRUE;
        *OutBatchBytes = chunk;
        *OutAccessVa   = CacheMaintOnly ? NULL : ((PUCHAR)Ext->LocalVramVirt + (SIZE_T)(pa0 - vramBase));
        return STATUS_SUCCESS;
    }

    mdl = (PMDL)MdlStorage;
    RtlZeroMemory(MdlStorage, sizeof(MDL) + (sizeof(PFN_NUMBER) * pageCount));
    MmInitializeMdl(mdl, NULL, (SIZE_T)pageCount * PAGE_SIZE);
    mdl->MdlFlags = MDL_PAGES_LOCKED;
    pfns = MmGetMdlPfnArray(mdl);
    for (ULONG i = 0; i < pageCount; i++) {
        pfns[i] = (PFN_NUMBER)(pagePhys[i] >> PAGE_SHIFT);
    }

    Vc7YieldWhileDxgkDpcActive(Ext);
    baseVa = MmMapLockedPagesSpecifyCache(
        mdl,
        KernelMode,
        MmCached,
        NULL,
        FALSE,
        (ULONG)(HighPagePriority | MdlMappingNoExecute)
    );
    if (baseVa != NULL) {
        *OutIsWc       = FALSE;
        *OutMdlMapped  = TRUE;
        *OutMdlBaseVa  = baseVa;
        *OutAccessVa   = (PUCHAR)baseVa + firstOff;
        *OutBatchBytes = accumBytes;
        return STATUS_SUCCESS;
    }

    if (CacheMaintOnly) {
        /* PFNs are WriteCombined / NonCached in MmPfnDatabase; no CPU data-cache maintenance needed */
        *OutIsWc       = TRUE;
        *OutMdlMapped  = FALSE;
        *OutMdlBaseVa  = NULL;
        *OutAccessVa   = NULL;
        *OutBatchBytes = accumBytes;
        return STATUS_SUCCESS;
    }

    mdl->MdlFlags = MDL_PAGES_LOCKED;
    Vc7YieldWhileDxgkDpcActive(Ext);
    baseVa = MmMapLockedPagesSpecifyCache(
        mdl,
        KernelMode,
        MmWriteCombined,
        NULL,
        FALSE,
        (ULONG)(HighPagePriority | MdlMappingNoExecute)
    );
    if (baseVa == NULL) {
        mdl->MdlFlags = MDL_PAGES_LOCKED;
        Vc7YieldWhileDxgkDpcActive(Ext);
        baseVa = MmMapLockedPagesSpecifyCache(
            mdl,
            KernelMode,
            MmNonCached,
            NULL,
            FALSE,
            (ULONG)(HighPagePriority | MdlMappingNoExecute)
        );
    }
    if (baseVa == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    *OutIsWc       = TRUE;
    *OutMdlMapped  = TRUE;
    *OutMdlBaseVa  = baseVa;
    *OutAccessVa   = (PUCHAR)baseVa + firstOff;
    *OutBatchBytes = accumBytes;
    return STATUS_SUCCESS;
}

#define VC7_CACHE_MAINT_LARGE_PAGES 1024UL

_Use_decl_annotations_
VOID
Vc7MmuCacheMaintainGpuRange(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG GpuVa,
    ULONGLONG LengthBytes,
    BOOLEAN InvalidateOnly
)
{
    ULONGLONG cur = GpuVa;
    ULONGLONG rem = LengthBytes;
    DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) UCHAR mdlStorage[VC7_MDL_STORAGE_BYTES];

    if (Ext == NULL || RootPdPhys == 0 || LengthBytes == 0 ||
        GpuVa >= VC7_USER_GPU_VA_LIMIT) {
        return;
    }
    if (rem > (VC7_USER_GPU_VA_LIMIT - GpuVa)) {
        rem = VC7_USER_GPU_VA_LIMIT - GpuVa;
    }

    /* Fast 4-MB (1024-page) single-MmuLock batch path: cuts SystemPte TLBI shootdowns 32x
     * and pauses DSU snoops / MmUnmapLockedPages TLBIs during CPU 3's ~12 us Vc7DpcRoutine. */
    if (Ext->CacheMaintMdl != NULL &&
        rem > (ULONGLONG)(VC7_MDL_BATCH_PAGES * V3D_MMU_PAGE_SIZE) &&
        InterlockedCompareExchange(&Ext->CacheMaintMdlBusy, 1L, 0L) == 0L) {
        PMDL bigMdl      = (PMDL)Ext->CacheMaintMdl;
        PPFN_NUMBER pfns = MmGetMdlPfnArray(bigMdl);

        while (rem > 0ULL) {
            ULONG firstOff    = (ULONG)(cur & 0xFFFULL);
            ULONG pageCount   = 0UL;
            ULONG skipPages   = 0UL;
            SIZE_T accumBytes = 0;
            SIZE_T skipBytes  = 0;
            KIRQL oldIrql;

            RtlZeroMemory(bigMdl, sizeof(MDL));
            KeAcquireSpinLock(&Ext->MmuLock, &oldIrql);
            {
                const ULONGLONG *rootPd = (const ULONGLONG *)Vc7MmuResolvePtCpuVaLocked(Ext, RootPdPhys);
                ULONG curPdeIdx  = 0xFFFFFFFFUL;
                const ULONG *leaf = NULL;

                while (rootPd != NULL &&
                       pageCount < VC7_CACHE_MAINT_LARGE_PAGES &&
                       skipPages < 4096UL &&
                       (ULONGLONG)(accumBytes + skipBytes) < rem) {
                    ULONGLONG va = (skipBytes > 0)
                                       ? ((cur + (ULONGLONG)skipBytes) & ~0xFFFULL)
                                       : ((pageCount == 0UL)
                                              ? (cur & ~0xFFFULL)
                                              : ((cur & ~0xFFFULL) + ((ULONGLONG)pageCount * V3D_MMU_PAGE_SIZE)));
                    ULONG pdeIdx, pteIdx, hwPte;
                    ULONGLONG pa;

                    if (va >= VC7_USER_GPU_VA_LIMIT) {
                        break;
                    }
                    pdeIdx = (ULONG)((va >> 22) & (VC7_L1_PDE_COUNT - 1UL));
                    pteIdx = (ULONG)((va >> 12) & (VC7_L0_PTE_COUNT - 1UL));
                    if (pdeIdx != curPdeIdx) {
                        ULONGLONG pdeVal = rootPd[pdeIdx];
                        if ((pdeVal & 1ULL) == 0ULL) {
                            leaf = NULL;
                        } else {
                            leaf = (const ULONG *)Vc7MmuResolvePtCpuVaLocked(Ext, pdeVal & ~0xFFFULL);
                        }
                        curPdeIdx = pdeIdx;
                    }
                    if (leaf == NULL) {
                        break;
                    }
                    hwPte = leaf[pteIdx];
                    if ((hwPte & V3D_PTE_VALID) == 0UL) {
                        break;
                    }
                    pa = ((ULONGLONG)(hwPte & 0x0FFFFFFFUL)) << V3D_MMU_PAGE_SHIFT;
                    if (Vc7PhysIsInLocalVram(Ext, pa)) {
                        if (pageCount == 0UL) {
                            ULONG stepOff = (skipBytes == 0) ? firstOff : 0UL;
                            SIZE_T step   = (SIZE_T)min(rem - (ULONGLONG)skipBytes,
                                                        (ULONGLONG)(V3D_MMU_PAGE_SIZE - stepOff));
                            skipBytes += step;
                            skipPages++;
                            continue;
                        }
                        break;
                    }
                    if (skipBytes > 0) {
                        break;
                    }
                    pfns[pageCount] = (PFN_NUMBER)(pa >> PAGE_SHIFT);
                    {
                        SIZE_T step = (pageCount == 0UL)
                                          ? (SIZE_T)min(rem, (ULONGLONG)(V3D_MMU_PAGE_SIZE - firstOff))
                                          : (SIZE_T)min(rem - (ULONGLONG)accumBytes, (ULONGLONG)V3D_MMU_PAGE_SIZE);
                        accumBytes += step;
                    }
                    pageCount++;
                }
            }
            KeReleaseSpinLock(&Ext->MmuLock, oldIrql);

            if (pageCount == 0UL || accumBytes == 0) {
                SIZE_T skip = (skipBytes > 0)
                                  ? skipBytes
                                  : (SIZE_T)min(rem, (ULONGLONG)(V3D_MMU_PAGE_SIZE - firstOff));
                cur += skip;
                rem -= skip;
                continue;
            }

            MmInitializeMdl(bigMdl, NULL, (SIZE_T)pageCount * PAGE_SIZE);
            bigMdl->MdlFlags = MDL_PAGES_LOCKED;

            Vc7YieldWhileDxgkDpcActive(Ext);
            {
                PVOID baseVa = MmMapLockedPagesSpecifyCache(
                    bigMdl,
                    KernelMode,
                    MmCached,
                    NULL,
                    FALSE,
                    (ULONG)(HighPagePriority | MdlMappingNoExecute)
                );
                if (baseVa != NULL) {
                    PUCHAR pVa    = (PUCHAR)baseVa + firstOff;
                    SIZE_T left   = accumBytes;
                    const SIZE_T kSlice = 131072ULL; /* 128 KB between DxgkDpc yield checks */
                    while (left > 0) {
                        SIZE_T chunk = (left > kSlice) ? kSlice : left;
                        Vc7YieldWhileDxgkDpcActive(Ext);
                        if (InvalidateOnly) {
                            Vc7CacheInvalidateRange(Ext, pVa, chunk);
                        } else {
                            Vc7CacheCleanInvalidateRange(Ext, pVa, chunk);
                        }
                        pVa  += chunk;
                        left -= chunk;
                    }
                    Vc7YieldWhileDxgkDpcActive(Ext);
                    MmUnmapLockedPages(baseVa, bigMdl);
                }
            }

            cur += accumBytes;
            rem -= accumBytes;
        }

        (VOID)InterlockedExchange(&Ext->CacheMaintMdlBusy, 0L);
        return;
    }

    while (rem > 0) {
        PVOID accessVa = NULL;
        PVOID mdlBaseVa = NULL;
        SIZE_T batchBytes = 0;
        BOOLEAN isWc = FALSE;
        BOOLEAN mdlMapped = FALSE;
        NTSTATUS st = Vc7MmuMapGpuBatch(
            Ext,
            RootPdPhys,
            cur,
            rem,
            FALSE,
            TRUE,
            mdlStorage,
            &accessVa,
            &mdlBaseVa,
            &batchBytes,
            &isWc,
            &mdlMapped
        );
        if (!NT_SUCCESS(st) || batchBytes == 0) {
            ULONG pageOff = (ULONG)(cur & 0xFFFULL);
            SIZE_T skip = (SIZE_T)min(rem, (ULONGLONG)(V3D_MMU_PAGE_SIZE - pageOff));
            cur += skip;
            rem -= skip;
            continue;
        }
        if (accessVa != NULL && !isWc) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            if (InvalidateOnly) {
                Vc7CacheInvalidateRange(Ext, accessVa, batchBytes);
            } else {
                Vc7CacheCleanInvalidateRange(Ext, accessVa, batchBytes);
            }
        }
        if (mdlMapped) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            MmUnmapLockedPages(mdlBaseVa, (PMDL)mdlStorage);
        }
        cur += batchBytes;
        rem -= batchBytes;
    }
}

_Use_decl_annotations_
NTSTATUS
Vc7MmuCopyFromGpuVa(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG SrcGpuVa,
    PVOID DstKernelBuf,
    SIZE_T Bytes
)
{
    ULONGLONG cur = SrcGpuVa;
    PUCHAR dst = (PUCHAR)DstKernelBuf;
    SIZE_T rem = Bytes;
    DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) UCHAR mdlStorage[VC7_MDL_STORAGE_BYTES];

    if (Ext == NULL || RootPdPhys == 0 || DstKernelBuf == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    while (rem > 0) {
        PVOID accessVa = NULL;
        PVOID mdlBaseVa = NULL;
        SIZE_T batchBytes = 0;
        BOOLEAN isWc = FALSE;
        BOOLEAN mdlMapped = FALSE;
        NTSTATUS st = Vc7MmuMapGpuBatch(
            Ext,
            RootPdPhys,
            cur,
            (ULONGLONG)rem,
            FALSE,
            FALSE,
            mdlStorage,
            &accessVa,
            &mdlBaseVa,
            &batchBytes,
            &isWc,
            &mdlMapped
        );
        if (!NT_SUCCESS(st) || accessVa == NULL || batchBytes == 0) {
            return NT_SUCCESS(st) ? STATUS_ACCESS_VIOLATION : st;
        }
        RtlCopyMemory(dst, accessVa, batchBytes);
        if (mdlMapped) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            MmUnmapLockedPages(mdlBaseVa, (PMDL)mdlStorage);
        }
        cur += batchBytes;
        dst += batchBytes;
        rem -= batchBytes;
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Vc7MmuCopyToGpuVa(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG DstGpuVa,
    CONST VOID *SrcKernelBuf,
    SIZE_T Bytes
)
{
    ULONGLONG cur = DstGpuVa;
    CONST UCHAR *src = (CONST UCHAR *)SrcKernelBuf;
    SIZE_T rem = Bytes;
    DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) UCHAR mdlStorage[VC7_MDL_STORAGE_BYTES];

    if (Ext == NULL || RootPdPhys == 0 || SrcKernelBuf == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    while (rem > 0) {
        PVOID accessVa = NULL;
        PVOID mdlBaseVa = NULL;
        SIZE_T batchBytes = 0;
        BOOLEAN isWc = FALSE;
        BOOLEAN mdlMapped = FALSE;
        NTSTATUS st = Vc7MmuMapGpuBatch(
            Ext,
            RootPdPhys,
            cur,
            (ULONGLONG)rem,
            TRUE,
            FALSE,
            mdlStorage,
            &accessVa,
            &mdlBaseVa,
            &batchBytes,
            &isWc,
            &mdlMapped
        );
        if (!NT_SUCCESS(st) || accessVa == NULL || batchBytes == 0) {
            return NT_SUCCESS(st) ? STATUS_ACCESS_VIOLATION : st;
        }
        RtlCopyMemory(accessVa, src, batchBytes);
        if (!isWc) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            Vc7CacheCleanInvalidateRange(Ext, accessVa, batchBytes);
        }
        if (mdlMapped) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            MmUnmapLockedPages(mdlBaseVa, (PMDL)mdlStorage);
        }
        cur += batchBytes;
        src += batchBytes;
        rem -= batchBytes;
    }

    __dsb(_ARM64_BARRIER_SY);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Vc7MmuFillGpuVa32(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG DstGpuVa,
    ULONGLONG ByteCount,
    ULONG Pattern32
)
{
    ULONGLONG cur = DstGpuVa;
    ULONGLONG rem = ByteCount;
    DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) UCHAR mdlStorage[VC7_MDL_STORAGE_BYTES];

    if (Ext == NULL || RootPdPhys == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    while (rem > 0) {
        PVOID accessVa = NULL;
        PVOID mdlBaseVa = NULL;
        SIZE_T batchBytes = 0;
        BOOLEAN isWc = FALSE;
        BOOLEAN mdlMapped = FALSE;
        NTSTATUS st;

        Vc7YieldWhileDxgkDpcActive(Ext);
        st = Vc7MmuMapGpuBatch(
            Ext,
            RootPdPhys,
            cur,
            rem,
            TRUE,
            FALSE,
            mdlStorage,
            &accessVa,
            &mdlBaseVa,
            &batchBytes,
            &isWc,
            &mdlMapped
        );
        if (!NT_SUCCESS(st) || accessVa == NULL || batchBytes == 0) {
            return NT_SUCCESS(st) ? STATUS_ACCESS_VIOLATION : st;
        }
        if (Pattern32 == 0UL) {
            RtlZeroMemory(accessVa, batchBytes);
        } else if (((Pattern32 & 0xFFUL) * 0x01010101UL) == Pattern32) {
            RtlFillMemory(accessVa, batchBytes, (UCHAR)(Pattern32 & 0xFFUL));
        } else if (((ULONG_PTR)accessVa & 3ULL) == 0 && (batchBytes & 3ULL) == 0) {
            PULONG p32 = (PULONG)accessVa;
            SIZE_T words = batchBytes / sizeof(ULONG);
            for (SIZE_T w = 0; w < words; w++) {
                p32[w] = Pattern32;
            }
        } else {
            RtlFillMemory(accessVa, batchBytes, (UCHAR)(Pattern32 & 0xFFUL));
        }
        if (!isWc) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            Vc7CacheCleanInvalidateRange(Ext, accessVa, batchBytes);
        }
        if (mdlMapped) {
            Vc7YieldWhileDxgkDpcActive(Ext);
            MmUnmapLockedPages(mdlBaseVa, (PMDL)mdlStorage);
        }
        cur += batchBytes;
        rem -= batchBytes;
    }

    __dsb(_ARM64_BARRIER_SY);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Vc7MmuCopyGpuToGpuSw(
    PVC7_DEVICE_EXTENSION Ext,
    ULONGLONG RootPdPhys,
    ULONGLONG SrcGpuVa,
    ULONGLONG DstGpuVa,
    ULONGLONG ByteCount
)
{
    ULONGLONG sCur = SrcGpuVa;
    ULONGLONG dCur = DstGpuVa;
    ULONGLONG rem  = ByteCount;
    UCHAR stackBuf[1024];
    NTSTATUS status = STATUS_SUCCESS;

    if (Ext == NULL || RootPdPhys == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    while (rem > 0) {
        SIZE_T chunk = (SIZE_T)min(rem, (ULONGLONG)sizeof(stackBuf));
        status = Vc7MmuCopyFromGpuVa(Ext, RootPdPhys, sCur, stackBuf, chunk);
        if (!NT_SUCCESS(status)) {
            break;
        }
        status = Vc7MmuCopyToGpuVa(Ext, RootPdPhys, dCur, stackBuf, chunk);
        if (!NT_SUCCESS(status)) {
            break;
        }
        sCur += chunk;
        dCur += chunk;
        rem  -= chunk;
    }

    if (NT_SUCCESS(status)) {
        __dsb(_ARM64_BARRIER_SY);
    }
    return status;
}
