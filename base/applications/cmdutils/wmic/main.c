/*
 * PROJECT:     PawOS
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Asks WMI from the command line. Installers and their scripts read its answers.
 * COPYRIGHT:   Copyright 2010 Louis Lenders
 *              Copyright 2012 Hans Leidekker for CodeWeavers
 */

#define COBJMACROS

#include <stdio.h>
#include <wchar.h>
#include <windows.h>
#include <ocidl.h>
#include <initguid.h>
#include <objidl.h>
#include <wbemcli.h>
#include "wmic.h"

#define MAX_TOKENS  256
#define MAX_PROPS   200

static const struct { PCWSTR alias, class; } alias_map[] =
{
    { L"baseboard", L"Win32_BaseBoard" },
    { L"bios", L"Win32_BIOS" },
    { L"cdrom", L"Win32_CDROMDrive" },
    { L"computersystem", L"Win32_ComputerSystem" },
    { L"cpu", L"Win32_Processor" },
    { L"csproduct", L"Win32_ComputerSystemProduct" },
    { L"datafile", L"CIM_DataFile" },
    { L"desktopmonitor", L"Win32_DesktopMonitor" },
    { L"diskdrive", L"Win32_DiskDrive" },
    { L"fsdir", L"Win32_Directory" },
    { L"logicaldisk", L"Win32_LogicalDisk" },
    { L"memorychip", L"Win32_PhysicalMemory" },
    { L"nic", L"Win32_NetworkAdapter" },
    { L"nicconfig", L"Win32_NetworkAdapterConfiguration" },
    { L"os", L"Win32_OperatingSystem" },
    { L"pagefile", L"Win32_PageFileUsage" },
    { L"partition", L"Win32_DiskPartition" },
    { L"printer", L"Win32_Printer" },
    { L"process", L"Win32_Process" },
    { L"product", L"Win32_Product" },
    { L"qfe", L"Win32_QuickFixEngineering" },
    { L"service", L"Win32_Service" },
    { L"sounddev", L"Win32_SoundDevice" },
    { L"startup", L"Win32_StartupCommand" },
    { L"sysaccount", L"Win32_SystemAccount" },
    { L"sysdriver", L"Win32_SystemDriver" },
    { L"systemenclosure", L"Win32_SystemEnclosure" },
    { L"timezone", L"Win32_TimeZone" },
    { L"useraccount", L"Win32_UserAccount" },
    { L"volume", L"Win32_Volume" },
};

typedef enum { FORMAT_TABLE, FORMAT_LIST, FORMAT_CSV } FORMAT;

typedef struct
{
    PWSTR *cells;
} ROW;

static PWSTR tokens[MAX_TOKENS + 1];
static BOOL quoted[MAX_TOKENS + 1];
static int token_count;
static HANDLE out_file;

static void *alloc(size_t size)
{
    void *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);

    if (!p) ExitProcess(ERROR_NOT_ENOUGH_MEMORY);
    return p;
}

static PWSTR dup_len(PCWSTR src, size_t len)
{
    PWSTR dst = alloc((len + 1) * sizeof(WCHAR));

    memcpy(dst, src, len * sizeof(WCHAR));
    return dst;
}

/*
 * A console gets the text as it is. A file gets Unicode, as on Windows. A pipe gets
 * the console's code page: "for /f" and "find" read it, and they can't read Unicode.
 */
static void output(HANDLE handle, PCWSTR text)
{
    DWORD count, len = wcslen(text);

    if (!len || WriteConsoleW(handle, text, len, &count, NULL)) return;

    if (GetFileType(handle) == FILE_TYPE_DISK)
    {
        if (!SetFilePointer(handle, 0, NULL, FILE_CURRENT))
            WriteFile(handle, L"\xfeff", sizeof(WCHAR), &count, NULL);
        WriteFile(handle, text, len * sizeof(WCHAR), &count, NULL);
    }
    else
    {
        UINT cp = GetConsoleOutputCP();
        int size;
        char *buf;

        if (!cp) cp = GetOEMCP();
        size = WideCharToMultiByte(cp, 0, text, len, NULL, 0, NULL, NULL);
        buf = alloc(size + 1);
        WideCharToMultiByte(cp, 0, text, len, buf, size, NULL, NULL);
        WriteFile(handle, buf, size, &count, NULL);
        HeapFree(GetProcessHeap(), 0, buf);
    }
}

static void print(PCWSTR text)
{
    output(out_file, text);
}

