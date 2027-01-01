import numpy as np; from PIL import Image; from scipy.ndimage import map_coordinates as mc, gaussian_filter as gf
r=np.random.default_rng(3); W,H=1500,1200; Y,X=np.mgrid[0:H,0:W].astype(float)
def n(sx,sy): g=r.random((int(H/sy)+4,int(W/sx)+4)); return mc(g,[Y/sy+1,X/sx+1],order=3)
w=n(700,60)*2.2+n(260,22)*.8; g=np.sin(w*16)*.5+.5; t=.45*g+.3*n(320,5)+.25*n(120,2.2); c0,c1=np.array([48,25,13]),np.array([150,90,48]); im=c0+(c1-c0)*np.clip(t,0,1)[...,None]
Image.fromarray(im.clip(0,255).astype('uint8')).save('wood.jpg',quality=92)
