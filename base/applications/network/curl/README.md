# curl

Install instructions on web pages often start with `curl -fsSL ADDRESS -o FILE`, and Windows 10 and later have that
command. This is PawOS's own small one on top of WinINet: http and https, `-o -O -L -f -s -S -i -I -A -H`, and curl's exit
codes. It checks certificates and has no switch to turn that off. Switches it doesn't know are refused, not ignored.

It isn't the real curl and has none of its code. Who installs the real one (https://curl.se) and puts it in front of
`system32` in PATH gets that.
