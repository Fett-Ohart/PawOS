"""desk.py NAME : wait until a freshly started PawOS VM shows its Start button and save that moment as 'desk'"""
import sys,time
from PIL import Image
import vm
t=time.time()
while time.time()-t<240:
    vm.shot('/tmp/desk.png'); i=Image.open('/tmp/desk.png'); r,g,b=i.getpixel((82,i.size[1]-12))
    if r>140 and g<90: time.sleep(9); print('desktop after %.0f s'%(time.time()-t),vm.mon(['savevm desk']).count('rror') or ''); break
    time.sleep(3)
