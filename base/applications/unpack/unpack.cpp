/*
 * PROJECT:     PawOS archive helper
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Opens zip, 7z, rar, tar and similar files for the folder windows
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * This is a program of its own, not a part of Explorer, on purpose: archives come
 * from strangers. If a nasty one manages to crash the code that reads it, only this
 * little helper goes down and the desktop stays up.
 *
 *   unpack.exe /here FILE    extract next to the archive
 *   unpack.exe /to FILE      ask for a folder, then extract there
 *   unpack.exe /list FILE    write what is inside to the standard output (listing.h)
 *   /quiet in front          no windows and no questions, only an exit code (for tests)
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <atlbase.h>
#include <atlcom.h>
#include <atlstr.h>
#include <atlcoll.h>
#include <atlconv.h>
#include <locale.h>

#include <archive.h>
#include <archive_entry.h>

#include "resource.h"
#include "safename.h"
#include "listing.h"

enum
{
    EXIT_DONE = 0,
    EXIT_USAGE = 1,
    EXIT_CANTOPEN = 2,
    EXIT_DAMAGED = 3,
    EXIT_LOCKED = 4,
    EXIT_CANTWRITE = 5,
    EXIT_CANCELLED = 6,
    EXIT_LEFTOUT = 7, /* Extracted, but some items were unsafe */
    EXIT_CRASHED = 8,
    EXIT_TRAP = 9,    /* Quiet mode only: looks like a zip bomb */
};

#define BLOCK_SIZE          (256 * 1024)
#define ROOM_TO_LEAVE       (64ull << 20)  /* Never fill the drive to the last byte */
#define HUGE_SIZE           (1ull << 30)   /* Ask when more than this comes out... */
#define HUGE_RATIO          200            /* ...of something this many times smaller */
#define MANY_ITEMS          100000
#define MAX_DEPTH           100

static bool g_Quiet = false;
static CStringW g_TempDir;      /* Our own unfinished folder, removed when something goes wrong */
static CStringW g_ArchiveName;  /* Without the path, for messages */

static CStringW FormatText(UINT id, ...)
{
    CStringW format(MAKEINTRESOURCEW(id));
    CStringW text;
    va_list args;
    va_start(args, id);
    text.FormatMessageV(format, &args);
    va_end(args);
    return text;
}

static CStringW ErrorText(DWORD error)
{
    CStringW text;
    PWSTR buffer = NULL;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, error, 0, (PWSTR)&buffer, 0, NULL))
    {
        text = buffer;
        LocalFree(buffer);
        text.TrimRight();
    }
    else
    {
        text.Format(L"(%lu)", error);
    }
    return text;
}

static int Say(PCWSTR text, UINT flags)
{
    if (g_Quiet)
        return (flags & MB_YESNO) ? IDNO : IDOK;
    CStringW title(MAKEINTRESOURCEW(IDS_TITLE));
    return MessageBoxW(NULL, text, title, flags | MB_SETFOREGROUND);
}

