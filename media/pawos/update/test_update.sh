#!/bin/sh
# test_update.sh OLD.iso NEW.iso VERSION KEY.pem OUT.iso
# For virtual test PCs: makes OUT.iso, a CD that takes a PC with the disc OLD.iso to the disc NEW.iso. README.md, "Test PCs".
set -e
here=$(cd "$(dirname "$0")" && pwd); tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
[ $# = 5 ] || { sed -n 2,3p "$0"; exit 1; }
python3 "$here/make_update.py" tree "$1" "$tmp/old"
python3 "$here/make_update.py" tree "$2" "$tmp/new"
echo "A test build, version $3." > "$tmp/news.txt"
python3 "$here/make_update.py" make --old "$tmp/old" --new "$tmp/new" --version "$3" --parts "$here/parts.txt" --news "$tmp/news.txt" \
    --out "$tmp/cd/update" --level 3 --key "$4"
# what to start on the test PC
printf '@echo off\r\nstart /wait pawupdate /from %%~dp0update\r\nif "%%errorlevel%%"=="0" (shutdown -r -t 0) else echo Not done, code %%errorlevel%%. %%SystemRoot%%\\pawupdate.log says more.\r\n' > "$tmp/cd/go.cmd"
rm -f "$5"; genisoimage -quiet -J -joliet-long -r -V UPDATE -o "$5" "$tmp/cd"
echo "$5 is ready: put it into the test PC and start go.cmd on it"
