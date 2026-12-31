/*
 * PROJECT:     PawOS Kernel Security Support Provider Interface Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Unpredictable random numbers for the whole system
 *
 * The numbers come from Mbed TLS's CTR_DRBG (AES-256, NIST SP 800-90A).
 * Nothing in here is home-made cryptography: this file only collects the
 * starting material and decides when to stir in more of it.
 *
 * Starting material, all of it hashed together with SHA-512:
 *  - the processor's own random number instructions, where it has them;
 *  - tiny differences in how long the same work takes, and in when clock
 *    interrupts arrive;
 *  - counters of the running system (KsecGatherEntropyData);
 *  - a seed that the previous start of this PC left behind.
 * No single source is trusted: one bad source cannot spoil the others.
 */

/* INCLUDES *******************************************************************/

#include "ksecdd.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/sha512.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

#define KSEC_SEED_SIZE          64
#define KSEC_TAG                'ceSK'

/* Time between two reseeds in 100ns units: grows from 1 second to 5 minutes */
#define KSEC_FIRST_RESEED       (1LL * 10000000)
#define KSEC_LONGEST_RESEED     (300LL * 10000000)

static KSPIN_LOCK KsecRngLock;
static mbedtls_ctr_drbg_context KsecRng;
static BOOLEAN KsecRngReady = FALSE;
static LONG KsecRngReseeding = 0;
static ULONGLONG KsecRngNextReseed;
static ULONGLONG KsecRngReseedInterval = KSEC_FIRST_RESEED;
static BOOLEAN KsecRngLateSeedSaved = FALSE;

/* FUNCTIONS ******************************************************************/

void
mbedtls_platform_zeroize(void *buf, size_t len)
{
    RtlSecureZeroMemory(buf, len);
}

static
ULONG64
KsecReadFastCounter(VOID)
{
#if defined(_M_IX86) || defined(_M_AMD64)
    if (ExIsProcessorFeaturePresent(PF_RDTSC_INSTRUCTION_AVAILABLE))
        return __rdtsc();
#endif
    return KeQueryPerformanceCounter(NULL).QuadPart;
}

/* Fills the buffer from the processor's own generator. Returns the number of
   words it delivered, 0 if the processor has no generator. */
static
ULONG
KsecReadProcessorRandom(
    _Out_writes_(Count) PULONG_PTR Words,
    _In_ ULONG Count)
{
    ULONG Done = 0;
#if (defined(_M_IX86) || defined(_M_AMD64)) && defined(__GNUC__)
    int CpuInfo[4];
    BOOLEAN HasRdSeed = FALSE, HasRdRand;
    ULONG Try;

    __cpuid(CpuInfo, 0);
    if (CpuInfo[0] >= 7)
    {
        __cpuidex(CpuInfo, 7, 0);
        HasRdSeed = (CpuInfo[1] & (1 << 18)) != 0;
    }
    __cpuid(CpuInfo, 1);
    HasRdRand = (CpuInfo[2] & (1 << 30)) != 0;

    while (Done < Count)
    {
        ULONG_PTR Value = 0;
        UCHAR Ok = 0;

        for (Try = 0; HasRdSeed && !Ok && Try < 32; Try++)
        {
            __asm__ __volatile__("rdseed %0; setc %1" : "=r"(Value), "=qm"(Ok) : : "cc");
            if (!Ok) YieldProcessor();
        }
        for (Try = 0; HasRdRand && !Ok && Try < 16; Try++)
        {
            __asm__ __volatile__("rdrand %0; setc %1" : "=r"(Value), "=qm"(Ok) : : "cc");
        }
        if (!Ok) break;

        Words[Done++] = Value;
    }
#else
    UNREFERENCED_PARAMETER(Words);
    UNREFERENCED_PARAMETER(Count);
#endif
    return Done;
}

