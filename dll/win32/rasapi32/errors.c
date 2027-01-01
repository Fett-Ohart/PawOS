/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What went wrong, in words
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasapi32.h"

static const struct { DWORD Error; LPCWSTR Text; } Texts[] =
{
    { PENDING, L"The connection is still being made." },
    { ERROR_INVALID_PORT_HANDLE, L"This connection doesn't exist any more." },
    { ERROR_BUFFER_TOO_SMALL, L"The program didn't leave enough room for the answer." },
    { ERROR_DEVICE_DOES_NOT_EXIST, L"The device that this connection uses isn't there." },
    { ERROR_DEVICETYPE_DOES_NOT_EXIST, L"PawOS can't dial this kind of connection yet." },
    { ERROR_PORT_NOT_CONNECTED, L"The connection isn't up." },
    { ERROR_CANNOT_OPEN_PHONEBOOK, L"The phonebook, the file with the connections, can't be opened." },
    { ERROR_CANNOT_LOAD_PHONEBOOK, L"The phonebook, the file with the connections, can't be read." },
    { ERROR_CANNOT_FIND_PHONEBOOK_ENTRY, L"There's no connection with this name." },
    { ERROR_CANNOT_WRITE_PHONEBOOK, L"The connection can't be saved. Connections for everybody can only be changed by an administrator." },
    { ERROR_CORRUPT_PHONEBOOK, L"The phonebook, the file with the connections, is damaged." },
    { ERROR_DISCONNECTION, L"The connection was cut." },
    { ERROR_REMOTE_DISCONNECTION, L"The other side ended the connection." },
    { ERROR_HARDWARE_FAILURE, L"The device that this connection uses has failed." },
    { ERROR_USER_DISCONNECTION, L"The connection was ended on this PC." },
    { ERROR_INVALID_SIZE, L"The program asked in a way that PawOS doesn't know." },
    { ERROR_PORT_NOT_AVAILABLE, L"The device that this connection uses is busy." },
    { ERROR_REQUEST_TIMEOUT, L"The other side took too long to answer." },
    { ERROR_AUTH_INTERNAL, L"Signing in failed because of an error on this PC." },
    { ERROR_RESTRICTED_LOGON_HOURS, L"This account may not sign in at this time of day." },
    { ERROR_ACCT_DISABLED, L"This account is switched off." },
    { ERROR_PASSWD_EXPIRED, L"The password has expired and has to be changed." },
    { ERROR_NO_DIALIN_PERMISSION, L"This account isn't allowed to use the VPN. Its administrator can allow it." },
    { ERROR_SERVER_NOT_RESPONDING, L"The server doesn't answer." },
    { ERROR_NO_CONNECTION, L"The connection was cut." },
    { ERROR_LINE_BUSY, L"The line is busy." },
    { ERROR_NO_ANSWER, L"The server doesn't answer. Is this PC online, and is the server's address right?" },
    { ERROR_NO_CARRIER, L"There's no connection to the other side." },
    { ERROR_AUTHENTICATION_FAILURE, L"The server didn't accept the user name and password." },
    { ERROR_BAD_CALLBACK_NUMBER, L"The callback number isn't right." },
    { ERROR_ACCT_EXPIRED, L"This account has expired." },
    { ERROR_CHANGING_PASSWORD, L"The password couldn't be changed." },
    { ERROR_RASMAN_CANNOT_INITIALIZE, L"The service \"Remote Access Connection Manager\" doesn't start. Look for it under Services in the Administrative Tools." },
    { ERROR_IP_CONFIGURATION, L"The settings that the server gave this PC don't work." },
    { ERROR_NO_IP_ADDRESSES, L"The server has no address left for this PC." },
    { ERROR_PPP_TIMEOUT, L"The server took too long to answer while signing in." },
    { ERROR_PPP_REMOTE_TERMINATED, L"The server ended the connection while signing in." },
    { ERROR_PPP_NO_PROTOCOLS_CONFIGURED, L"PawOS and the server have no protocol in common." },
    { ERROR_PPP_NO_RESPONSE, L"The server doesn't answer while signing in." },
    { ERROR_PPP_INVALID_PACKET, L"The server's answer makes no sense." },
    { ERROR_PHONE_NUMBER_TOO_LONG, L"The server's address is too long." },
    { ERROR_PROTOCOL_NOT_CONFIGURED, L"This connection doesn't use this protocol." },
    { ERROR_PPP_NOT_CONVERGING, L"PawOS and the server couldn't agree on the settings." },
    { ERROR_PPP_CP_REJECTED, L"The server refused a protocol that is needed." },
    { ERROR_PPP_NO_ADDRESS_ASSIGNED, L"The server gave this PC no address." },
    { ERROR_NO_LOCAL_ENCRYPTION, L"The server wants an encryption that this PC doesn't have." },
    { ERROR_NO_REMOTE_ENCRYPTION, L"The server doesn't encrypt the way this connection asks for." },
    { ERROR_REMOTE_REQUIRES_ENCRYPTION, L"The server wants encryption, but it's switched off for this connection." },
    { ERROR_BAD_PHONE_NUMBER, L"The server's address isn't right." },
    { ERROR_HANGUP_FAILED, L"The connection couldn't be ended." },
    { ERROR_DIAL_ALREADY_IN_PROGRESS, L"This connection is being made already." },
    { ERROR_VALIDATING_SERVER_CERT, L"The server couldn't prove that it's the right one. PawOS hasn't sent it your password." },
    { PAWVPN_ERROR_NAME, L"The server's name isn't known. Is this PC online, and is the name spelled right?" },
    { PAWVPN_ERROR_NO_VPN, L"There's a computer at this address, but it doesn't offer this kind of VPN." },
    { PAWVPN_ERROR_LOGIN_KIND, L"This server wants another kind of sign-in than a user name and a password (MS-CHAP v2)." },
    { PAWVPN_ERROR_NO_COMMON, L"PawOS and the server have no safe encryption in common. Whoever looks after the server can switch on a newer one." },
    { CERT_E_UNTRUSTEDROOT, L"PawOS doesn't know who vouches for this server, so it hasn't sent it your password. Many companies give out a certificate file for this: open it, install it, then try again." },
    { CERT_E_CHAINING, L"PawOS doesn't know who vouches for this server, so it hasn't sent it your password. Many companies give out a certificate file for this: open it, install it, then try again." },
    { CERT_E_CN_NO_MATCH, L"The server's certificate is for another name. Use the name exactly as you got it, not its number address. PawOS hasn't sent your password." },
    { CERT_E_EXPIRED, L"The server's certificate has run out, or this PC's date is wrong. PawOS hasn't sent your password." },
    { CERT_E_REVOKED, L"The server's certificate was taken back by those who gave it out. PawOS hasn't sent your password." },
    { CERT_E_WRONG_USAGE, L"The server's certificate isn't meant for a server. PawOS hasn't sent your password." },
    { TRUST_E_CERT_SIGNATURE, L"The server's certificate isn't genuine. PawOS hasn't sent your password." },
    { ERROR_NO_CERTIFICATE, L"The certificate that this connection needs isn't on this PC." },
};

LPCWSTR ErrorText(DWORD Error)
{
    DWORD i;

    for (i = 0; i < _countof(Texts); i++)
        if (Texts[i].Error == Error)
            return Texts[i].Text;
    return NULL;
}
