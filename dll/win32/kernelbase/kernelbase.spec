@ stdcall QueryInterruptTime(ptr)
@ stdcall QueryInterruptTimePrecise(ptr)
@ stdcall QueryUnbiasedInterruptTime(ptr)
@ stdcall QueryUnbiasedInterruptTimePrecise(ptr)
@ stdcall PathAllocCanonicalize(wstr long ptr)
@ stdcall PathAllocCombine(wstr wstr long ptr)
@ stdcall PathCchAddBackslash(wstr long)
@ stdcall PathCchAddBackslashEx(wstr long ptr ptr)
@ stdcall PathCchAddExtension(wstr long wstr)
@ stdcall PathCchAppend(wstr long wstr)
@ stdcall PathCchAppendEx(wstr long wstr long)
@ stdcall PathCchCanonicalize(ptr long wstr)
@ stdcall PathCchCanonicalizeEx(ptr long wstr long)
@ stdcall PathCchCombine(ptr long wstr wstr)
@ stdcall PathCchCombineEx(ptr long wstr wstr long)
@ stdcall PathCchFindExtension(wstr long ptr)
@ stdcall PathCchIsRoot(wstr)
@ stdcall PathCchRemoveBackslash(wstr long)
@ stdcall PathCchRemoveBackslashEx(wstr long ptr ptr)
@ stdcall PathCchRemoveExtension(wstr long)
@ stdcall PathCchRemoveFileSpec(wstr long)
@ stdcall PathCchRenameExtension(wstr long wstr)
@ stdcall PathCchSkipRoot(wstr ptr)
@ stdcall PathCchStripPrefix(wstr long)
@ stdcall PathCchStripToRoot(wstr long)
@ stdcall PathIsUNCEx(wstr ptr)
@ stdcall SetThreadDescription(ptr wstr)
@ stdcall IsWow64Process2(ptr ptr ptr)
@ stdcall VirtualAlloc2(ptr ptr long long long ptr long)
@ stdcall -version=0x602+ WaitOnAddress(ptr ptr long long)
@ stdcall -version=0x602+ WakeByAddressAll(ptr) ntdll.RtlWakeAddressAll
@ stdcall -version=0x602+ WakeByAddressSingle(ptr) ntdll.RtlWakeAddressSingle