static void print_padded(PCWSTR text, size_t width)
{
    size_t len = wcslen(text), i;
    PWSTR buf = alloc((max(len, width) + 1) * sizeof(WCHAR));

    wcscpy(buf, text);
    for (i = len; i < width; i++) buf[i] = ' ';
    print(buf);
    HeapFree(GetProcessHeap(), 0, buf);
}

static int fail(int msg)
{
    WCHAR buffer[512];

    LoadStringW(GetModuleHandleW(NULL), msg, buffer, ARRAYSIZE(buffer));
    output(GetStdHandle(STD_ERROR_HANDLE), buffer);
    return 1;
}

/* wmic reads its command line by itself: (name="a b") is one word, and so is name="a b" */
static void split_command_line(PCWSTR p)
{
    PCWSTR start;
    WCHAR quote;
    int depth;

    /* Our own name */
    if (*p == '"') { for (p++; *p && *p != '"'; p++) ; if (*p) p++; }
    else while (*p && !iswspace(*p)) p++;

    while (token_count < MAX_TOKENS)
    {
        while (iswspace(*p)) p++;
        if (!*p) break;

        if (*p == ',') { tokens[token_count++] = dup_len(p++, 1); continue; }

        if (*p == '"')
        {
            PWSTR dst = tokens[token_count] = dup_len(p, wcslen(p));

            for (p++; *p && *p != '"'; p++)
            {
                if (p[0] == '\\' && p[1] == '"') p++;
                *dst++ = *p;
            }
            *dst = 0;
            if (*p) p++;
            quoted[token_count++] = TRUE;
            continue;
        }

        start = p;
        for (quote = 0, depth = 0; *p; p++)
        {
            if (quote) { if (*p == quote) quote = 0; continue; }
            if (*p == '"' || *p == '\'') quote = *p;
            else if (*p == '(') depth++;
            else if (*p == ')') depth--;
            else if (depth <= 0 && (iswspace(*p) || *p == ',')) break;
        }
        tokens[token_count++] = dup_len(start, p - start);
    }
}

static PWSTR variant_to_text(VARIANT *v)
{
    PWSTR ret;
    VARIANT text;

    if (V_VT(v) == VT_NULL || V_VT(v) == VT_EMPTY) return dup_len(L"", 0);
    if (V_VT(v) == VT_BOOL) return V_BOOL(v) ? dup_len(L"TRUE", 4) : dup_len(L"FALSE", 5);

    if (V_VT(v) & VT_ARRAY)
    {
        VARTYPE type = V_VT(v) & VT_TYPEMASK;
        LONG i, low = 0, high = -1;
        size_t len = 1;

        SafeArrayGetLBound(V_ARRAY(v), 1, &low);
        SafeArrayGetUBound(V_ARRAY(v), 1, &high);
        ret = dup_len(L"{", 1);
        for (i = low; i <= high; i++)
        {
            VARIANT item;
            PWSTR part, next;
            PCWSTR mark = (type == VT_BSTR) ? L"\"" : L"";

            VariantInit(&item);
            if (type == VT_VARIANT) SafeArrayGetElement(V_ARRAY(v), &i, &item);
            else
            {
                V_VT(&item) = type;
                SafeArrayGetElement(V_ARRAY(v), &i, &V_UI1(&item));
            }
            part = variant_to_text(&item);
            VariantClear(&item);
            next = alloc((len + wcslen(part) + 8) * sizeof(WCHAR));
            _snwprintf(next, len + wcslen(part) + 8, L"%s%s%s%s%s", ret, i > low ? L"," : L"", mark, part, mark);
            HeapFree(GetProcessHeap(), 0, ret);
            HeapFree(GetProcessHeap(), 0, part);
            ret = next;
            len = wcslen(ret);
        }
        { PWSTR all = alloc((len + 2) * sizeof(WCHAR)); _snwprintf(all, len + 2, L"%s}", ret); HeapFree(GetProcessHeap(), 0, ret); ret = all; }
        return ret;
    }

    VariantInit(&text);
    if (VariantChangeType(&text, v, 0, VT_BSTR) != S_OK || !V_BSTR(&text)) return dup_len(L"", 0);
    ret = dup_len(V_BSTR(&text), SysStringLen(V_BSTR(&text)));
    VariantClear(&text);
    return ret;
}

static int __cdecl compare_names(const void *a, const void *b)
{
    return _wcsicmp(*(PWSTR *)a, *(PWSTR *)b);
}

