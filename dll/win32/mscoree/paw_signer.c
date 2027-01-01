/*
 * PROJECT:     PawOS .NET runtime loader
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Lets .NET programs ask who signed a file
 *
 * X509Certificate.CreateFromSignedFile() and "new X509Certificate2(file)" take
 * any signed file on Windows: programs, driver catalogs, MSI packages, cabinets.
 * Mono hands the whole file to its certificate reader, which only knows plain
 * certificates. PawX509FromData() stands in front of that reader (see
 * load_mono), and for a signed file passes on the signer's certificate.
 * Whether the signature is right is not decided here, just as on Windows:
 * that is the job of WinVerifyTrust().
 */


#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "wincrypt.h"
#include "wintrust.h"

#include "wine/debug.h"


WINE_DEFAULT_DEBUG_CHANNEL(mscoree);

/* Mono's reader: format 1 is DER, 2 is PEM */
typedef void *(CDECL *X509_FROM_DATA)(const void *data, int len, int format);

static X509_FROM_DATA mono_x509_from_data;
static WCHAR btls_path[MAX_PATH];

/* Gives the file with Mono's certificate reader, in UTF-8 */
BOOL paw_signer_init(const WCHAR *mono_path, char *library, int size)
{
#ifdef _WIN64
    static const WCHAR name[] = L"\\lib\\x86_64\\libmono-btls-shared.dll";
#else
    static const WCHAR name[] = L"\\lib\\x86\\libmono-btls-shared.dll";
#endif

    if (lstrlenW(mono_path) + ARRAY_SIZE(name) > ARRAY_SIZE(btls_path)) return FALSE;
    lstrcpyW(btls_path, mono_path);
    lstrcatW(btls_path, name);
    return WideCharToMultiByte(CP_UTF8, 0, btls_path, -1, library, size, NULL, NULL) != 0;
}

/* The signature inside a program file, NULL if there is none */
static const BYTE *find_pe_signature(const BYTE *data, DWORD len, DWORD *size)
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)data;
    const IMAGE_NT_HEADERS32 *nt;
    const IMAGE_DATA_DIRECTORY *dir;
    const WIN_CERTIFICATE *cert;
    DWORD count;

    if (len < sizeof(*dos) || dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    if (dos->e_lfanew < 0 || len < sizeof(IMAGE_NT_HEADERS64) ||
        dos->e_lfanew > len - sizeof(IMAGE_NT_HEADERS64)) return NULL;
    nt = (const IMAGE_NT_HEADERS32 *)(data + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;

    if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        dir = ((const IMAGE_NT_HEADERS64 *)nt)->OptionalHeader.DataDirectory;
        count = ((const IMAGE_NT_HEADERS64 *)nt)->OptionalHeader.NumberOfRvaAndSizes;
    }
    else
    {
        dir = nt->OptionalHeader.DataDirectory;
        count = nt->OptionalHeader.NumberOfRvaAndSizes;
    }
    if (count <= IMAGE_DIRECTORY_ENTRY_SECURITY) return NULL;
    dir += IMAGE_DIRECTORY_ENTRY_SECURITY;

    /* For this entry the address is a place in the file */
    if (!dir->VirtualAddress || dir->VirtualAddress >= len ||
        len - dir->VirtualAddress < sizeof(*cert)) return NULL;
    cert = (const WIN_CERTIFICATE *)(data + dir->VirtualAddress);
    if (cert->wCertificateType != WIN_CERT_TYPE_PKCS_SIGNED_DATA ||
        cert->dwLength <= FIELD_OFFSET(WIN_CERTIFICATE, bCertificate) ||
        cert->dwLength > len - dir->VirtualAddress) return NULL;

    *size = cert->dwLength - FIELD_OFFSET(WIN_CERTIFICATE, bCertificate);
    return cert->bCertificate;
}

/* MSI packages and cabinets: crypt32 finds their signature, but wants a file */
static BOOL query_as_file(const BYTE *data, DWORD len, HCERTSTORE *store, HCRYPTMSG *msg)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    DWORD written;
    HANDLE file;
    BOOL ret;

    if (!GetTempPathW(ARRAY_SIZE(dir), dir) || !GetTempFileNameW(dir, L"sig", 0, path)) return FALSE;
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    ret = file != INVALID_HANDLE_VALUE;
    if (ret)
    {
        ret = WriteFile(file, data, len, &written, NULL) && written == len;
        CloseHandle(file);
    }
    if (ret)
        ret = CryptQueryObject(CERT_QUERY_OBJECT_FILE, path, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                               CERT_QUERY_FORMAT_FLAG_BINARY, 0, NULL, NULL, NULL, store, msg, NULL);
    DeleteFileW(path);
    return ret;
}

static PCCERT_CONTEXT find_signer(const BYTE *data, DWORD len)
{
    static const BYTE ole_magic[] = { 0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1 };
    PCCERT_CONTEXT cert = NULL;
    HCERTSTORE store = NULL;
    HCRYPTMSG msg = NULL;
    CERT_INFO *info;
    const BYTE *sig;
    DWORD size;
    BOOL ret;

    if (len < sizeof(ole_magic)) return NULL;

    if (!memcmp(data, ole_magic, sizeof(ole_magic)) || !memcmp(data, "MSCF", 4))
        ret = query_as_file(data, len, &store, &msg);
    else
    {
        CERT_BLOB blob;

        if (data[0] == 'M' && data[1] == 'Z')
        {
            if (!(sig = find_pe_signature(data, len, &size))) return NULL;
        }
        else
        {
            sig = data;
            size = len;
        }
        blob.cbData = size;
        blob.pbData = (BYTE *)sig;
        ret = CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED,
                               CERT_QUERY_FORMAT_FLAG_ALL, 0, NULL, NULL, NULL, &store, &msg, NULL);
    }
    if (!ret) return NULL;

    if (CryptMsgGetParam(msg, CMSG_SIGNER_CERT_INFO_PARAM, 0, NULL, &size) &&
        (info = HeapAlloc(GetProcessHeap(), 0, size)))
    {
        if (CryptMsgGetParam(msg, CMSG_SIGNER_CERT_INFO_PARAM, 0, info, &size))
            cert = CertGetSubjectCertificateFromStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, info);
        HeapFree(GetProcessHeap(), 0, info);
    }
    if (msg) CryptMsgClose(msg);
    if (store) CertCloseStore(store, 0);
    return cert;
}

/* Called by Mono in place of mono_btls_x509_from_data */
void * WINAPI PawX509FromData(const void *data, int len, int format)
{
    PCCERT_CONTEXT cert;
    void *ret;

    TRACE("(%p, %d, %d)\n", data, len, format);

    if (!mono_x509_from_data)
    {
        HMODULE module = LoadLibraryW(btls_path);
        X509_FROM_DATA func = module ? (X509_FROM_DATA)GetProcAddress(module, "mono_btls_x509_from_data") : NULL;
        if (!func)
        {
            ERR("no certificate reader in %s\n", debugstr_w(btls_path));
            return NULL;
        }
        mono_x509_from_data = func;
    }

    if ((ret = mono_x509_from_data(data, len, format)) || !data || len <= 0) return ret;

    if ((cert = find_signer(data, len)))
    {
        ret = mono_x509_from_data(cert->pbCertEncoded, cert->cbCertEncoded, 1);
        CertFreeCertificateContext(cert);
    }
    return ret;
}
