/*
 * PROJECT:     PawOS File Transactions Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets programs that change files inside a transaction work
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * PawOS has no file transactions. A transaction here is only a handle, and
 * the ...Transacted calls in kernel32 change files right away. So committing
 * has nothing left to do and succeeds, and rolling back can't be done and
 * says so. A PC that loses power halfway keeps the half that was done.
 */

#include <windows.h>

#define NDEBUG
#include <debug.h>

static
BOOL
KtmpCheck(
    _In_ HANDLE Transaction)
{
    DWORD Flags;

    /* Sets ERROR_INVALID_HANDLE for us */
    return GetHandleInformation(Transaction, &Flags);
}

HANDLE
WINAPI
CreateTransaction(
    _In_opt_ LPSECURITY_ATTRIBUTES TransactionAttributes,
    _In_opt_ LPGUID UOW,
    _In_opt_ DWORD CreateOptions,
    _In_opt_ DWORD IsolationLevel,
    _In_opt_ DWORD IsolationFlags,
    _In_opt_ DWORD Timeout,
    _In_opt_ LPWSTR Description)
{
    HANDLE Transaction;

    /* The caller closes it with CloseHandle, so it has to be a real object */
    Transaction = CreateEventW(TransactionAttributes, TRUE, FALSE, NULL);
    if (!Transaction)
        return INVALID_HANDLE_VALUE;

    DPRINT1("Transaction %p: files will change right away, without a way back\n", Transaction);
    return Transaction;
}

HANDLE
WINAPI
OpenTransaction(
    _In_ DWORD DesiredAccess,
    _In_ LPGUID TransactionId)
{
    /* No transaction here has an id, so none can be found by one */
    SetLastError(ERROR_TRANSACTION_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
}

BOOL
WINAPI
GetTransactionId(
    _In_ HANDLE TransactionHandle,
    _Out_ LPGUID TransactionId)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL
WINAPI
CommitTransaction(
    _In_ HANDLE TransactionHandle)
{
    return KtmpCheck(TransactionHandle);
}

BOOL
WINAPI
CommitTransactionAsync(
    _In_ HANDLE TransactionHandle)
{
    return KtmpCheck(TransactionHandle);
}

BOOL
WINAPI
RollbackTransaction(
    _In_ HANDLE TransactionHandle)
{
    if (!KtmpCheck(TransactionHandle))
        return FALSE;

    DPRINT1("Transaction %p can't be undone\n", TransactionHandle);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL
WINAPI
RollbackTransactionAsync(
    _In_ HANDLE TransactionHandle)
{
    return RollbackTransaction(TransactionHandle);
}
