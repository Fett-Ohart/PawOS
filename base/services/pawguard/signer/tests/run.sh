#!/bin/bash
# Tests sign.c on Linux: run.sh [signed programs...]
# Needs gcc, openssl, osslsigncode, python3. Makes an authority of its own with false makers, and looks that none counts.
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../../../.." && pwd)
work=${WORK:-$(mktemp -d)}; mkdir -p "$work/obj"; cd "$work" || exit 1
flags="-g -O1 -fsanitize=address,undefined -I$root/sdk/include/reactos/libs"

if [ ! -e obj/x509.o ]; then
    for f in "$root"/dll/3rdparty/mbedtls/*.c; do
        case $f in *strsafe*|*entropy_poll*|*net_sockets*|*timing*) continue ;; esac
        gcc $flags -w -c "$f" -o "obj/$(basename "$f" .c).o" || exit 1
    done
fi
gcc $flags -Wall -Wextra -c "$here/../sign.c" -o sign.o && gcc $flags "$here/check.c" sign.o obj/*.o -o check || exit 1

fake=$(mktemp -d "$work/fakeXXXXXX"); cd "$fake" && mkdir inc || exit 1
cat > c.cnf <<'C'
[req]
distinguished_name = n
[n]
[root]
basicConstraints = critical,CA:TRUE
keyUsage = keyCertSign,cRLSign
[code]
extendedKeyUsage = codeSigning
[web]
extendedKeyUsage = serverAuth
[stamp]
extendedKeyUsage = critical,timeStamping
[plain]
keyUsage = digitalSignature
[ca]
default_ca = d
[d]
database = index
unique_subject = no
serial = serial
new_certs_dir = .
default_md = sha256
policy = p
[p]
countryName = optional
organizationName = optional
commonName = optional
C
: > index; echo 77 > serial
openssl req -newkey rsa:2048 -nodes -keyout ca.key -out ca.csr -subj "/C=US/O=Fake/CN=Fake" -config c.cnf 2>/dev/null
openssl ca -batch -notext -config c.cnf -selfsign -keyfile ca.key -in ca.csr -out ca.pem -startdate 20100101000000Z \
    -enddate 20490101000000Z -extfile c.cnf -extensions root 2>/dev/null
make() # name, purpose, subject, from, to
{
    openssl req -newkey rsa:2048 -nodes -keyout $1.key -out $1.csr -subj "$3" -config c.cnf 2>/dev/null
    openssl ca -batch -notext -config c.cnf -cert ca.pem -keyfile ca.key -in $1.csr -out $1.pem -startdate ${4}0101000000Z \
        -enddate ${5}0101000000Z -extfile c.cnf -extensions $2 2>/dev/null || echo "no $1"
}
valve="/C=US/O=Valve Corp./CN=Valve Corp."
make good code "$valve" 2024 2049;  make website web "$valve" 2024 2049;  make nopurpose plain "$valve" 2024 2049
make almost code "/C=US/O=Valve Corp/CN=Valve Corp." 2024 2049;  make country code "/C=RU/O=Valve Corp./CN=Valve" 2024 2049
make twonames code "/C=US/O=Evil/O=Valve Corp./CN=Valve" 2024 2049;  make expired code "$valve" 2018 2021
make clock stamp "/C=US/O=Fake/CN=Clock" 2017 2049;  
openssl req -x509 -newkey rsa:2048 -nodes -keyout badclock.key -out badclock.pem -days 3650 -subj "/C=US/O=Stranger/CN=Clock" \
    -config c.cnf -extensions stamp 2>/dev/null
make stamped code "$valve" 2024 2025;  make wrongclock code "$valve" 2024 2025
program=${PROGRAM:-$1}
[ -f "$program" ] || { echo "Needs a program to sign: PROGRAM=some.exe run.sh"; exit 1; }
for n in good website nopurpose almost country twonames expired; do
    osslsigncode sign -certs $n.pem -ac ca.pem -key $n.key -h sha256 -in "$program" -out $n.exe > /dev/null 2>&1 || echo "not signed: $n"
done
# 2024-06-01, when it was valid
for n in stamped:clock wrongclock:badclock; do
    osslsigncode sign -certs ${n%:*}.pem -ac ca.pem -key ${n%:*}.key -h sha256 -TSA-certs ${n#*:}.pem -TSA-key ${n#*:}.key -TSA-time 1717200000 \
        -in "$program" -out ${n%:*}.exe > /dev/null 2>&1 || echo "not signed: $n"
done
for f in *.exe; do python3 "$here/ask.py" $f "${f%.exe}.ask"; done

echo "== False makers, against the real roots: nobody, everywhere"
../check 0 *.ask
python3 "$here/../makeroots.py" ca.pem > inc/roots.h; cp "$here/../sign.c" "$here/../sign.h" inc/
gcc $flags -Iinc inc/sign.c "$here/check.c" ../obj/*.o -o believe || exit 1
echo "== The same, if the false authority were built in: only good and stamped are Valve"
./believe 0 *.ask
echo "== The same in 2020: only expired"
./believe 1590000000 *.ask

cd ..; rm -f *.ask; n=0
for f in "$@"; do n=$((n+1)); python3 "$here/ask.py" "$f" "$(printf %03d $n)-$(basename "$f").ask"; done
if ls *.ask > /dev/null 2>&1; then
    echo "== Real programs"
    ./check 0 *.ask
    echo "== Broken ones must not crash it"
    ./check -f ${ROUNDS:-300} $(ls *.ask | head -3) | grep -v "^$"
fi