/* Removes a folder that this program made. It never puts links in there, and doesn't follow any. */
static void RemoveTree(const CStringW &dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(dir + L"\\*", &fd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            CStringW path = dir + L"\\" + fd.cFileName;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                DeleteFileW(path);
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                RemoveDirectoryW(path);
            else
                RemoveTree(path);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    RemoveDirectoryW(dir);
}

/********************** Reading the archive **********************/

/* One file of an archive. Big rar files can be split over several. */
struct CVolume
{
    CStringW Path;
    HANDLE hFile;
    BYTE *Buffer;

    CVolume(PCWSTR path) : Path(path), hFile(INVALID_HANDLE_VALUE), Buffer(NULL) { }
    ~CVolume() { Close(); }

    bool Open()
    {
        if (hFile != INVALID_HANDLE_VALUE)
            return true;
        hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (hFile == INVALID_HANDLE_VALUE)
            return false;
        if (!Buffer)
            Buffer = (BYTE*)malloc(BLOCK_SIZE);
        return Buffer != NULL;
    }
    void Close()
    {
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        hFile = INVALID_HANDLE_VALUE;
        free(Buffer);
        Buffer = NULL;
    }
};

static la_ssize_t VolumeRead(struct archive *a, void *data, const void **buffer)
{
    CVolume *volume = (CVolume*)data;
    DWORD read = 0;
    if (!volume->Open() || !ReadFile(volume->hFile, volume->Buffer, BLOCK_SIZE, &read, NULL))
    {
        archive_set_error(a, EIO, "Read error");
        return -1;
    }
    *buffer = volume->Buffer;
    return read;
}

static la_int64_t VolumeSeek(struct archive *a, void *data, la_int64_t offset, int whence)
{
    CVolume *volume = (CVolume*)data;
    LARGE_INTEGER distance, position;
    distance.QuadPart = offset;
    DWORD method = whence == SEEK_SET ? FILE_BEGIN : (whence == SEEK_CUR ? FILE_CURRENT : FILE_END);
    if (!volume->Open() || !SetFilePointerEx(volume->hFile, distance, &position, method))
    {
        archive_set_error(a, EIO, "Seek error");
        return ARCHIVE_FATAL;
    }
    return position.QuadPart;
}

static la_int64_t VolumeSkip(struct archive *a, void *data, la_int64_t request)
{
    CVolume *volume = (CVolume*)data;
    LARGE_INTEGER zero = {}, now, size;
    if (!volume->Open() || !SetFilePointerEx(volume->hFile, zero, &now, FILE_CURRENT) ||
        !GetFileSizeEx(volume->hFile, &size))
    {
        return 0;
    }
    la_int64_t left = size.QuadPart - now.QuadPart;
    if (request > left)
        request = left;
    if (request <= 0)
        return 0;
    now.QuadPart = request;
    return SetFilePointerEx(volume->hFile, now, NULL, FILE_CURRENT) ? request : 0;
}

static int VolumeClose(struct archive *a, void *data)
{
    ((CVolume*)data)->Close();
    return ARCHIVE_OK;
}

static int VolumeSwitch(struct archive *a, void *from, void *to)
{
    ((CVolume*)from)->Close();
    if (((CVolume*)to)->Open())
        return ARCHIVE_OK;
    archive_set_error(a, EIO, "Can't open the next part");
    return ARCHIVE_FATAL;
}

class CReader
{
    CAtlArray<CVolume*> m_Volumes;
    CStringA m_Password;
    int m_PasswordTries;

    void FindVolumes(PCWSTR file);
    static const char *AskPassword(struct archive *a, void *data);

public:
    struct archive *m_Archive;
    ULONG64 m_PackedSize;
    bool m_Raw;             /* One packed file without a name, such as notes.txt.gz */
    bool m_CancelledPassword;

    CReader() : m_PasswordTries(0), m_Archive(NULL), m_PackedSize(0), m_Raw(false), m_CancelledPassword(false) { }
    ~CReader()
    {
        if (m_Archive)
            archive_read_free(m_Archive);
        for (size_t i = 0; i < m_Volumes.GetCount(); ++i)
            delete m_Volumes[i];
        if (!m_Password.IsEmpty())
            SecureZeroMemory(m_Password.GetBuffer(), m_Password.GetLength());
    }

    DWORD Open(PCWSTR file);    /* A Windows error for a file that can't be read, not for a bad archive */
    bool IsZip() const { return (archive_format(m_Archive) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_ZIP; }
    static CStringW NameOf(struct archive_entry *entry);
    CStringW RawName() const;
};

/* Finds the other parts of name.part1.rar or name.rar + name.r00 */
void CReader::FindVolumes(PCWSTR file)
{
    CStringW path(file);
    CStringW lower(path);
    lower.MakeLower();

    if (lower.Right(4) == L".rar")
    {
        int part = lower.ReverseFind(L'.');
        int digits = part;
        while (digits > 0 && iswdigit(lower[digits - 1]))
            digits--;
        int cDigits = part - digits;
        if (cDigits > 0 && cDigits <= 5 && digits >= 5 && lower.Mid(digits - 5, 5) == L".part")
        {
            /* Whichever part was clicked, start at the first */
            for (int i = 1; i < 100000; ++i)
            {
                CStringW next;
                next.Format(L"%s%0*d%s", path.Left(digits).GetString(), cDigits, i, path.Mid(part).GetString());
                if (GetFileAttributesW(next) == INVALID_FILE_ATTRIBUTES)
                    break;
                m_Volumes.Add(new CVolume(next));
            }
        }
        else
        {
            m_Volumes.Add(new CVolume(path));
            for (int i = 0; i < 900; ++i)
            {
                CStringW next;
                next.Format(L"%s%c%02d", path.Left(path.GetLength() - 3).GetString(), L'r' + i / 100, i % 100);
                if (i / 100 > 8 || GetFileAttributesW(next) == INVALID_FILE_ATTRIBUTES)
                    break;
                m_Volumes.Add(new CVolume(next));
            }
        }
    }

    if (!m_Volumes.GetCount())
        m_Volumes.Add(new CVolume(path));
}

DWORD CReader::Open(PCWSTR file)
{
    FindVolumes(file);
    for (size_t i = 0; i < m_Volumes.GetCount(); ++i)
    {
        LARGE_INTEGER size;
        if (!m_Volumes[i]->Open() || !GetFileSizeEx(m_Volumes[i]->hFile, &size))
        {
            DWORD error = GetLastError();
            return error ? error : ERROR_OPEN_FAILED;
        }
        m_PackedSize += size.QuadPart;
        if (i > 0)
            m_Volumes[i]->Close();
    }

    m_Archive = archive_read_new();
    if (!m_Archive)
        return ERROR_NOT_ENOUGH_MEMORY;

    archive_read_support_filter_gzip(m_Archive);
    archive_read_support_filter_bzip2(m_Archive);
    archive_read_support_filter_xz(m_Archive);
    archive_read_support_filter_lzma(m_Archive);
    archive_read_support_filter_lzip(m_Archive);
    archive_read_support_filter_zstd(m_Archive);
    archive_read_support_filter_compress(m_Archive);
    archive_read_support_format_zip(m_Archive);
    archive_read_support_format_7zip(m_Archive);
    archive_read_support_format_rar(m_Archive);
    archive_read_support_format_rar5(m_Archive);
    archive_read_support_format_tar(m_Archive);
    archive_read_set_format_option(m_Archive, "tar", "hdrcharset", "UTF-8");

    /* "Raw" takes anything, so only allow it where one packed file is expected. Otherwise
       a damaged archive would come out as a file full of rubbish. */
    PCWSTR ext = PathFindExtensionW(file);
    static const PCWSTR single[] = { L".gz", L".bz2", L".xz", L".zst", L".lzma", L".lz", L".Z" };
    for (size_t i = 0; i < _countof(single); ++i)
        m_Raw = m_Raw || !_wcsicmp(ext, single[i]);
    if (m_Raw)
        archive_read_support_format_raw(m_Archive);

    archive_read_set_passphrase_callback(m_Archive, this, AskPassword);
    archive_read_set_read_callback(m_Archive, VolumeRead);
    archive_read_set_seek_callback(m_Archive, VolumeSeek);
    archive_read_set_skip_callback(m_Archive, VolumeSkip);
    archive_read_set_close_callback(m_Archive, VolumeClose);
    archive_read_set_switch_callback(m_Archive, VolumeSwitch);
    archive_read_set_callback_data(m_Archive, m_Volumes[0]);
    for (size_t i = 1; i < m_Volumes.GetCount(); ++i)
        archive_read_append_callback_data(m_Archive, m_Volumes[i]);

    /* A failure here shows up again when the first item is read */
    archive_read_open1(m_Archive);
    return ERROR_SUCCESS;
}

CStringW CReader::NameOf(struct archive_entry *entry)
{
    PCWSTR wide = archive_entry_pathname_w(entry);
    if (wide && *wide)
        return wide;
    PCSTR narrow = archive_entry_pathname(entry);
    if (!narrow)
        return CStringW();
    CStringW name(narrow); /* Not valid UTF-8 after all: take it as this PC's own letters */
    return name;
}

CStringW CReader::RawName() const
{
    CStringW name = PathFindFileNameW(m_Volumes[0]->Path);
    name = name.Left(name.ReverseFind(L'.'));
    return name.IsEmpty() ? CStringW(L"file") : name;
}

/********************** Asking for the password **********************/

struct PASSWORD_DIALOG
{
    CStringW Message;
    CStringW Password;
};

static INT_PTR CALLBACK PasswordProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PASSWORD_DIALOG *data = (PASSWORD_DIALOG*)GetWindowLongPtrW(hwnd, DWLP_USER);
    switch (msg)
    {
        case WM_INITDIALOG:
            SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
            data = (PASSWORD_DIALOG*)lParam;
            SetDlgItemTextW(hwnd, IDC_MESSAGE, data->Message);
            SendDlgItemMessageW(hwnd, IDC_PASSWORD, EM_LIMITTEXT, 127, 0);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK)
            {
                GetDlgItemTextW(hwnd, IDC_PASSWORD, data->Password.GetBuffer(128), 128);
                data->Password.ReleaseBuffer();
            }
            if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
                EndDialog(hwnd, LOWORD(wParam));
            return TRUE;
    }
    return FALSE;
}