/* The properties to show, by the names the class gives them, in the order of the alphabet */
static int select_props(IWbemClassObject *obj, PWSTR *wanted, int wanted_count, BOOL must_exist, PWSTR *props)
{
    SAFEARRAY *names;
    LONG i, last = -1;
    int count = 0, found = 0, j;

    if (IWbemClassObject_GetNames(obj, NULL, WBEM_FLAG_NONSYSTEM_ONLY, NULL, &names) != S_OK &&
        IWbemClassObject_GetNames(obj, NULL, WBEM_FLAG_ALWAYS, NULL, &names) != S_OK)
    {
        return -1;
    }
    SafeArrayGetUBound(names, 1, &last);
    for (i = 0; i <= last && count < MAX_PROPS; i++)
    {
        BSTR name;
        BOOL use = !wanted_count;

        if (SafeArrayGetElement(names, &i, &name) != S_OK) continue;
        for (j = 0; j < wanted_count; j++)
            if (!_wcsicmp(wanted[j], name)) { use = TRUE; found++; break; }
        if (use && (wanted_count || wcsncmp(name, L"__", 2))) props[count++] = dup_len(name, wcslen(name));
        SysFreeString(name);
    }
    SafeArrayDestroy(names);
    if (must_exist && found < wanted_count) return -1;
    qsort(props, count, sizeof(*props), compare_names);
    return count;
}

static void show(FORMAT format, PWSTR *props, int prop_count, ROW *rows, int row_count)
{
    int i, j;

    if (format == FORMAT_LIST)
    {
        for (i = 0; i < row_count; i++)
        {
            print(L"\r\n\r\n");
            for (j = 0; j < prop_count; j++)
            {
                print(props[j]);
                print(L"=");
                print(rows[i].cells[j]);
                print(L"\r\n");
            }
        }
        print(L"\r\n\r\n");
    }
    else if (format == FORMAT_CSV)
    {
        WCHAR node[MAX_COMPUTERNAME_LENGTH + 1] = L"";
        DWORD size = ARRAYSIZE(node);

        GetComputerNameW(node, &size);
        print(L"\r\nNode");
        for (j = 0; j < prop_count; j++) { print(L","); print(props[j]); }
        print(L"\r\n");
        for (i = 0; i < row_count; i++)
        {
            print(node);
            for (j = 0; j < prop_count; j++) { print(L","); print(rows[i].cells[j]); }
            print(L"\r\n");
        }
    }
    else
    {
        size_t *widths = alloc(prop_count * sizeof(*widths));

        for (j = 0; j < prop_count; j++)
        {
            widths[j] = wcslen(props[j]);
            for (i = 0; i < row_count; i++) widths[j] = max(widths[j], wcslen(rows[i].cells[j]));
            widths[j] += 2;
        }
        for (j = 0; j < prop_count; j++) print_padded(props[j], widths[j]);
        print(L"\r\n");
        for (i = 0; i < row_count; i++)
        {
            for (j = 0; j < prop_count; j++) print_padded(rows[i].cells[j], widths[j]);
            print(L"\r\n");
        }
        print(L"\r\n");
    }
}

static IWbemServices *open_namespace(PCWSTR namespace)
{
    IWbemLocator *locator;
    IWbemServices *services = NULL;
    BSTR path;

    CoInitialize(NULL);
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT,
                         RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
    if (CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator,
                         (void **)&locator) != S_OK)
    {
        return NULL;
    }
    path = SysAllocString(namespace);
    if (IWbemLocator_ConnectServer(locator, path, NULL, NULL, NULL, 0, NULL, NULL, &services) != S_OK)
        services = NULL;
    SysFreeString(path);
    IWbemLocator_Release(locator);
    return services;
}

