# build.sh OUTPUT-FOLDER COMPILER FLAGS SOURCE : one test program, with the parts of libsmb2 that we use
set -e
here=$(cd "$(dirname "$0")" && pwd); W=$1; S=$here/../../../../sdk/lib/3rdparty/libsmb2; mkdir -p $W
for h in ARPA_INET FCNTL INTTYPES NETDB NETINET_IN NETINET_TCP POLL STDINT STDIO STDLIB STRINGS STRING SYS_IOCTL SYS_SOCKET SYS_STAT SYS_TIME SYS_TYPES SYS_UIO TIME UNISTD; do echo "#define HAVE_${h}_H 1"; done > $W/config.h
L=$S/lib
$2 $3 -g -fno-sanitize=alignment -DHAVE_CONFIG_H -D_U_= -D_GNU_SOURCE -D_DEFAULT_SOURCE -I$W -I$S/include -I$S/include/smb2 -I$L -I$here/.. -o $W/$(basename $4 .c) $4 $here/../server.c $here/../secrets.c $L/aes-fast.c $L/aes128ccm.c $L/sha224-256.c $L/sha384-512.c $L/md4c.c $L/md5.c $L/hmac-md5.c