/* libarchive calls this again when the password was wrong */
const char *CReader::AskPassword(struct archive *a, void *data)
{
    CReader *reader = (CReader*)data;
    if (g_Quiet || reader->m_CancelledPassword)
    {
        reader->m_CancelledPassword = true;
        return NULL;
    }
    PASSWORD_DIALOG dialog;
    dialog.Message = FormatText(reader->m_PasswordTries++ ? IDS_PASSWORD_AGAIN : IDS_PASSWORD_ASK,
                                g_ArchiveName.GetString());
    if (DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_PASSWORD), NULL,
                        PasswordProc, (LPARAM)&dialog) != IDOK)
    {
        reader->m_CancelledPassword = true;
        return NULL;
    }
    reader->m_Password = CStringA(CW2AEX<256>(dialog.Password, CP_UTF8));
    return reader->m_Password;
}

/********************** /list **********************/

static DWORD DosDateOf(struct archive_entry *entry)
{
    if (!archive_entry_mtime_is_set(entry))
        return 0;
    ULARGE_INTEGER time;
    time.QuadPart = (archive_entry_mtime(entry) + 11644473600ll) * 10000000ull;
    FILETIME utc = { time.LowPart, time.HighPart }, local;
    WORD date, clock;
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToDosDateTime(&local, &date, &clock))
        return 0;
    return MAKELONG(clock, date);
}

