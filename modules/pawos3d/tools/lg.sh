#!/bin/bash
# lg.sh VM FROM [LINES] : the interesting lines of a VM's debug log from second FROM on
cd /home/user/w3d; awk -F'[][]' -v f=$2 '$2+0>f' vm/$1/serial-c.log | grep -av "USBPORT\|HALDMA\|SetThreadDpi\|entrypoint.c\|wow64.c\|DXGKRNL\|Wddm\|imm32\|lpszStructType\|VerifyVersionInfo\|virtual.c:5183\|LOAD_CONFIG\|execute flags\|hr 0x80004005\|ignoring selected alg" | cut -c1-230 | uniq -c | tail -${3:-60}
