import numpy as np,sys
from PIL import Image
from scipy.ndimage import gaussian_filter as gf
kind,src,out=sys.argv[1:]; im=np.asarray(Image.open(src).convert('RGBA'))/255.; H,W=im.shape[:2]; rng=np.random.default_rng(6)
h=lambda s:np.array([int(s[i:i+2],16)/255 for i in (1,3,5)]); y,x=np.mgrid[0:H,0:W]/H
st={'fur':[(0,'#3f8fb0'),(.12,'#74b4c0'),(.24,'#c9d6b8'),(.34,'#ffdf9c'),(.45,'#ffc271')],'snow':[(0,'#1d62b8'),(.14,'#3f8ad6'),(.28,'#8cc0ee'),(.40,'#dcefff')]}[kind]
sky=np.stack([np.interp(y,[a for a,_ in st],[h(c)[i] for _,c in st]) for i in range(3)],-1)
def fbm(sx,sy,seed):
    g=np.random.default_rng(seed); o=np.zeros((H,W)); 
    for k in range(6): q=gf(g.normal(0,1,(H,W)),(sy*H/2**k,sx*H/2**k),mode='wrap'); o+=q/q.std()/1.65**k
    return o/o.std()
c=fbm(.16,.022,3 if kind=='fur' else 9); band=np.exp(-((y-(.17 if kind=='fur' else .15))/.10)**2); a=np.clip((c-.35)*.55,0,1)*band
lit=np.clip(c-np.roll(c,int(H*.012),0),-1,1); cc=(h('#fff1d2') if kind=='fur' else h('#ffffff'))*(1+.0*lit[...,None])-np.clip(-lit,0,1)[...,None]*.22
sky=sky*(1-a[...,None]*.85)+cc*a[...,None]*.85
if kind=='fur': r=np.hypot(x-.47,y-.33); sky+=(np.exp(-(r/.10)**2)*.35+np.exp(-(r/.33)**2)*.18)[...,None]*h('#ffe6a8')
al=im[...,3:]; rgb=im[...,:3]
o=rgb*al+np.clip(sky,0,1)*(1-al)
if kind=='fur':
    r=np.hypot(x-.47,y-.33); g=np.exp(-(r/.22)**2)[...,None]*.22; o=1-(1-o)*(1-g*h('#ffd58a'))
m=o.mean(-1,keepdims=True); o=m+(o-m)*(1.28 if kind=='fur' else 1.12)
o+=rng.normal(0,.003,o.shape); Image.fromarray((np.clip(o,0,1)*255).astype('uint8')).save(out)
