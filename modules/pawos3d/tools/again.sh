#!/bin/bash
# again.sh NAME ISO SECS PNG cmd... : back to the saved desktop with a fresh tools CD, run a command, take a picture
n=$1; i=$2; s=$3; o=$4; shift 4; CPU=${CPU:-Nehalem} ./boot.sh $n $i -loadvm desk; sleep 1
python3 vm.py $n mon eject -f ide1-cd1 , wait 1 , mon change ide1-cd1 /home/user/w3d/tools.iso , wait 2 , key meta_l-r , wait 3 , type "cmd /k d:\\${GO:-go} $*" , wait $s , shot $o >/dev/null