static int List(PCWSTR file)
{
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    CReader reader;
    if (reader.Open(file) != ERROR_SUCCESS)
        return EXIT_CANTOPEN;

    DWORD written, magic = UNPACK_LIST_MAGIC;
    if (!WriteFile(hOut, &magic, sizeof(magic), &written, NULL))
        return EXIT_CANTWRITE;

    CAtlArray<BYTE> out;
    for (int count = 0; count < UNPACK_LIST_MAX; ++count)
    {
        struct archive_entry *entry;
        int result = archive_read_next_header(reader.m_Archive, &entry);
        if (result == ARCHIVE_RETRY)
            continue;
        bool more = result == ARCHIVE_OK || result == ARCHIVE_WARN;

        if (more)
        {
            bool folder = archive_entry_filetype(entry) == AE_IFDIR;
            CStringW name;
            CStringW raw = archive_format(reader.m_Archive) == ARCHIVE_FORMAT_RAW ? reader.RawName() : CReader::NameOf(entry);
            if (!ArchiveSafeName(raw, name) || name.IsEmpty() || name.GetLength() > UNPACK_NAME_MAX)
                continue; /* Would not be extracted either */

            UNPACK_ITEM item = {};
            item.Size = archive_entry_size_is_set(entry) ? archive_entry_size(entry) : 0;
            item.DosDate = DosDateOf(entry);
            item.Flags = (folder ? UNPACK_ITEM_FOLDER : 0) |
                         (archive_entry_is_encrypted(entry) ? UNPACK_ITEM_LOCKED : 0);
            item.NameLength = (WORD)name.GetLength();

            size_t at = out.GetCount(), cbName = item.NameLength * sizeof(WCHAR);
            out.SetCount(at + sizeof(item) + cbName, 65536);
            memcpy(out.GetData() + at, &item, sizeof(item));
            memcpy(out.GetData() + at + sizeof(item), name.GetString(), cbName);
        }

        if (out.GetCount() > 32768 || (!more && out.GetCount()))
        {
            if (!WriteFile(hOut, out.GetData(), (DWORD)out.GetCount(), &written, NULL))
                return EXIT_CANTWRITE; /* Nobody is listening any more */
            out.SetCount(0, 65536);
        }
        if (!more)
            return result == ARCHIVE_EOF ? EXIT_DONE : EXIT_DAMAGED;
    }
    return EXIT_DONE;
}

/********************** /here and /to **********************/

class CExtractor
{
    CReader m_Reader;
    CStringW m_Dest;            /* Folder that gets the result */
    CComPtr<IProgressDialog> m_Progress;
    DWORD m_LastUpdate;

    ULONG64 m_Total;            /* Bytes that came out so far */
    ULONG64 m_NextRoomCheck;
    bool m_HugeAccepted;
    bool m_Fatal;               /* The damage is so bad that nothing after it can be read */
    int m_cFiles, m_cUnsafe, m_cLong, m_cLinks;

    enum STEP { STEP_OK, STEP_SKIP, STEP_DAMAGED, STEP_LOCKED, STEP_UNSUPPORTED, STEP_NOROOM, STEP_CANTWRITE, STEP_CANCEL, STEP_TRAP };
    DWORD m_Error;
    CStringW m_ErrorPath;

    bool Cancelled(PCWSTR current);
    STEP Grow(ULONG64 more);
    STEP Failure();
    STEP Write(struct archive_entry *entry, const CStringW &path);
    STEP Item(struct archive_entry *entry);
    STEP All();
    bool MakeFolders(const CStringW &path, int from);
    static CStringW FreeName(const CStringW &dir, const CStringW &name, bool folder);
    bool Deliver(const CStringW &suffixFormat);

public:
    CExtractor() : m_LastUpdate(0), m_Total(0), m_NextRoomCheck(0), m_HugeAccepted(false), m_Fatal(false),
                   m_cFiles(0), m_cUnsafe(0), m_cLong(0), m_cLinks(0), m_Error(0) { }
    int Run(PCWSTR file, bool ask);
};

bool CExtractor::Cancelled(PCWSTR current)
{
    if (!m_Progress)
        return false;
    DWORD now = GetTickCount();
    if (now - m_LastUpdate >= 150)
    {
        m_LastUpdate = now;
        if (current)
            m_Progress->SetLine(2, current, TRUE, NULL);
        m_Progress->SetProgress64(archive_filter_bytes(m_Reader.m_Archive, -1), max(m_Reader.m_PackedSize, 1));
    }
    return !!m_Progress->HasUserCancelled();
}

