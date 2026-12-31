"""vm.py NAME shot FILE | type TEXT | key K... | mon CMD | wait SECS   (several can follow each other with ,)"""
import socket,sys,time
from PIL import Image
D='/home/user/w3d/vm/'+sys.argv[1]; K={'~':'shift-grave_accent',' ':'spc','\\':'backslash','.':'dot',':':'shift-semicolon','-':'minus','/':'slash','&':'shift-7','%':'shift-5','>':'shift-dot','|':'shift-backslash','=':'equal','"':'shift-apostrophe',',':'comma','_':'shift-minus','(':'shift-9',')':'shift-0','+':'shift-equal',';':'semicolon','*':'shift-8'}
def mon(cs,gap=.06):
    s=socket.socket(socket.AF_UNIX);s.connect(D+'/mon.sock');s.settimeout(120);out=''
    def rd():
        b=b''
        while not b.rstrip().endswith(b"(qemu)"):
            x=s.recv(65536)
            if not x:sys.exit()
            b+=x
        return b.decode(errors='replace')
    rd()
    for c in cs:s.send(c.encode()+b'\n');out+=rd();time.sleep(gap)
    s.close();return out
def text(t):mon(['sendkey '+(K.get(c) or ('shift-'+c.lower() if c.isupper() else c))+' 30' for c in t]+['sendkey ret'])
def shot(f):mon([f'screendump {D}/x.ppm'],.3);Image.open(D+'/x.ppm').convert('RGB').save(f)
if __name__=='__main__':
    a=sys.argv[2:];cmds=[];cur=[]
    for x in a:
        if x==',':cmds.append(cur);cur=[]
        else:cur.append(x)
    for c in cmds+[cur]:
        if c[0]=='shot':shot(c[1])
        elif c[0]=='type':text(' '.join(c[1:]))
        elif c[0]=='key':mon(['sendkey '+k for k in c[1:]])
        elif c[0]=='mon':print(mon([' '.join(c[1:])]))
        elif c[0]=='wait':time.sleep(float(c[1]))
