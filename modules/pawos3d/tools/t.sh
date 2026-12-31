#!/bin/bash
# t.sh NAME ISO SECS cmd... : again.sh plus the interesting log lines and a cropped picture /tmp/NAME.png
cd /home/user/w3d; n=$1;i=$2;s=$3;shift 3; ./again.sh $n $i $s /tmp/$n-full.png "$@"; sed 's/^\[[^]]*\] //' vm/$n/serial.log | grep -a -v 'USBPORT\|Vulkan Loader\|cfgmgr\|WddmBridge\|DxgkCloseAdapter' | tail -${T:-25} | cut -c1-160
python3 -c "
from PIL import Image
Image.open('/tmp/$n-full.png').crop((0,0,1100,800)).save('/tmp/$n.png')"
