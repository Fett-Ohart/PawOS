import numpy as np, sys
from PIL import Image, ImageDraw, ImageFilter
# The wide version of the lake: 2560x1440, saved as the 1920x1080 .bmp that PawOS starts with
from scipy.ndimage import gaussian_filter as gf, zoom
W,H=2560,1440; rng=np.random.default_rng(11); hor=int(H*.70)
h=lambda s:np.array([int(s[i:i+2],16)/255 for i in (1,3,5)])
y,x=np.mgrid[0:H,0:W].astype(float); u=x/W; v=y/hor
st=[(0,'#0d0a22'),(.45,'#21153f'),(.8,'#4a2a63'),(1.0,'#8a4478')]
sky=np.stack([np.interp(v,[a for a,_ in st],[h(c)[i] for _,c in st]) for i in range(3)],-1)
def n1(freq,seed,xx):
    g=np.random.default_rng(seed).random(400); k=(xx+1)*freq; i=k.astype(int); f=k-i; f=f*f*(3-2*f); return g[i%400]*(1-f)+g[(i+1)%400]*f
for sd,cy,amp,col,s in [(1,.74,.07,'#27e0c0',.62),(2,.60,.09,'#1fb7c9',.30),(3,.84,.05,'#ff4f9a',.30)]:
    c=cy+amp*(n1(3.2,sd,u)-.5)*2+.03*np.sin(u*17+sd); dv=c-v
    ray=.45+.55*n1(90,sd+9,u+.02*np.sin(v*5))*n1(17,sd+20,u)**.6; I=np.where(dv>0,np.exp(-dv/.30),np.exp(-(dv/.05)**2))*ray*(.35+.65*n1(5,sd+40,u))
    sky+=gf(I,(4,1.2))[...,None]*h(col)*s*1.6
stars=np.zeros((H,W,3)); 
for _ in range(2600):
    a,b=rng.integers(0,W),int(rng.integers(0,hor)); stars[b,a]+=rng.random()**4*1.0+.08
sky+=stars*np.clip(1.15-v,0,1)[...,None]
sky+=gf(stars,(1.2,1.2,0))*2.2
# paw constellation
def ell(cx,cy,rx,ry,r,n,ph=0):
    a=np.linspace(0,2*np.pi,n,endpoint=False)+ph; X=rx*np.cos(a);Y=ry*np.sin(a); return [(cx+X[i]*np.cos(r)-Y[i]*np.sin(r),cy+X[i]*np.sin(r)+Y[i]*np.cos(r)) for i in range(n)]
P=[ell(-.68,.20,.19,.28,.38,5,.4),ell(-.25,.62,.2,.3,.12,5,1.1),ell(.25,.62,.2,.3,-.12,5,.2),ell(.68,.20,.19,.28,-.38,5,.9),[(0,.12),(.26,-.05),(.50,-.36),(.42,-.64),(.17,-.62),(0,-.55),(-.17,-.62),(-.42,-.64),(-.50,-.36),(-.26,-.05)]]
S=2; L=Image.new('L',(W*S,H*S)); D=ImageDraw.Draw(L); dots=np.zeros((H,W)); 
CX,CY,R=W*.80,H*.225,175; rot=-.16
for p in P:
    q=[(CX+R*(a*np.cos(rot)-b*np.sin(rot)),CY-R*(a*np.sin(rot)+b*np.cos(rot))) for a,b in p]
    D.line([(a*S,b*S) for a,b in q+q[:1]],fill=105,width=3)
    for a,b in q: dots[int(b),int(a)]=rng.uniform(.6,1.2)
ln=np.asarray(L.resize((W,H),Image.LANCZOS))/255.
F=Image.new('L',(W,H)); Q=ImageDraw.Draw(F)
for p in P: Q.polygon([(CX+R*(a*np.cos(rot)-b*np.sin(rot)),CY-R*(a*np.sin(rot)+b*np.cos(rot))) for a,b in p],fill=255)
F=np.asarray(F)/255.; sky=sky*(1-.35*gf(F,45)[...,None]); sky+=gf(F,5)[...,None]*h('#35e8d0')*.30
sky+=ln[...,None]*h('#7df5e2')*.75+gf(ln,6)[...,None]*h('#2fe6cc')*.6
g=gf(dots,1.6)*22+gf(dots,5)*70+gf(dots,14)*110; sky+=np.clip(g,0,1.4)[...,None]*h('#d9fff6')
spk=(gf(dots,(.7,9))+gf(dots,(9,.7)))*16; sky+=spk[...,None]*h('#d9fff6')
img=sky.copy()
# ridges with pines
def layer(img,baseY,amp,seed,col,treeh,dens,haze):
    top=baseY-amp*(n1(4,seed,u[0])*.7+n1(11,seed+1,u[0])*.3); m=(y>=top)
    g=np.random.default_rng(seed)
    t=top.copy()
    for _ in range(int(W/treeh*dens)):
        c=g.uniform(0,W); th=treeh*g.uniform(.5,1.25); w=th*.2; xs=np.arange(max(0,int(c-w)),min(W,int(c+w)+1)); d=np.abs(xs-c)/w
        # sawtooth silhouette
        k=1-d; hh=th*np.clip(k+.055*np.sin(k*38+g.uniform(0,6)),0,1); t[xs]=np.minimum(t[xs],top[int(min(c,W-1))]+4-hh)
    a=np.clip(y-t+.5,0,1)[...,None]; c=h(col)*(1-.25*np.clip((y-top)/200,0,1)[...,None]); return img*(1-a)+c*a
img=layer(img,hor+2,190,3,'#5a3370',19,3,.0); img=layer(img,hor+3,120,7,'#3a2358',42,2.4,0); img=layer(img,hor+4,60,12,'#221640',88,1.7,0)
# lake reflection
n=H-hor; src=np.clip(hor-1-(np.arange(n)*1.12).astype(int),0,hor-1); ref=img[src]
yy,xx=np.mgrid[0:n,0:W]; dep=yy/n
off=((np.sin(yy**.8*1.9+xx*.012)+np.sin(yy**.9*.9-xx*.02))*(1+7*dep)).astype(int); ref=np.stack([gf(ref[...,i],(1.5,2.5)) for i in range(3)],-1); ref=ref[yy,np.clip(xx+off,0,W-1)]
lake=ref*.78*(1-.35*dep[...,None])+h('#120b26')*.12
img[hor:]=lake; img[hor-1:hor+2]=img[hor-1:hor+2]*.6+h('#8ce9df')*.12
# foreground bank + reeds
img=layer(img,H+26,95*1.0,31,'#0c0819',120,1.0,0) if False else img
img=1-np.exp(-img*1.45); img=np.clip(img*1.18,0,1); img+=rng.normal(0,.004,img.shape)
Image.fromarray((np.clip(img,0,1)*255).astype('uint8')).resize((1920,1080),Image.LANCZOS).save(sys.argv[1])
