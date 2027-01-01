#!/bin/bash
# st.sh SECS : start Steam in VM e from an open command prompt, wait, show its log on screen and save the picture
cd /home/user/w3d; python3 vm.py e type cls , type 'del "c:\program files (x86)\steam\logs\bootstrap_log.txt"' , type 'start "" "c:\program files (x86)\steam\steam.exe"' , wait $1 , shot /tmp/s.png
