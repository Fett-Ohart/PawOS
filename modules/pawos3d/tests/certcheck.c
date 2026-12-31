/* certcheck.c : builds a server's certificate chain the way Steam's updater does and prints what the system says.
 * certcheck c0.der c1.der c2.der : the server's own certificate first, then the others it sent */
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
static void say(const char *f, ...) { char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); printf("%s", b); fflush(stdout); OutputDebugStringA(b); }
int main(int argc, char **argv)
{
    HCERTSTORE mem = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL), root;
    PCCERT_CONTEXT first = NULL, c = NULL; int i, n = 0; BYTE b[16384]; DWORD got;
    for (i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb"); if (!f) { say("no file %s\n", argv[i]); return 1; }
        got = fread(b, 1, sizeof b, f); fclose(f);
        c = CertCreateCertificateContext(X509_ASN_ENCODING, b, got);
        say("%s %s: error %lx\n", c ? "right" : "WRONG", argv[i], c ? 0 : GetLastError()); if (!c) return 1;
        CertAddCertificateContextToStore(mem, c, CERT_STORE_ADD_ALWAYS, NULL); if (!first) first = c;
    }
    root = CertOpenSystemStoreA(0, "ROOT"); for (c = NULL; (c = CertEnumCertificatesInStore(root, c));) n++;
    say("trusted roots: %d\n", n);
    static const DWORD flags[] = { 0, CERT_CHAIN_CACHE_END_CERT, CERT_CHAIN_REVOCATION_CHECK_CHAIN, CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT };
    for (i = 0; i < 4; i++) {
        static char *use[] = { (char *)szOID_PKIX_KP_SERVER_AUTH }; CERT_CHAIN_PARA p = { sizeof p }; PCCERT_CHAIN_CONTEXT ch = NULL; DWORD t = GetTickCount(), k;
        p.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND; p.RequestedUsage.Usage.cUsageIdentifier = 1; p.RequestedUsage.Usage.rgpszUsageIdentifier = use;
        BOOL ok = CertGetCertificateChain(NULL, first, NULL, mem, &p, flags[i], NULL, &ch);
        say("%s flags %08lx: ok %d, error flags %08lx, info %08lx, %lu ms\n", ok && !ch->TrustStatus.dwErrorStatus ? "right" : "WRONG", flags[i], ok, ok ? ch->TrustStatus.dwErrorStatus : GetLastError(), ok ? ch->TrustStatus.dwInfoStatus : 0, GetTickCount() - t);
        if (ok) for (k = 0; k < ch->rgpChain[0]->cElement; k++) { char nm[200]; PCERT_CHAIN_ELEMENT e = ch->rgpChain[0]->rgpElement[k];
            CertGetNameStringA(e->pCertContext, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, nm, sizeof nm); say("   %s: %08lx\n", nm, e->TrustStatus.dwErrorStatus); }
        if (ch) CertFreeCertificateChain(ch);
    }
    return 0;
}