static int query(IWbemServices *services, PCWSTR class, PCWSTR where, PWSTR *wanted, int wanted_count,
                 BOOL must_exist, FORMAT format)
{
    IEnumWbemClassObject *result = NULL;
    IWbemClassObject *obj;
    PWSTR props[MAX_PROPS], text;
    ROW *rows = NULL;
    int prop_count = -1, row_count = 0, space = 0, j;
    BSTR wql, sql;
    ULONG count;
    HRESULT hr;

    text = alloc((wcslen(class) + (where ? wcslen(where) : 0) + 32) * sizeof(WCHAR));
    _snwprintf(text, wcslen(class) + (where ? wcslen(where) : 0) + 32, where ? L"SELECT * FROM %s WHERE %s" : L"SELECT * FROM %s", class, where);
    wql = SysAllocString(L"WQL");
    sql = SysAllocString(text);
    hr = IWbemServices_ExecQuery(services, wql, sql, WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY,
                                 NULL, &result);
    SysFreeString(wql);
    SysFreeString(sql);
    HeapFree(GetProcessHeap(), 0, text);
    if (hr != S_OK || !result) return fail(STRING_INVALID_QUERY);

    while (IEnumWbemClassObject_Next(result, WBEM_INFINITE, 1, &obj, &count) == S_OK && count)
    {
        if (prop_count < 0 && (prop_count = select_props(obj, wanted, wanted_count, must_exist, props)) < 0)
        {
            IWbemClassObject_Release(obj);
            IEnumWbemClassObject_Release(result);
            return fail(STRING_INVALID_QUERY);
        }
        if (row_count == space)
        {
            ROW *more = alloc((space + 64) * sizeof(*rows));

            if (rows) memcpy(more, rows, space * sizeof(*rows));
            HeapFree(GetProcessHeap(), 0, rows);
            rows = more;
            space += 64;
        }
        rows[row_count].cells = alloc((prop_count + 1) * sizeof(PWSTR));
        for (j = 0; j < prop_count; j++)
        {
            VARIANT v;

            VariantInit(&v);
            if (IWbemClassObject_Get(obj, props[j], 0, &v, NULL, NULL) == S_OK)
                rows[row_count].cells[j] = variant_to_text(&v);
            else
                rows[row_count].cells[j] = dup_len(L"", 0);
            VariantClear(&v);
        }
        row_count++;
        IWbemClassObject_Release(obj);
    }
    IEnumWbemClassObject_Release(result);

    if (row_count)
        show(format, props, prop_count, rows, row_count);
    else
        output(GetStdHandle(STD_ERROR_HANDLE), L"No Instance(s) Available.\r\n");
    return 0;
}

/* process call create "program arguments": the way scripts start something that outlives them */
static int create_process(PCWSTR command, PCWSTR directory)
{
    STARTUPINFOW startup = { sizeof(startup) };
    PROCESS_INFORMATION info;
    PWSTR line = dup_len(command, wcslen(command));
    WCHAR text[200];

    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, directory, &startup, &info))
    {
        _snwprintf(text, ARRAYSIZE(text), L"Out Parameters:\r\ninstance of __PARAMETERS\r\n{\r\n\tReturnValue = %u;\r\n};\r\n",
                 GetLastError() == ERROR_ACCESS_DENIED ? 2 : 9);
        print(text);
        return 0;
    }
    _snwprintf(text, ARRAYSIZE(text), L"Method execution successful.\r\nOut Parameters:\r\ninstance of __PARAMETERS\r\n{\r\n"
                   L"\tProcessId = %lu;\r\n\tReturnValue = 0;\r\n};\r\n\r\n", info.dwProcessId);
    print(text);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return 0;
}

/* /format:list, /value and so on */
static BOOL read_format(PCWSTR option, FORMAT *format)
{
    if (!_wcsicmp(option, L"/value")) *format = FORMAT_LIST;
    else if (!_wcsnicmp(option, L"/format:", 8))
    {
        option += 8;
        if (*option == '"') option++;
        if (!_wcsnicmp(option, L"list", 4) || !_wcsnicmp(option, L"value", 5) || !_wcsnicmp(option, L"textvaluelist", 13))
            *format = FORMAT_LIST;
        else if (!_wcsnicmp(option, L"csv", 3))
            *format = FORMAT_CSV;
        else if (!_wcsnicmp(option, L"table", 5) || !_wcsnicmp(option, L"texttable", 9))
            *format = FORMAT_TABLE;
        else
            return FALSE;
    }
    else return FALSE;
    return TRUE;
}

static BOOL is(int i, PCWSTR word)
{
    return i < token_count && !quoted[i] && !_wcsicmp(tokens[i], word);
}

