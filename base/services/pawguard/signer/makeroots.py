#!/usr/bin/env python3
"""Makes roots.h: python3 makeroots.py cert.pem ... > roots.h

The certificates came from Mozilla's list of root certificates (Debian's ca-certificates, and older copies of the list in
certifi for DigiCert Assured ID and Entrust, which still vouch for programs and time stamps). Look at each one's SHA-256
on the page of its authority before you add it."""
import subprocess
import sys


def openssl(path, *what):
    return subprocess.run(['openssl', 'x509', '-in', path, *what], capture_output=True, check=True).stdout


print('''/*
 * PROJECT:     PawOS file guard
 * LICENSE:     Public certificates of the authorities named below
 * PURPOSE:     The authorities whose word counts for signed programs
 *
 * Made by makeroots.py. Don't edit by hand.
 */

#pragma once
''')
for number, path in enumerate(sys.argv[1:]):
    der = openssl(path, '-outform', 'DER')
    name = openssl(path, '-noout', '-subject', '-nameopt', 'RFC2253,sep_comma_plus').decode().strip()
    print('/*', name, '*/')
    print('/*', openssl(path, '-noout', '-sha256', '-fingerprint').decode().strip(), '*/')
    print('static const unsigned char Root%d[] =\n{' % number)
    for i in range(0, len(der), 16):
        print('    ' + ' '.join('0x%02x,' % b for b in der[i:i + 16]))
    print('};\n')
print('static const struct { const unsigned char *Data; unsigned int Size; } Roots[] =\n{')
for number in range(len(sys.argv) - 1):
    print('    { Root%d, sizeof(Root%d) },' % (number, number))
print('};')
