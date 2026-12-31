/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files in memory
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

VOID
ExInitFcb(PFCB Fcb, PVCB Vcb, CSHORT Type)
{
    RtlZeroMemory(Fcb, sizeof(*Fcb));
    ExInitializeFastMutex(&Fcb->HeaderMutex);
    FsRtlSetupAdvancedHeader(&Fcb->Header, &Fcb->HeaderMutex);
    Fcb->Header.NodeTypeCode = Type;
    Fcb->Header.NodeByteSize = sizeof(FCB);
    Fcb->Header.Resource = &Fcb->Main;
    Fcb->Header.PagingIoResource = &Fcb->Paging;
    Fcb->Header.IsFastIoPossible = FastIoIsNotPossible;
    ExInitializeResourceLite(&Fcb->Main);
    ExInitializeResourceLite(&Fcb->Paging);
    ExInitializeResourceLite(&Fcb->ExtendLock);
    FsRtlInitializeFileLock(&Fcb->FileLock, NULL, NULL);
    InitializeListHead(&Fcb->Children);
    Fcb->Vcb = Vcb;
}

VOID
ExUninitFcb(PFCB Fcb)
{
    FsRtlTeardownPerStreamContexts(&Fcb->Header);
    FsRtlUninitializeFileLock(&Fcb->FileLock);
    ExDeleteResourceLite(&Fcb->Main);
    ExDeleteResourceLite(&Fcb->Paging);
    ExDeleteResourceLite(&Fcb->ExtendLock);
    if (Fcb->Name.Buffer) ExFreePoolWithTag(Fcb->Name.Buffer, EX_TAG);
}

/* Vcb->Lock is held in the following ones */

PFCB
ExFindChild(PFCB Dir, ULONG Entry)
{
    PLIST_ENTRY e;
    for (e = Dir->Children.Flink; e != &Dir->Children; e = e->Flink)
    {
        PFCB Fcb = CONTAINING_RECORD(e, FCB, Link);
        if (Fcb->Node.entry == Entry && !Fcb->Node.deleted) return Fcb;
    }
    return NULL;
}

NTSTATUS
ExSetFcbName(PFCB Fcb, PCWCH Name, ULONG Chars)
{
    PWCH p = ExAllocatePoolWithTag(PagedPool, (Chars + 1) * sizeof(WCHAR), EX_TAG);
    if (!p) return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(p, Name, Chars * sizeof(WCHAR));
    p[Chars] = 0;
    if (Fcb->Name.Buffer) ExFreePoolWithTag(Fcb->Name.Buffer, EX_TAG);
    Fcb->Name.Buffer = p;
    Fcb->Name.Length = (USHORT)(Chars * sizeof(WCHAR));
    Fcb->Name.MaximumLength = Fcb->Name.Length + sizeof(WCHAR);
    return STATUS_SUCCESS;
}

VOID
ExSizesFromNode(PFCB Fcb)
{
    Fcb->Header.AllocationSize.QuadPart = (ULONGLONG)Fcb->Node.nclu << Fcb->Vcb->Vol.csize_bits;
    Fcb->Header.FileSize.QuadPart = Fcb->Node.size;
    Fcb->Header.ValidDataLength.QuadPart = Fcb->Node.valid;
}

/* Comes back with no reference of its own */
PFCB
ExNewChild(PFCB Dir, const EXINFO *Info)
{
    PFCB Fcb = ExAllocatePoolWithTag(NonPagedPool, sizeof(FCB), EX_TAG);
    if (!Fcb) return NULL;
    ExInitFcb(Fcb, Dir->Vcb, NODE_FILE);
    if (!NT_SUCCESS(ExSetFcbName(Fcb, (PCWCH)Info->name, Info->name_len)))
    {
        ExUninitFcb(Fcb);
        ExFreePoolWithTag(Fcb, EX_TAG);
        return NULL;
    }
    exfat_node_init(&Fcb->Node, &Dir->Vcb->Root->Node, Info);
    Fcb->Node.parent = &Dir->Node;
    Fcb->Node.owner = Fcb;
    Fcb->Parent = Dir;
    Dir->Refs++;
    InsertTailList(&Dir->Children, &Fcb->Link);
    ExSizesFromNode(Fcb);
    if (!IS_DIR(Fcb)) Fcb->Header.IsFastIoPossible = FastIoIsPossible;
    return Fcb;
}

/* One reference less. Files nobody uses go, and then maybe the directories above. */
VOID
ExDerefFcb(PFCB Fcb)
{
    PVCB Vcb = Fcb->Vcb;

    ASSERT(Fcb->Refs);
    Fcb->Refs--;
    while (Fcb && !Fcb->Refs && Fcb->Parent)
    {
        PFCB Parent = Fcb->Parent;
        LOCK_EX(Vcb->Core);
        if (!Vcb->Gone && node_write_entry(&Fcb->Node)) DPRINT1("exfat: lost an update of %wZ\n", &Fcb->Name);
        exfat_node_free(&Fcb->Node);
        UNLOCK(Vcb->Core);
        RemoveEntryList(&Fcb->Link);
        ExUninitFcb(Fcb);
        ExFreePoolWithTag(Fcb, EX_TAG);
        Parent->Refs--;
        Fcb = Parent;
    }
}

/* Path.Buffer has to be freed with EX_TAG */
NTSTATUS
ExBuildPath(PFCB Fcb, PUNICODE_STRING Path)
{
    PFCB f;
    ULONG Length = 0;

    for (f = Fcb; f->Parent; f = f->Parent) Length += f->Name.Length + sizeof(WCHAR);
    if (!Length) Length = sizeof(WCHAR);
    if (Length > 0xFFF0) return STATUS_NAME_TOO_LONG;
    Path->Buffer = ExAllocatePoolWithTag(PagedPool, Length, EX_TAG);
    if (!Path->Buffer) return STATUS_INSUFFICIENT_RESOURCES;
    Path->Length = Path->MaximumLength = (USHORT)Length;
    Path->Buffer[0] = L'\\';
    for (f = Fcb; f->Parent; f = f->Parent)
    {
        Length -= f->Name.Length;
        RtlCopyMemory((PUCHAR)Path->Buffer + Length, f->Name.Buffer, f->Name.Length);
        Length -= sizeof(WCHAR);
        Path->Buffer[Length / sizeof(WCHAR)] = L'\\';
    }
    return STATUS_SUCCESS;
}

VOID
ExNotify(PFCB Fcb, ULONG Filter, ULONG Action)
{
    UNICODE_STRING Path;

    if (IsListEmpty(&Fcb->Vcb->NotifyList) || !Fcb->Parent) return;
    if (!NT_SUCCESS(ExBuildPath(Fcb, &Path))) return;
    FsRtlNotifyFullReportChange(Fcb->Vcb->NotifySync, &Fcb->Vcb->NotifyList, (PSTRING)&Path,
                                Path.Length - Fcb->Name.Length, NULL, NULL, Filter, Action, NULL);
    ExFreePoolWithTag(Path.Buffer, EX_TAG);
}

ULONG
ExNtAttributes(const EXNODE *Node)
{
    /* the bits are the same ones */
    return (Node->attr & EXATTR_MASK) ? (Node->attr & EXATTR_MASK) : FILE_ATTRIBUTE_NORMAL;
}