int wmain(int argc, WCHAR *argv[])
{
    static PWSTR brief[] = { (PWSTR)L"Caption", (PWSTR)L"Name", (PWSTR)L"DeviceID", (PWSTR)L"Manufacturer",
                             (PWSTR)L"ProcessId", (PWSTR)L"State", (PWSTR)L"Size", (PWSTR)L"Version",
                             (PWSTR)L"SerialNumber" };
    PWSTR wanted[MAX_PROPS];
    PCWSTR class = NULL, namespace = L"ROOT\\CIMV2", where = NULL;
    FORMAT format = FORMAT_TABLE;
    IWbemServices *services;
    BOOL is_list = FALSE;
    int i, j, count = 0;

    out_file = GetStdHandle(STD_OUTPUT_HANDLE);
    split_command_line(GetCommandLineW());

    for (i = 0; i < token_count && tokens[i][0] == '/'; i++)
    {
        PWSTR value = wcschr(tokens[i], ':');

        if (!value) continue;
        value++;
        if (*value == '"') { value++; if (wcschr(value, '"')) *wcschr(value, '"') = 0; }
        if (!_wcsnicmp(tokens[i], L"/namespace:", 11))
        {
            while (*value == '\\') value++;
            namespace = value;
        }
        else if (!_wcsnicmp(tokens[i], L"/output:", 8) || !_wcsnicmp(tokens[i], L"/append:", 8))
        {
            BOOL append = !_wcsnicmp(tokens[i], L"/append:", 8);

            if (!_wcsicmp(value, L"stdout") || !_wcsicmp(value, L"clipboard")) continue;
            out_file = CreateFileW(value, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                                   append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (out_file == INVALID_HANDLE_VALUE) return GetLastError();
            SetFilePointer(out_file, 0, NULL, FILE_END);
        }
    }

    if (i >= token_count) return fail(STRING_CMDLINE_NOT_SUPPORTED);
    if (is(i, L"quit") || is(i, L"exit")) return 0;

    if (is(i, L"path"))
    {
        if (++i >= token_count) return fail(STRING_INVALID_PATH);
        class = tokens[i];
    }
    else
    {
        for (j = 0; j < ARRAYSIZE(alias_map); j++)
            if (!_wcsicmp(tokens[i], alias_map[j].alias)) class = alias_map[j].class;
        if (!class) return fail(STRING_ALIAS_NOT_FOUND);
    }
    i++;

    if (is(i, L"where"))
    {
        if (++i >= token_count) return fail(STRING_INVALID_QUERY);
        where = tokens[i++];
    }

    if (is(i, L"call"))
    {
        /* "create" is the one scripts use. The rest would need WMI to change things: say that we can't */
        if (_wcsicmp(class, L"Win32_Process") || !is(i + 1, L"create") || i + 2 >= token_count)
            return fail(STRING_CMDLINE_NOT_SUPPORTED);
        return create_process(tokens[i + 2], i + 4 < token_count && is(i + 3, L",") ? tokens[i + 4] : NULL);
    }

    if (is(i, L"get"))
    {
        for (i++; i < token_count; i++)
        {
            if (!quoted[i] && !wcscmp(tokens[i], L",")) continue;
            if (!quoted[i] && tokens[i][0] == '/')
            {
                if (!read_format(tokens[i], &format)) return fail(STRING_CMDLINE_NOT_SUPPORTED);
            }
            else
            {
                /* "a,b" in quotes, and Version/value without a space */
                PWSTR p = tokens[i], end;

                while (*p && count < MAX_PROPS)
                {
                    while (*p == ',' || *p == ' ') p++;
                    for (end = p; *end && *end != ',' && *end != ' ' && *end != '/'; end++) ;
                    if (*end == '/' && !read_format(end, &format)) return fail(STRING_CMDLINE_NOT_SUPPORTED);
                    if (end > p && _wcsnicmp(p, L"*", 1)) wanted[count++] = dup_len(p, end - p);
                    if (*end == '/') break;
                    p = end;
                }
            }
        }
    }
    else if (is(i, L"list") || i >= token_count)
    {
        is_list = TRUE;
        for (i++; i < token_count; i++)
        {
            if (is(i, L"full")) format = FORMAT_LIST, count = 0;
            else if (is(i, L"brief")) for (count = 0; count < ARRAYSIZE(brief); count++) wanted[count] = brief[count];
            else if (tokens[i][0] == '/' && !read_format(tokens[i], &format)) return fail(STRING_CMDLINE_NOT_SUPPORTED);
        }
    }
    else return fail(STRING_CMDLINE_NOT_SUPPORTED);

    services = open_namespace(namespace);
    if (!services) return fail(STRING_INVALID_QUERY);
    j = query(services, class, where, wanted, count, !is_list, format);
    IWbemServices_Release(services);
    CoUninitialize();
    return j;
}
