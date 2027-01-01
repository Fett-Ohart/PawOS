/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds out if a server's certificate is right
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawvpn.h"
#include <wincrypt.h>

DWORD CertIsServer(PCCERT_CONTEXT Cert, PCSTR Host)
{
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    CERT_CHAIN_ENGINE_CONFIG Config = { sizeof(Config) };
    HCERTCHAINENGINE Engine = NULL;
    CERT_CHAIN_PARA Para = { sizeof(Para) };
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA Ssl = { { sizeof(Ssl) } };
    CERT_CHAIN_POLICY_PARA Policy = { sizeof(Policy) };
    CERT_CHAIN_POLICY_STATUS Result = { sizeof(Result) };
    LPSTR Usage[] = { (LPSTR)szOID_PKIX_KP_SERVER_AUTH };
    WCHAR Name[PAWVPN_MAX_NAME + 1];
    DWORD Error;

    if (!MultiByteToWideChar(CP_UTF8, 0, Host, -1, Name, _countof(Name)))
        return ERROR_BAD_PHONE_NUMBER;
    Para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    Para.RequestedUsage.Usage.cUsageIdentifier = 1;
    Para.RequestedUsage.Usage.rgpszUsageIdentifier = Usage;
    /* An engine of its own reads the trusted certificates afresh: one may just have been installed */
    if (!CertCreateCertificateChainEngine(&Config, &Engine))
        Engine = NULL;
    if (!CertGetCertificateChain(Engine, Cert, NULL, Cert->hCertStore, &Para, 0, NULL, &Chain))
        Error = GetLastError();
    else
    {
        Ssl.dwAuthType = AUTHTYPE_SERVER;
        Ssl.pwszServerName = Name;
        Policy.pvExtraPolicyPara = &Ssl;
        if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, Chain, &Policy, &Result))
            Error = GetLastError();
        else
            Error = Result.dwError;
        CertFreeCertificateChain(Chain);
    }
    if (Engine)
        CertFreeCertificateChainEngine(Engine);
    if (Error != ERROR_SUCCESS)
        Say(L"the server's certificate: %08lx", Error);
    return Error;
}
