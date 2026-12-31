# puts the Midnight Rune stars, aurora and paw constellation behind the furry hills
import re,sys,numpy as np
src,out,W,H=sys.argv[1],sys.argv[2],int(sys.argv[3]),int(sys.argv[4])
t=open(__file__.replace('nightsky.py','night.py')).read()
t=t.replace("W,H=1600,1200",f"W,H={W},{H}").split("# ridges with pines")[0]
t=t.replace("hor=int(H*.70)","hor=int(H*.46)").replace("CX,CY,R=W*.885,H*.27,150","CX,CY,R=W*.60,H*.16,W*.082")
k=W/1600; t=t.replace("gf(F,30)",f"gf(F,{30*k})").replace("range(1500)",f"range({int(1500*W*H/1.92e6*.8)})")
exec(t)
img=1-np.exp(-img*1.45); img=np.clip(img*1.12,0,1)
f=np.asarray(Image.open(src).convert('RGBA').resize((W,H),Image.LANCZOS))/255.; a=f[...,3:]
c=f[...,:3]; m=c.mean(-1,keepdims=True); c=np.clip(m+(c-m)*1.25,0,1)
# night falls: darker toward the viewer and the corners
v=np.linspace(0,1,H)[:,None,None]; u=np.linspace(-1,1,W)[None,:,None]
c=np.clip(c**1.12*(.9-.3*np.clip((v-.45)/.55,0,1)**1.3)*(1-.16*u**2),0,1)
o=c*a+img*(1-a); o+=rng.normal(0,.003,o.shape)
Image.fromarray((np.clip(o,0,1)*255).astype('uint8')).save(out)