/* Called before 'more' bytes are written */
CExtractor::STEP CExtractor::Grow(ULONG64 more)
{
    if (more > (1ull << 60) || m_Total + more > (1ull << 60))
        return STEP_NOROOM;
    m_Total += more;

    if (!m_HugeAccepted && m_Total > HUGE_SIZE && m_Total / HUGE_RATIO > m_Reader.m_PackedSize)
    {
        if (g_Quiet)
            return STEP_TRAP;
        WCHAR packed[32], unpacked[32];
        StrFormatByteSizeW(m_Reader.m_PackedSize, packed, _countof(packed));
        StrFormatByteSizeW(m_Total, unpacked, _countof(unpacked));
        CStringW text = FormatText(IDS_HUGE, g_ArchiveName.GetString(), packed, unpacked);
        if (Say(text, MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
            return STEP_CANCEL;
        m_HugeAccepted = true;
    }

    if (m_Total >= m_NextRoomCheck)
    {
        ULARGE_INTEGER room;
        if (GetDiskFreeSpaceExW(g_TempDir, &room, NULL, NULL) && room.QuadPart < more + ROOM_TO_LEAVE)
            return STEP_NOROOM;
        m_NextRoomCheck = m_Total + ROOM_TO_LEAVE / 4;
    }
    return STEP_OK;
}

/* Finds out why libarchive gave up */
CExtractor::STEP CExtractor::Failure()
{
    if (m_Reader.m_CancelledPassword)
        return g_Quiet ? STEP_LOCKED : STEP_CANCEL;
    PCSTR text = archive_error_string(m_Reader.m_Archive);
    if (text && (StrStrIA(text, "encrypt") || StrStrIA(text, "passphrase")))
        return STEP_LOCKED;
    if (archive_read_has_encrypted_entries(m_Reader.m_Archive) > 0 && !m_Reader.IsZip())
        return STEP_LOCKED;
    if (text && (StrStrIA(text, "unsupported") || StrStrIA(text, "not supported")))
        return STEP_UNSUPPORTED;
    return STEP_DAMAGED;
}

bool CExtractor::MakeFolders(const CStringW &path, int from)
{
    int at = from;
    while ((at = path.Find(L'\\', at)) >= 0)
    {
        CStringW dir = path.Left(at++);
        if (!CreateDirectoryW(dir, NULL))
        {
            DWORD error = GetLastError();
            DWORD attributes = GetFileAttributesW(dir);
            if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                m_Error = error;
                return false;
            }
        }
    }
    return true;
}

static void SetTime(HANDLE hFile, struct archive_entry *entry)
{
    if (!archive_entry_mtime_is_set(entry))
        return;
    ULARGE_INTEGER time;
    time.QuadPart = (archive_entry_mtime(entry) + 11644473600ll) * 10000000ull + archive_entry_mtime_nsec(entry) / 100;
    if ((LONGLONG)time.QuadPart <= 0)
        return;
    FILETIME ft = { time.LowPart, time.HighPart };
    SetFileTime(hFile, NULL, NULL, &ft);
}

CExtractor::STEP CExtractor::Write(struct archive_entry *entry, const CStringW &path)
{
    HANDLE hFile = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        m_Error = GetLastError();
        DWORD attributes = GetFileAttributesW(path);
        if ((attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) ||
            m_Error == ERROR_INVALID_NAME || m_Error == ERROR_FILENAME_EXCED_RANGE)
        {
            m_cLong++;
            return STEP_SKIP;
        }
        m_ErrorPath = path;
        return STEP_CANTWRITE;
    }

    PCWSTR shown = PathFindFileNameW(path);
    STEP step = STEP_OK;
    ULONG64 end = 0;
    /* libarchive 3.8.12 calls an empty file inside a "solid" rar damaged, so don't ask it for the contents */
    bool empty = archive_format(m_Reader.m_Archive) == ARCHIVE_FORMAT_RAR_V5 &&
                 archive_entry_size_is_set(entry) && archive_entry_size(entry) == 0;
    while (!empty)
    {
        const void *data;
        size_t cb;
        la_int64_t offset;
        int result = archive_read_data_block(m_Reader.m_Archive, &data, &cb, &offset);
        if (result == ARCHIVE_EOF)
            break;
        if (result == ARCHIVE_RETRY)
            continue;
        if (result != ARCHIVE_OK)
        {
            /* A mere "warning" here means that the checksum is wrong, so the file is no good */
            step = result == ARCHIVE_WARN ? STEP_DAMAGED : Failure();
            m_Fatal = result == ARCHIVE_FATAL;
            break;
        }
        if (Cancelled(shown))
        {
            step = STEP_CANCEL;
            break;
        }
        if (!cb)
            continue;
        if (offset < 0)
        {
            step = STEP_DAMAGED;
            break;
        }
        if ((ULONG64)offset + cb > end)
        {
            step = Grow((ULONG64)offset + cb - end); /* Counts holes too */
            if (step != STEP_OK)
                break;
        }
        if ((ULONG64)offset != end)
        {
            LARGE_INTEGER position;
            position.QuadPart = offset;
            SetFilePointerEx(hFile, position, NULL, FILE_BEGIN);
        }
        DWORD written;
        if (!WriteFile(hFile, data, (DWORD)cb, &written, NULL) || written != cb)
        {
            m_Error = GetLastError();
            m_ErrorPath = path;
            step = (m_Error == ERROR_DISK_FULL || m_Error == ERROR_HANDLE_DISK_FULL) ? STEP_NOROOM : STEP_CANTWRITE;
            break;
        }
        end = (ULONG64)offset + cb;
    }

    /* A tar file can end in a hole */
    if (step == STEP_OK && archive_entry_sparse_count(entry) > 0 && archive_entry_size(entry) > (la_int64_t)end)
    {
        step = Grow(archive_entry_size(entry) - end);
        LARGE_INTEGER position;
        position.QuadPart = archive_entry_size(entry);
        if (step == STEP_OK && (!SetFilePointerEx(hFile, position, NULL, FILE_BEGIN) || !SetEndOfFile(hFile)))
            step = STEP_NOROOM;
    }

    if (step == STEP_OK)
        SetTime(hFile, entry);
    CloseHandle(hFile);
    if (step != STEP_OK)
        DeleteFileW(path); /* Never leave half a file that looks like a whole one */
    return step;
}

