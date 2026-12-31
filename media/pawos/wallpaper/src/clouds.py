import numpy as np,sys
from scipy.ndimage import map_coordinates as mc, zoom
from multiprocessing import Pool
from PIL import Image
W,H=1600,900; HOR=.50   # horizon as a fraction of height
g=np.random.default_rng(5); n=128; T=np.zeros((n,)*3)
for o,a in [(4,1),(8,.55),(16,.3),(32,.16),(64,.08)]:
    r=g.random((o,)*3); c=np.arange(n)*o/n; q=np.stack(np.meshgrid(c,c,c,indexing='ij')); T+=a*mc(r,q,order=1 if o>32 else 3,mode='grid-wrap')
T=((T-T.mean())/T.std()).astype(np.float32)
L=np.array([-.55,-.25,.62]); L/=np.linalg.norm(L)      # x right, y into picture, z up: sun high, left, behind us
def smp(x,y,z,s): k=n/s; return mc(T,[(x*k)%n,(y*k)%n,(z*k)%n],order=1,mode='grid-wrap')
def dens(x,y,z):
    h=(z-1.15)/1.25; prof=np.clip(h*7,0,1)*np.clip((1-h)*1.5,0,1)
    big=smp(x+1.3,y+4.1,z*.25,9.); d=big*.75+.45*smp(x,y,z,3.1)+.16*smp(x+z,y,z,.9)-1.02-.75*h
    return np.clip(d*prof*1.7,0,1.6)
def band(js):
    j=np.arange(*js); px=(np.arange(W)+.5)/W*2-1; pz=(HOR*H-j-.5)/(W/2); X,Z=np.meshgrid(px,pz); Y=np.full_like(X,1.25)
    l=np.sqrt(X*X+Y*Y+Z*Z); X/=l;Y/=l;Z/=l; ok=Z>.03; out=np.zeros(X.shape+(2,))
    x,y,z=X[ok],Y[ok],Z[ok]; t0=1.15/z; t1=np.minimum(2.4/z,26); N=64; dt=np.clip(t1-t0,0,None)/N; Tr=np.ones_like(x); C=np.zeros_like(x); r=np.random.default_rng(js[0]).random(x.shape)
    for i in range(N):
        t=t0+(i+r)*dt; a,b,c=x*t,y*t,z*t; d=dens(a,b,c); m=(d>.01)&(Tr>.02)
        if not m.any(): continue
        s=0
        for k,q in enumerate((.07,.18,.38,.7)): s=s+dens(a[m]+L[0]*q,b[m]+L[1]*q,c[m]+L[2]*q)*(.09,.15,.25,.4)[k]
        lit=.55*np.exp(-s*2.6)+.45*np.exp(-s*.45); e=1-np.exp(-d[m]*dt[m]*7.5); C[m]+=Tr[m]*e*lit*(1-.35*np.exp(-d[m]*5)); Tr[m]*=1-e
    far=np.exp(-np.clip(t0-9,0,None)/9); out[ok]=np.stack([C*far,(1-Tr)*far],-1); return out
if __name__=='__main__':
    b=list(range(0,H,40))+[H]
    with Pool(4) as p: R=np.concatenate(p.map(band,list(zip(b[:-1],b[1:])),chunksize=1))
    np.save('clouds.npy',R.astype(np.float32))
