# Writes the USB descriptions of three real headset dongles for dev-headset.c, from their lsusb listings (two are in OpenRazer issues 1753 and 2704)
import sys
def w(x): return [x&255,x>>8]
def r(*a): return [b for x in a for b in (x&255,x>>8&255,x>>16&255)]
def dev(usb,vid,pid,serial): return [18,1]+w(usb)+[0,0,0,64]+w(vid)+w(pid)+w(0x100)+[1,2,serial,1]
def ifc(n,alt,eps,c,s,i=0): return [9,4,n,alt,eps,c,s,0,i]
def it(id,t,ch,cfg,assoc=0): return [12,0x24,2,id]+w(t)+[assoc,ch]+w(cfg)+[0,0]
def ot(id,t,src): return [9,0x24,3,id]+w(t)+[0,src,0]
def fu(id,src,*c): return [7+len(c),0x24,6,id,src,1]+list(c)+[0]
def hdr(units,*n): return [8+len(n),0x24,1]+w(0x100)+w(8+len(n)+len(units))+[len(n)]+list(n)+units
def stream(n,alt,link,delay,ch,ep,attr,mp,*rates):
    return ifc(n,alt,1,1,2)+[7,0x24,1,link,delay,1,0]+[8+3*len(rates),0x24,2,1,ch,2,16,len(rates)]+r(*rates)+[9,5,ep,attr]+w(mp)+[1,0,0]+[7,0x25,1,1,0,0,0]
def hid(n,i,ver,ln,ep,mp,iv): return ifc(n,0,1,3,0,i)+[9,0x21]+w(ver)+[0,1,0x22]+w(ln)+[7,5,ep,3]+w(mp)+[iv]
def conf(body,n): return [9,2]+w(9+len(body))+[n,1,0,0x80,50]+body
a=hdr(it(6,0x201,1,0)+fu(3,6,2,0)+ot(7,0x101,3)+it(1,0x101,2,3)+fu(2,1,1,0,0)+ot(5,0x301,2),1,2)
b1=ifc(0,0,0,1,1,1)+a+ifc(1,0,0,1,2)+stream(1,1,7,0,1,0x81,13,144,16000,48000)+ifc(2,0,0,1,2)+stream(2,1,1,0,1,2,13,144,16000,48000)+stream(2,2,1,0,2,2,13,288,8000,22050,44100,48000)+hid(3,2,0x111,28,0x83,32,1)
c=hdr(it(1,0x101,2,3)+fu(2,1,3,0,0)+ot(3,0x301,2)+it(5,0x201,1,0,11)+fu(6,5,3,0)+[7,0x24,5,4,1,6,0]+ot(7,0x101,4),1,2)
b2=ifc(0,0,0,1,1)+c+ifc(1,0,0,1,2)+stream(1,1,1,1,2,1,9,384,48000)+ifc(2,0,0,1,2)+stream(2,1,7,1,1,0x81,9,96,48000)+hid(3,6,0x110,28,0x84,64,4)
# Razer Barracuda X 2.4, 1532:0550, from its lsusb listing
def s3(n,link,ch,ep,mp,at): return ifc(n,0,0,1,2)+ifc(n,1,1,1,2)+[7,0x24,1,link,1,1,0]+[11,0x24,2,1,ch,2,16,1]+r(48000)+[9,5,ep,1]+w(mp)+[1,0,0]+[7,0x25,1,at,0,0,0]
x=ifc(0,0,0,1,1)+hdr(it(1,0x201,1,0)+fu(2,1,3)+ot(3,0x101,2)+it(4,0x101,2,3)+fu(5,4,3,0,0)+ot(6,0x301,5),1,2)+s3(1,3,1,0x87,104,0)+s3(2,4,2,6,208,1)+ifc(3,0,2,3,0)+[9,0x21]+w(0x110)+[0,1,0x22]+w(103)+[7,5,0x83,3,64,0,1]+[7,5,2,3,64,0,1]
xd=[18,1]+w(0x110)+[0,0,0,64]+w(0x1532)+w(0x550)+w(1)+[0,2,3,1]
rep=bytes.fromhex('''05 0c 09 01 a1 01 85 01 15 00 25 01 09 cd 09 b5
09 b6 09 b7 75 01 95 04 81 02 15 00 25 01 09 b0
09 b1 09 b3 09 b4 75 01 95 04 81 22 15 00 25 01
09 e9 09 ea 09 e2 75 01 95 03 81 22 75 05 95 01
81 01 c0 06 00 ff 09 01 a1 01 85 02 15 00 26 ff
00 09 02 75 08 95 3f 81 02 15 00 26 ff 00 09 03
75 08 95 3f 91 02 c0'''); open('barracudax-hid.bin','wb').write(rep); print('report',len(rep))
for n,d in (('barracudax',xd+conf(x,4)),('barracuda2021',dev(0x110,0x1532,0x536,0)+conf(b1,4)),('barracuda2022',dev(0x200,0x1532,0x574,3)+conf(b2,4))):
    open(f'{n}.bin','wb').write(bytes(d)); print(n,'config',hex(len(d)-18))