CExtractor::STEP CExtractor::Item(struct archive_entry *entry)
{
    CStringW original = archive_format(m_Reader.m_Archive) == ARCHIVE_FORMAT_RAW ? m_Reader.RawName() : CReader::NameOf(entry);
    CStringW name;
    if (!ArchiveSafeName(original, name))
    {
        m_cUnsafe++;
        return STEP_SKIP;
    }
    if (name.IsEmpty())
        return STEP_SKIP; /* "./", nothing to do */

    /* Room for the names as they will be in the end, which can be longer than the temporary one */
    int longest = max(g_TempDir.GetLength(), m_Dest.GetLength() + 1 + g_ArchiveName.GetLength() + 12);
    int depth = 0;
    for (int i = 0; i < name.GetLength(); ++i)
        depth += name[i] == L'\\';
    if (longest + 1 + name.GetLength() >= MAX_PATH || depth > MAX_DEPTH)
    {
        m_cLong++;
        return STEP_SKIP;
    }

    CStringW path = g_TempDir + L"\\" + name;
    int from = g_TempDir.GetLength() + 1;
    PCWSTR hardlink = archive_entry_hardlink_w(entry);
    int type = archive_entry_filetype(entry);

    if (type == AE_IFLNK || (!hardlink && type != AE_IFREG && type != AE_IFDIR && type != 0))
    {
        m_cLinks++;
        return STEP_SKIP;
    }
    if (!MakeFolders(type == AE_IFDIR && !hardlink ? path + L"\\" : path, from))
    {
        if (m_Error == ERROR_ALREADY_EXISTS || m_Error == ERROR_INVALID_NAME || m_Error == ERROR_FILENAME_EXCED_RANGE)
        {
            m_cLong++; /* A file is in the way of a folder */
            return STEP_SKIP;
        }
        m_ErrorPath = path;
        return m_Error == ERROR_DISK_FULL ? STEP_NOROOM : STEP_CANTWRITE;
    }
    if (hardlink)
    {
        /* The same file under a second name: make a copy, but only of what came out of this archive */
        CStringW target;
        if (!ArchiveSafeName(hardlink, target) || target.IsEmpty())
        {
            m_cUnsafe++;
            return STEP_SKIP;
        }
        CStringW source = g_TempDir + L"\\" + target;
        if (!source.CompareNoCase(path))
            return STEP_SKIP;
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (!GetFileAttributesExW(source, GetFileExInfoStandard, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            m_cLinks++;
            return STEP_SKIP;
        }
        STEP step = Grow(((ULONG64)info.nFileSizeHigh << 32) | info.nFileSizeLow);
        if (step != STEP_OK)
            return step;
        if (!CopyFileW(source, path, FALSE))
        {
            m_cLinks++;
            return STEP_SKIP;
        }
        m_cFiles++;
        return STEP_OK;
    }
    if (type == AE_IFDIR)
        return STEP_OK;

    STEP step = Write(entry, path);
    if (step == STEP_OK)
        m_cFiles++;
    return step;
}

CExtractor::STEP CExtractor::All()
{
    int cItems = 0;
    bool manyAccepted = false, damaged = false;
    for (;;)
    {
        struct archive_entry *entry;
        int result = archive_read_next_header(m_Reader.m_Archive, &entry);
        if (result == ARCHIVE_EOF)
            return damaged ? STEP_DAMAGED : STEP_OK;
        if (result != ARCHIVE_RETRY && result != ARCHIVE_OK && result != ARCHIVE_WARN)
            return Failure();
        if (Cancelled(NULL))
            return STEP_CANCEL;
        if (++cItems > MANY_ITEMS && !manyAccepted)
        {
            if (g_Quiet)
                return STEP_TRAP;
            CStringW text = FormatText(IDS_MANY, g_ArchiveName.GetString(), MANY_ITEMS);
            if (Say(text, MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
                return STEP_CANCEL;
            manyAccepted = true;
        }
        if (result == ARCHIVE_RETRY)
            continue;
        /* "Raw" is only for something that really was packed */
        if (archive_format(m_Reader.m_Archive) == ARCHIVE_FORMAT_RAW &&
            archive_filter_code(m_Reader.m_Archive, 0) == ARCHIVE_FILTER_NONE)
        {
            return STEP_DAMAGED;
        }

        m_Fatal = true;
        STEP step = Item(entry);
        if (step == STEP_DAMAGED && !m_Fatal)
            damaged = true; /* The rest may still be fine */
        else if (step != STEP_OK && step != STEP_SKIP)
            return step;
    }
}

/* "Holiday", else "Holiday (2)", "Holiday (3)"... */
CStringW CExtractor::FreeName(const CStringW &dir, const CStringW &name, bool folder)
{
    CStringW path = dir + L"\\" + name;
    int dot = folder ? -1 : name.ReverseFind(L'.');
    CStringW stem = dot > 0 ? name.Left(dot) : name;
    CStringW ext = dot > 0 ? name.Mid(dot) : CStringW();
    for (int i = 2; GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES && i < 10000; ++i)
        path.Format(L"%s\\%s (%d)%s", dir.GetString(), stem.GetString(), i, ext.GetString());
    return path;
}

/* Moves the finished files out of the temporary folder. Never replaces anything. */
bool CExtractor::Deliver(const CStringW &format)
{
    WIN32_FIND_DATAW fd, only = {};
    int count = 0;
    HANDLE hFind = FindFirstFileW(g_TempDir + L"\\*", &fd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..") && ++count == 1)
                only = fd;
        } while (count < 2 && FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    CStringW from = g_TempDir, to;
    bool folder = true;
    if (count == 1 && format.IsEmpty())
    {
        /* One thing inside: put it here directly, no folder around it */
        folder = !!(only.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        from = g_TempDir + L"\\" + only.cFileName;
        to = FreeName(m_Dest, only.cFileName, folder);
    }
    else
    {
        /* photos.tar.gz becomes "photos", music.part1.rar becomes "music" */
        CStringW name = g_ArchiveName;
        PathRemoveExtensionW(name.GetBuffer());
        name.ReleaseBuffer();
        CStringW second = PathFindExtensionW(name);
        if (!second.CompareNoCase(L".tar") || (!_wcsnicmp(second, L".part", 5) && iswdigit(second.GetLength() > 5 ? second[5] : 0)))
            name = name.Left(name.GetLength() - second.GetLength());
        CStringW safe;
        if (!ArchiveSafeName(name, safe) || safe.IsEmpty())
            safe = L"Archive";
        if (!format.IsEmpty())
        {
            CStringW decorated;
            decorated.FormatMessage(format, safe.GetString());
            safe = decorated;
        }
        SetFileAttributesW(g_TempDir, FILE_ATTRIBUTE_NORMAL);
        to = FreeName(m_Dest, safe, true);
    }

    /* A scanner may still be looking at the new files, so be a little patient */
    BOOL moved = FALSE;
    for (int i = 0; i < 10 && !moved; ++i)
    {
        if (i)
            Sleep(200);
        moved = MoveFileW(from, to);
    }
    if (!moved)
    {
        m_Error = GetLastError();
        m_ErrorPath = to;
        return false;
    }
    if (from != g_TempDir)
        RemoveTree(g_TempDir);
    g_TempDir.Empty();
    SHChangeNotify(folder ? SHCNE_MKDIR : SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSH, to, NULL);
    return true;
}

static bool PickFolder(CStringW &folder)
{
    if (g_Quiet)
        return false;
    CStringW title(MAKEINTRESOURCEW(IDS_PICKFOLDER));
    WCHAR path[MAX_PATH];
    BROWSEINFOW bi = {};
    bi.pszDisplayName = path;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_NEWDIALOGSTYLE | BIF_RETURNONLYFSDIRS;
    CComHeapPtr<ITEMIDLIST> pidl;
    pidl.Attach(SHBrowseForFolderW(&bi));
    if (!pidl || !SHGetPathFromIDListW(pidl, path))
        return false;
    folder = path;
    folder.TrimRight(L'\\');
    return true;
}

static bool MakeTempFolder(const CStringW &dest)
{
    for (DWORD i = 0; i < 100; ++i)
    {
        CStringW path;
        path.Format(L"%s\\~unpack%04x", dest.GetString(), (GetTickCount() + GetCurrentProcessId() * 7 + i) & 0xFFFF);
        if (CreateDirectoryW(path, NULL))
        {
            SetFileAttributesW(path, FILE_ATTRIBUTE_HIDDEN);
            g_TempDir = path;
            return true;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            return false;
    }
    return false;
}

int CExtractor::Run(PCWSTR file, bool ask)
{
    DWORD error = m_Reader.Open(file);
    if (error != ERROR_SUCCESS)
    {
        Say(FormatText(IDS_CANTOPEN, g_ArchiveName.GetString(), ErrorText(error).GetString()), MB_ICONERROR);
        return EXIT_CANTOPEN;
    }

    m_Dest = file;
    m_Dest = m_Dest.Left(max(m_Dest.ReverseFind(L'\\'), 0));
    if (ask && !PickFolder(m_Dest))
        return EXIT_CANCELLED;
    while (!MakeTempFolder(m_Dest))
    {
        /* On a CD, for example: let the user choose another place */
        error = GetLastError();
        Say(FormatText(IDS_CANTWRITE, m_Dest.GetString(), ErrorText(error).GetString()), MB_ICONWARNING);
        if (!PickFolder(m_Dest))
            return g_Quiet ? EXIT_CANTWRITE : EXIT_CANCELLED;
    }

    if (!g_Quiet && SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER,
                                               IID_IProgressDialog, (void**)&m_Progress)))
    {
        CStringW title(MAKEINTRESOURCEW(IDS_TITLE)), stopping(MAKEINTRESOURCEW(IDS_CANCELLING));
        m_Progress->SetTitle(title);
        m_Progress->SetCancelMsg(stopping, NULL);
        m_Progress->SetLine(1, FormatText(IDS_WORKING, g_ArchiveName.GetString()), FALSE, NULL);
        m_Progress->StartProgressDialog(NULL, NULL, PROGDLG_AUTOTIME | PROGDLG_NOMINIMIZE, NULL);
    }

    STEP step = All();
    if (step == STEP_OK && !m_cFiles && !m_cUnsafe && !m_cLong && !m_cLinks && PathIsDirectoryEmptyW(g_TempDir))
    {
        if (m_Progress)
            m_Progress->StopProgressDialog();
        RemoveTree(g_TempDir);
        Say(FormatText(IDS_EMPTY, g_ArchiveName.GetString()), MB_ICONINFORMATION);
        return EXIT_DONE;
    }
    if (step == STEP_OK && !PathIsDirectoryEmptyW(g_TempDir) && !Deliver(CStringW()))
        step = STEP_CANTWRITE;

    if (m_Progress)
    {
        m_Progress->StopProgressDialog();
        m_Progress.Release();
    }

    int code = EXIT_DONE;
    switch (step)
    {
        case STEP_OK:
        case STEP_SKIP:
            if (m_cUnsafe || m_cLong || m_cLinks)
            {
                CStringW text = FormatText(IDS_LEFTOUT, g_ArchiveName.GetString());
                if (m_cUnsafe)
                    text += FormatText(IDS_LEFTOUT_UNSAFE, m_cUnsafe);
                if (m_cLong)
                    text += FormatText(IDS_LEFTOUT_LONG, m_cLong);
                if (m_cLinks)
                    text += FormatText(IDS_LEFTOUT_LINK, m_cLinks);
                Say(text, m_cUnsafe ? MB_ICONWARNING : MB_ICONINFORMATION);
                code = EXIT_LEFTOUT;
            }
            break;
        case STEP_DAMAGED:
            code = EXIT_DAMAGED;
            if (!m_cFiles)
            {
                /* Did it even look like an archive? */
                UINT id = archive_format(m_Reader.m_Archive) ? IDS_DAMAGED : IDS_NOTARCHIVE;
                Say(FormatText(id, g_ArchiveName.GetString()), MB_ICONERROR);
            }
            else if (Say(FormatText(IDS_DAMAGED_KEEP, g_ArchiveName.GetString(), m_cFiles), MB_YESNO | MB_ICONWARNING) == IDYES)
            {
                CStringW format(MAKEINTRESOURCEW(IDS_DAMAGED_NAME));
                Deliver(format);
            }
            break;
        case STEP_LOCKED:
            code = EXIT_LOCKED;
            Say(FormatText(m_Reader.IsZip() ? IDS_WRONGPASSWORD : IDS_LOCKED, g_ArchiveName.GetString()), MB_ICONWARNING);
            break;
        case STEP_UNSUPPORTED:
            code = EXIT_DAMAGED;
            Say(FormatText(IDS_UNSUPPORTED, g_ArchiveName.GetString()), MB_ICONWARNING);
            break;
        case STEP_NOROOM:
            code = EXIT_CANTWRITE;
            /* Free the space first, so the message is true */
            if (!g_TempDir.IsEmpty())
                RemoveTree(g_TempDir);
            g_TempDir.Empty();
            Say(CStringW(MAKEINTRESOURCEW(IDS_NOROOM)), MB_ICONERROR);
            break;
        case STEP_CANTWRITE:
            code = EXIT_CANTWRITE;
            Say(FormatText(IDS_CANTWRITE, m_ErrorPath.GetString(), ErrorText(m_Error).GetString()), MB_ICONERROR);
            break;
        case STEP_CANCEL:
            code = EXIT_CANCELLED;
            break;
        case STEP_TRAP:
            code = EXIT_TRAP;
            break;
    }

    if (!g_TempDir.IsEmpty())
        RemoveTree(g_TempDir);
    g_TempDir.Empty();
    return code;
}

/********************** Start **********************/

static LONG WINAPI Crashed(PEXCEPTION_POINTERS)
{
    static LONG once = 0;
    if (!InterlockedExchange(&once, 1))
    {
        if (!g_TempDir.IsEmpty())
            RemoveTree(g_TempDir);
        if (!g_Quiet)
        {
            CStringW text(MAKEINTRESOURCEW(IDS_CRASHED));
            Say(text, MB_ICONERROR);
        }
    }
    TerminateProcess(GetCurrentProcess(), EXIT_CRASHED);
    return EXCEPTION_EXECUTE_HANDLER;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(Crashed);
    setlocale(LC_ALL, "");

    int argc = 0;
    PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int arg = 1;
    if (argv && argc > arg && !_wcsicmp(argv[arg], L"/quiet"))
    {
        g_Quiet = true;
        arg++;
    }
    if (!argv || argc != arg + 2)
    {
        Say(CStringW(MAKEINTRESOURCEW(IDS_USAGE)), MB_ICONINFORMATION);
        return EXIT_USAGE;
    }

    WCHAR file[MAX_PATH];
    DWORD cch = GetFullPathNameW(argv[arg + 1], _countof(file), file, NULL);
    if (!cch || cch >= _countof(file))
        return EXIT_USAGE;
    g_ArchiveName = PathFindFileNameW(file);

    if (!_wcsicmp(argv[arg], L"/list"))
    {
        g_Quiet = true;
        return List(file);
    }

    bool ask = !_wcsicmp(argv[arg], L"/to");
    if (!ask && _wcsicmp(argv[arg], L"/here"))
    {
        Say(CStringW(MAKEINTRESOURCEW(IDS_USAGE)), MB_ICONINFORMATION);
        return EXIT_USAGE;
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int code;
    {
        CExtractor extractor;
        code = extractor.Run(file, ask);
    }
    CoUninitialize();
    return code;
}