/* Collects starting material into a 64 byte seed */
static
NTSTATUS
KsecCollectSeed(
    _Out_writes_bytes_(KSEC_SEED_SIZE) PUCHAR Seed,
    _In_opt_ PUCHAR SavedSeed,
    _In_ BOOLEAN Thorough)
{
    mbedtls_sha512_context Hash;
    PKSEC_ENTROPY_DATA EntropyData;
    ULONG_PTR ProcessorRandom[8];
    LARGE_INTEGER Delay;
    ULONG64 Counter;
    ULONG i, Rounds, Count;

    PAGED_CODE();

    EntropyData = ExAllocatePoolWithTag(NonPagedPool, sizeof(*EntropyData), KSEC_TAG);
    if (EntropyData == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    mbedtls_sha512_init(&Hash);
    mbedtls_sha512_starts_ret(&Hash, 0);

    if (SavedSeed != NULL)
        mbedtls_sha512_update_ret(&Hash, SavedSeed, KSEC_SEED_SIZE);

    Count = KsecReadProcessorRandom(ProcessorRandom, RTL_NUMBER_OF(ProcessorRandom));
    mbedtls_sha512_update_ret(&Hash, (PUCHAR)ProcessorRandom, Count * sizeof(ULONG_PTR));

    /* The hashing itself is the work whose duration we measure */
    Rounds = Thorough ? 4096 : 256;
    for (i = 0; i < Rounds; i++)
    {
        Counter = KsecReadFastCounter();
        mbedtls_sha512_update_ret(&Hash, (PUCHAR)&Counter, sizeof(Counter));

        /* Now and then wait for a clock interrupt: when it arrives, measured
           with the much finer processor counter, is hard to foresee */
        if (Thorough && (i % 512) == 511)
        {
            Delay.QuadPart = -10000;
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
    }

    KsecGatherEntropyData(EntropyData);
    mbedtls_sha512_update_ret(&Hash, (PUCHAR)EntropyData, sizeof(*EntropyData));

    mbedtls_sha512_finish_ret(&Hash, Seed);
    mbedtls_sha512_free(&Hash);

    RtlSecureZeroMemory(ProcessorRandom, sizeof(ProcessorRandom));
    RtlSecureZeroMemory(EntropyData, sizeof(*EntropyData));
    ExFreePoolWithTag(EntropyData, KSEC_TAG);
    return STATUS_SUCCESS;
}

/* Opens HKLM\SYSTEM\RNG, which only the system itself may read */
static
NTSTATUS
KsecOpenSeedKey(
    _Out_ PHANDLE KeyHandle)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\RNG");
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_DESCRIPTOR SecurityDescriptor;
    UCHAR AclBuffer[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE];
    PACL Dacl = (PACL)AclBuffer;
    NTSTATUS Status;

    Status = RtlCreateSecurityDescriptor(&SecurityDescriptor, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, sizeof(AclBuffer), ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, KEY_ALL_ACCESS, SeExports->SeLocalSystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&SecurityDescriptor, TRUE, Dacl, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               &SecurityDescriptor);
    return ZwCreateKey(KeyHandle,
                       KEY_QUERY_VALUE | KEY_SET_VALUE,
                       &ObjectAttributes,
                       0,
                       NULL,
                       REG_OPTION_NON_VOLATILE,
                       NULL);
}

static UNICODE_STRING KsecSeedValueName = RTL_CONSTANT_STRING(L"Seed");

static
BOOLEAN
KsecLoadSavedSeed(
    _Out_writes_bytes_(KSEC_SEED_SIZE) PUCHAR Seed)
{
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + KSEC_SEED_SIZE];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    HANDLE KeyHandle;
    ULONG Length;
    NTSTATUS Status;
    BOOLEAN Found;

    if (!NT_SUCCESS(KsecOpenSeedKey(&KeyHandle)))
        return FALSE;

    Status = ZwQueryValueKey(KeyHandle, &KsecSeedValueName, KeyValuePartialInformation,
                             Info, sizeof(Buffer), &Length);
    ZwClose(KeyHandle);

    Found = NT_SUCCESS(Status) && Info->DataLength == KSEC_SEED_SIZE;
    if (Found)
        RtlCopyMemory(Seed, Info->Data, KSEC_SEED_SIZE);

    RtlSecureZeroMemory(Buffer, sizeof(Buffer));
    return Found;
}

/* Leaves fresh random bytes behind for the next start. They replace the old
   ones at once, so no two starts begin from the same seed. */
static
VOID
KsecSaveNextSeed(VOID)
{
    UCHAR Seed[KSEC_SEED_SIZE];
    HANDLE KeyHandle;

    if (!NT_SUCCESS(KsecGenRandom(Seed, sizeof(Seed))))
        return;

    if (NT_SUCCESS(KsecOpenSeedKey(&KeyHandle)))
    {
        ZwSetValueKey(KeyHandle, &KsecSeedValueName, 0, REG_BINARY, Seed, sizeof(Seed));
        ZwClose(KeyHandle);
    }
    RtlSecureZeroMemory(Seed, sizeof(Seed));
}

/* Hands a collected seed to Mbed TLS */
static
int
KsecSeedCallback(
    void *Context,
    unsigned char *Output,
    size_t Length)
{
    if (Context == NULL || Length != KSEC_SEED_SIZE)
        return -1;

    RtlCopyMemory(Output, Context, Length);
    return 0;
}