# api-ms-win-core-synch-l1-2-x lives here, as on Windows. WaitOnAddress and WakeByAddress* must NOT be in
# kernel32.dll: VLC looks for them there, and on Windows never finds them.
@ stdcall -version=0x600+ AcquireSRWLockExclusive(ptr) kernel32.AcquireSRWLockExclusive
@ stdcall -version=0x600+ AcquireSRWLockShared(ptr) kernel32.AcquireSRWLockShared
@ stdcall CancelWaitableTimer(long) kernel32.CancelWaitableTimer
@ stdcall CreateEventA(ptr long long str) kernel32.CreateEventA
@ stdcall -version=0x600+ CreateEventExA(ptr str long long) kernel32.CreateEventExA
@ stdcall -version=0x600+ CreateEventExW(ptr wstr long long) kernel32.CreateEventExW
@ stdcall CreateEventW(ptr long long wstr) kernel32.CreateEventW
@ stdcall CreateMutexA(ptr long str) kernel32.CreateMutexA
@ stdcall -version=0x600+ CreateMutexExA(ptr str long long) kernel32.CreateMutexExA
@ stdcall -version=0x600+ CreateMutexExW(ptr wstr long long) kernel32.CreateMutexExW
@ stdcall CreateMutexW(ptr long wstr) kernel32.CreateMutexW
@ stdcall -version=0x600+ CreateSemaphoreExW(ptr long long wstr long long) kernel32.CreateSemaphoreExW
@ stdcall CreateSemaphoreW(ptr long long wstr) kernel32.CreateSemaphoreW
@ stdcall -version=0x600+ CreateWaitableTimerExW(ptr wstr long long) kernel32.CreateWaitableTimerExW
@ stdcall CreateWaitableTimerW(ptr long wstr) kernel32.CreateWaitableTimerW
@ stdcall DeleteCriticalSection(ptr) kernel32.DeleteCriticalSection
@ stdcall EnterCriticalSection(ptr) kernel32.EnterCriticalSection
@ stdcall -version=0x600+ InitOnceBeginInitialize(ptr long ptr ptr) kernel32.InitOnceBeginInitialize
@ stdcall -version=0x600+ InitOnceComplete(ptr long ptr) kernel32.InitOnceComplete
@ stdcall -version=0x600+ InitOnceExecuteOnce(ptr ptr ptr ptr) kernel32.InitOnceExecuteOnce
@ stdcall -version=0x600+ InitOnceInitialize(ptr) kernel32.InitOnceInitialize
@ stdcall -version=0x600+ InitializeConditionVariable(ptr) kernel32.InitializeConditionVariable
@ stdcall InitializeCriticalSection(ptr) kernel32.InitializeCriticalSection
@ stdcall InitializeCriticalSectionAndSpinCount(ptr long) kernel32.InitializeCriticalSectionAndSpinCount
@ stdcall -version=0x600+ InitializeCriticalSectionEx(ptr long long) kernel32.InitializeCriticalSectionEx
@ stdcall -version=0x600+ InitializeSRWLock(ptr) kernel32.InitializeSRWLock
@ stdcall LeaveCriticalSection(ptr) kernel32.LeaveCriticalSection
@ stdcall OpenEventA(long long str) kernel32.OpenEventA
@ stdcall OpenEventW(long long wstr) kernel32.OpenEventW
@ stdcall OpenMutexW(long long wstr) kernel32.OpenMutexW
@ stdcall OpenSemaphoreW(long long wstr) kernel32.OpenSemaphoreW
@ stdcall OpenWaitableTimerW(long long wstr) kernel32.OpenWaitableTimerW
@ stdcall ReleaseMutex(long) kernel32.ReleaseMutex
@ stdcall -version=0x600+ ReleaseSRWLockExclusive(ptr) kernel32.ReleaseSRWLockExclusive
@ stdcall -version=0x600+ ReleaseSRWLockShared(ptr) kernel32.ReleaseSRWLockShared
@ stdcall ReleaseSemaphore(long long ptr) kernel32.ReleaseSemaphore
@ stdcall ResetEvent(long) kernel32.ResetEvent
@ stdcall SetCriticalSectionSpinCount(ptr long) kernel32.SetCriticalSectionSpinCount
@ stdcall SetEvent(long) kernel32.SetEvent
@ stdcall SetWaitableTimer(long ptr long ptr ptr long) kernel32.SetWaitableTimer
@ stdcall -version=0x602+ SetWaitableTimerEx(ptr ptr long ptr ptr ptr long) kernel32.SetWaitableTimerEx
@ stdcall SignalObjectAndWait(long long long long) kernel32.SignalObjectAndWait
@ stdcall Sleep(long) kernel32.Sleep
@ stdcall -version=0x600+ SleepConditionVariableCS(ptr ptr long) kernel32.SleepConditionVariableCS
@ stdcall -version=0x600+ SleepConditionVariableSRW(ptr ptr long long) kernel32.SleepConditionVariableSRW
@ stdcall SleepEx(long long) kernel32.SleepEx
@ stdcall -version=0x601+ TryAcquireSRWLockExclusive(ptr) kernel32.TryAcquireSRWLockExclusive
@ stdcall -version=0x601+ TryAcquireSRWLockShared(ptr) kernel32.TryAcquireSRWLockShared
@ stdcall TryEnterCriticalSection(ptr) kernel32.TryEnterCriticalSection
@ stdcall WaitForMultipleObjects(long ptr long long) kernel32.WaitForMultipleObjects
@ stdcall WaitForMultipleObjectsEx(long ptr long long long) kernel32.WaitForMultipleObjectsEx
@ stdcall WaitForSingleObject(long long) kernel32.WaitForSingleObject
@ stdcall WaitForSingleObjectEx(long long long) kernel32.WaitForSingleObjectEx
@ stdcall -version=0x600+ WakeAllConditionVariable(ptr) kernel32.WakeAllConditionVariable
@ stdcall -version=0x600+ WakeConditionVariable(ptr) kernel32.WakeConditionVariable