static
VOID
KsecReseed(VOID)
{
    UCHAR Seed[KSEC_SEED_SIZE];
    BOOLEAN SaveSeed = FALSE;
    KIRQL OldIrql;

    if (NT_SUCCESS(KsecCollectSeed(Seed, NULL, FALSE)))
    {
        KeAcquireSpinLock(&KsecRngLock, &OldIrql);

        /* The new material is mixed into the old state, it never replaces it */
        KsecRng.p_entropy = Seed;
        mbedtls_ctr_drbg_reseed(&KsecRng, NULL, 0);
        KsecRng.p_entropy = NULL;

        if (KsecRngReseedInterval < KSEC_LONGEST_RESEED)
            KsecRngReseedInterval *= 2;
        else if (!KsecRngLateSeedSaved)
            KsecRngLateSeedSaved = SaveSeed = TRUE;

        KsecRngNextReseed = KeQueryInterruptTime() + KsecRngReseedInterval;
        KeReleaseSpinLock(&KsecRngLock, OldIrql);
    }
    RtlSecureZeroMemory(Seed, sizeof(Seed));

    /* Once the PC has run for a while, save a seed that knows about it */
    if (SaveSeed)
        KsecSaveNextSeed();
}

NTSTATUS
NTAPI
KsecInitializeRandom(VOID)
{
    UCHAR Seed[KSEC_SEED_SIZE], SavedSeed[KSEC_SEED_SIZE];
    BOOLEAN HaveSavedSeed;
    NTSTATUS Status;
    int Result;

    PAGED_CODE();

    KeInitializeSpinLock(&KsecRngLock);

    HaveSavedSeed = KsecLoadSavedSeed(SavedSeed);
    Status = KsecCollectSeed(Seed, HaveSavedSeed ? SavedSeed : NULL, TRUE);
    RtlSecureZeroMemory(SavedSeed, sizeof(SavedSeed));
    if (!NT_SUCCESS(Status))
        return Status;

    mbedtls_ctr_drbg_init(&KsecRng);
    mbedtls_ctr_drbg_set_entropy_len(&KsecRng, KSEC_SEED_SIZE);
    Result = mbedtls_ctr_drbg_seed(&KsecRng, KsecSeedCallback, Seed, NULL, 0);
    RtlSecureZeroMemory(Seed, sizeof(Seed));
    if (Result != 0)
    {
        DPRINT1("Could not start the random number generator: %d\n", Result);
        return STATUS_INTERNAL_ERROR;
    }

    /* We reseed by the clock, outside of the lock */
    KsecRng.p_entropy = NULL;
    mbedtls_ctr_drbg_set_reseed_interval(&KsecRng, MAXLONG);
    KsecRngNextReseed = KeQueryInterruptTime() + KsecRngReseedInterval;
    KsecRngReady = TRUE;

    KsecSaveNextSeed();
    return STATUS_SUCCESS;
}

/* May be called at IRQL <= DISPATCH_LEVEL. Never hands out weak numbers: if
   something is wrong, the buffer is cleared and the call fails. */
NTSTATUS
NTAPI
KsecGenRandom(
    PVOID Buffer,
    SIZE_T Length)
{
    PUCHAR Output = Buffer;
    SIZE_T Left = Length, Chunk;
    ULONG64 Extra[2];
    KIRQL OldIrql;
    int Result;

    if (!KsecRngReady)
    {
        RtlZeroMemory(Buffer, Length);
        return STATUS_DEVICE_NOT_READY;
    }

    if (KeGetCurrentIrql() == PASSIVE_LEVEL &&
        KeQueryInterruptTime() >= KsecRngNextReseed &&
        InterlockedCompareExchange(&KsecRngReseeding, 1, 0) == 0)
    {
        KsecReseed();
        InterlockedExchange(&KsecRngReseeding, 0);
    }

    while (Left != 0)
    {
        Chunk = min(Left, MBEDTLS_CTR_DRBG_MAX_REQUEST);
        Extra[0] = KsecReadFastCounter();
        Extra[1] = (ULONG_PTR)PsGetCurrentThreadId();

        KeAcquireSpinLock(&KsecRngLock, &OldIrql);
        Result = mbedtls_ctr_drbg_random_with_add(&KsecRng, Output, Chunk,
                                                  (PUCHAR)Extra, sizeof(Extra));
        KeReleaseSpinLock(&KsecRngLock, OldIrql);

        if (Result != 0)
        {
            RtlSecureZeroMemory(Buffer, Length);
            return STATUS_INTERNAL_ERROR;
        }

        Output += Chunk;
        Left -= Chunk;
    }

    return STATUS_SUCCESS;
}
