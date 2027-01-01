import sys,numpy as np; sys.path.insert(0,'.')
from PIL import Image,ImageDraw,ImageFilter
from scipy.ndimage import gaussian_filter as gf, zoom, map_coordinates as mc
W,H=2560,1440; Y,X=np.mgrid[0:H,0:W].astype(np.float32); u=X/W; v=Y/H; rng=np.random.default_rng(4)
hx=lambda h:np.array([int(h[i:i+2],16) for i in(1,3,5)])/255.
def ramp(t,st): return np.stack([np.interp(t,[a for a,_ in st],[hx(c)[i] for _,c in st]) for i in range(3)],-1)
def fbm(sx,sy,oct=5,seed=0,w=W,h=H):
    r=np.random.default_rng(seed); o=np.zeros((h,w),np.float32); a=1
    for k in range(oct):
        nx,ny=int(sx*2**k)+3,int(sy*2**k)+3; g=r.random((ny,nx)).astype(np.float32)
        o+=a*mc(g,[np.mgrid[0:h,0:w][0]*(ny-3)/h+1,np.mgrid[0:h,0:w][1]*(nx-3)/w+1],order=3); a*=.5
    return (o-o.mean())/o.std()
ss=lambda a,b,x:(lambda t:t*t*(3-2*t))(np.clip((x-a)/(b-a),0,1))
def over(im,c,a): return im*(1-a[...,None])+np.asarray(c)*a[...,None]
def save(n,im): 
    im=im+np.random.default_rng(1).normal(0,.004,im.shape[:2]+(1,)); Image.fromarray((im.clip(0,1)*255).astype('uint8')).save(f'w_{n}.jpg',quality=94)
def mask(draw,s=1):
    im=Image.new('L',(W,H)); draw(ImageDraw.Draw(im)); return np.asarray(im,np.float32)/255
def ridge(y0,amp,sx,seed): 
    l=fbm(sx,1,6,seed,W,4)[1]; return y0+amp*l
def paw(cx,cy,s):
    # signed field without Blender
    TOES=[(-.66,.20,.20,.29,.38),(-.25,.60,.215,.31,.12),(.25,.60,.215,.31,-.12),(.66,.20,.20,.29,-.38)]; PAD=[(0,-.20,.36,.34,0),(-.27,-.42,.27,.25,.3),(.27,-.42,.27,.25,-.3),(0,-.40,.36,.24,0)]
    x=(X-cx)/s; y=(cy-Y)/s
    def e(a):
        px,py,rx,ry,r=a; c,q=np.cos(-r),np.sin(-r); dx,dy=x-px,y-py; return (np.sqrt(((c*dx-q*dy)/rx)**2+((q*dx+c*dy)/ry)**2)-1)*min(rx,ry)
    return np.min([e(a) for a in TOES+PAD],0)
def sunny():
    c=np.load('clouds.npy'); up=lambda a:np.asarray(Image.fromarray(a).resize((W,H),Image.BICUBIC)); C,A=up(c[...,0]),up(c[...,1])
    im=ramp(np.clip(v/.5,0,1),[(0,'#1f66da'),(.4,'#4a9cf2'),(.78,'#93cffb'),(1,'#dcf1fd')])
    fade=ss(.0,.35,u)*.9; A=A*(1-.35*(u>2)); lit=np.clip(C/np.maximum(A,1e-3),0,1.1)[...,None]; im=im*(1-A[...,None])+(np.array([.62,.72,.88])*(1-lit)+np.array([1.05,1.04,1.0])*lit).clip(0,1.02)*A[...,None]
    n=fbm(22,13,6,3); n2=fbm(50,28,4,8); d=paw(2285,270,170)+n*.035+n2*.016; a=ss(.05,-.10,d)*.95; sh=gf(a,30); sh=np.roll(sh,(-34,-26),(0,1)); lt=np.clip(1.05-(sh-.35)*.42+n*.03,.72,1.05)[...,None]
    im=im*(1-a[...,None])+(np.array([.70,.80,.95])*(1-lt)*2.2+np.array([1,1,.99])*lt).clip(0,1)*a[...,None]
    f=np.asarray(Image.open('sunny.png').convert('RGBA').resize((W,H),Image.LANCZOS))/255.; im=im*(1-f[...,3:])+f[...,:3]*f[...,3:]
    g=np.exp(-((u-.98)**2/.10+(v-.0)**2/.16))[...,None]; im=1-(1-im.clip(0,1))*(1-g*np.array([1,.93,.7])*.32); save('sunny',im**.97)
def cassette():
    HZ=.60; im=ramp(np.clip(v/HZ,0,1),[(0,'#3b1f4e'),(.3,'#83305a'),(.58,'#d9553f'),(.82,'#f69a42'),(1,'#ffd27a')])
    cx,cy,R=.665*W,.47*H,300; d=np.hypot(X-cx,Y-cy); im+= (np.exp(-np.clip(d-R,0,None)/260)*.35)[...,None]*np.array([1,.6,.25])
    sun=ramp((Y-cy+R)/(2*R),[(0,'#fff0b8'),(.5,'#ffc45c'),(1,'#f4663f')]); m=ss(R+1.2,R-1.2,d)
    t=(Y-cy)/R
    for k in range(7): c=.08+k*.135; h=.010+.0105*k; m=m*(1-ss(h+.004,h-.004,np.abs(t-c)))
    im=over(im,sun,m)
    # thin clouds
    n=fbm(3.2,34,5,2); im=over(im,ramp(v/HZ,[(0,'#7c3a6b'),(.6,'#ff9d6b'),(1,'#ffe4a8')]),ss(1.0,2.2,n)*.55*ss(.02,.2,v))
    # flat topped mesas
    def mesa(xs,base,cols,hz,seed):
        nonlocal im; top=np.full(W,base,np.float32); xx=np.arange(W); jag=fbm(60,1,4,seed,W,4)[1]
        for a,b,h,sl in xs:
            q=np.clip(np.minimum(xx-a,b-xx)/sl,0,1); q=np.where(q<.45,q*.9,np.clip(.405+(q-.45)*4,0,1)); top=np.minimum(top,base-h*q)
        top=top+jag*3; A=ss(-1,1,Y-top[None]); st=np.sin((Y-top)*.13+fbm(6,3,3,seed+1)*1.1)*.5+.5; co=ramp((Y-top[None])/260,cols); co=co*(1-.10*st[...,None]); rim=np.exp(-np.clip(Y-top[None],0,None)/5)*.35; co=co+rim[...,None]*np.array([1,.55,.3]); im=over(im,co,A)
    mesa([(80,620,150,130),(820,1010,120,60),(2140,2700,190,140)],HZ*H+8,[(0,'#b14a56'),(1,'#d8695a')],0,5)
    mesa([(-200,360,250,150),(1130,1330,96,60),(2300,2800,300,170)],HZ*H+34,[(0,'#7c2f52'),(1,'#a8455a')],0,9)
    ground=ramp((v-HZ)/(1-HZ),[(0,'#8d3a55'),(.35,'#5a2650'),(1,'#2a1438')]); g=ss(0,2,Y-(HZ*H+32+6*np.sin(X/300))); im=over(im,ground,g)
    # striped road, the retro bands curving to the sun
    yy=(Y-(HZ*H+34))/(H-HZ*H-34); mid=cx+ (np.clip(yy,0,1)**1.35)*(-1150)+np.sin(np.clip(yy,0,1)*2.6)*340; hw=14+np.clip(yy,0,1)**1.12*620; q=(X-mid)/hw; on=(yy>0)
    cols=['#fbe3b0','#f7b548','#ef7f3a','#d94a3d','#a22f5b','#5d2a68']
    for k,c in enumerate(cols):
        a,b=-1+k/3,-1+(k+1)/3; e=1.6/hw; im=over(im,hx(c)*(.80+.2*(1-np.clip(yy,0,1))[...,None]),ss(a-e,a+e,q)*ss(b+e,b-e,q)*on)
    # cacti and palms? cacti
    def cactus(x,y,s):
        def f(d):
            w=s*.15
            def cap(x0,y0,x1,y1,w): d.line([(x0,y0),(x1,y1)],fill=255,width=int(w*2)); [d.ellipse([a-w,b-w,a+w,b+w],fill=255) for a,b in((x0,y0),(x1,y1))]
            cap(x,y,x,y-s*1.5,w); cap(x-w,y-s*.55,x-s*.42,y-s*.62,w*.62); cap(x-s*.42,y-s*.62,x-s*.45,y-s*1.08,w*.62); cap(x+w,y-s*.75,x+s*.40,y-s*.84,w*.6); cap(x+s*.40,y-s*.84,x+s*.42,y-s*1.25,w*.6)
        return mask(f)
    for x,y,s,c in((2210,1130,210,'#241033'),(1905,975,92,'#35173f'),(300,965,80,'#3a1941'),(2420,1010,120,'#2e143a')):
        a=gf(cactus(x,y,s),.9); im=over(im,hx(c),a); rim=np.clip(a-np.roll(a,int(s*.05)+1,1 if x<cx else 1),0,1); im=over(im,hx('#ff9a5c'),np.clip(a-np.roll(a,int(max(2,s*.028)),1),0,1)*.75*(x>cx)+np.clip(a-np.roll(a,-int(max(2,s*.028)),1),0,1)*.75*(x<cx))
    n=np.random.default_rng(2).normal(0,.022,(H,W)); im+=gf(n,.7)[...,None]*1.6; save('cassette',im)
def sea():
    # sunlit shallow water over sand, and a paw of sea glass
    t=np.clip(.62*(1-v)+.38*u,0,1); sand=ramp(t,[(0,'#0b5a70'),(.35,'#1f97a4'),(.66,'#5cc9c8'),(.9,'#a6e8dc'),(1,'#d9f6ea')])
    sand=sand*(1+.030*fbm(90,50,3,5)[...,None]*t[...,None]+.022*fbm(5,3,4,6)[...,None])
    # light net on the ground: where many bent rays meet
    a=fbm(9,5,3,21)*26+X*.0; b=fbm(9,5,3,22)*26; n1=np.abs(np.sin((X+a*3.2)/86+np.sin((Y+b*3)/118)*1.7)); n2=np.abs(np.sin((Y+b*3.4)/74+np.sin((X-a*3)/131)*1.8))
    net=np.exp(-n1*5.5)+np.exp(-n2*5.5)+1.2*np.exp(-(n1+n2)*4); net=gf(net,2.2)+.6*gf(net,14); net=(net-net.min())/(np.percentile(net,99.7)-net.min())
    im=sand+(net**1.6)[...,None]*np.array([.70,.98,.90])*(.10+.30*t[...,None])
    r=np.random.default_rng(31); cols=['#2fb7a0','#7fe0c4','#1f8fb4','#a8ecd8','#58c7d8','#d9f7ee','#1c6fa8','#8ad07a','#f2b65a']
    P=0.64*W; Q=.50*H; S=300; stones=[(P+x*S*1.08,Q-y*S*1.08,rx*S*1.02,ry*S*1.02,ro,c) for (x,y,rx,ry,ro),c in zip([(-.70,.16,.22,.30,.38),(-.26,.62,.225,.32,.12),(.27,.62,.225,.32,-.12),(.71,.16,.22,.30,-.38),(0,-.40,.52,.42,0)],['#58c7d8','#2fb7a0','#a8ecd8','#1f8fb4','#3cc3ac'])]
    for _ in range(400):
        q=r.uniform(24,70); x,y=r.uniform(-.02,1.02)*W,r.uniform(.05,1.02)*H; d=np.hypot((x-P)/1.15,y-Q)
        if d<S*1.75 or (x/W-.9)**2+(y/H-1.0)**2>.16*r.random()**.4 and (x/W-.02)**2+(y/H-1.05)**2>.07*r.random()**.5: continue
        if all(np.hypot(x-a[0],y-a[1])>(q+max(a[2],a[3]))*.98 for a in stones): stones.append((x,y,q*r.uniform(.85,1.15),q*r.uniform(.7,.95),r.uniform(0,3.1),r.choice(cols,p=[.17,.16,.12,.16,.13,.10,.07,.06,.03])))
    for k,(cx,cy,rx,ry,ro,c) in enumerate(stones):
        m=int(max(rx,ry)*2.1)+30; x0,x1,y0,y1=max(0,int(cx)-m),min(W,int(cx)+m),max(0,int(cy)-m),min(H,int(cy)+m)
        if x1-x0<20 or y1-y0<20 or (k>4 and cx>.86*W and cy>.90*H): continue  # the corner with the version text stays free
        xx,yy=X[y0:y1,x0:x1]-cx,Y[y0:y1,x0:x1]-cy; co,si=np.cos(ro),np.sin(ro); p,q=(co*xx+si*yy)/rx,(-si*xx+co*yy)/ry; th=np.arctan2(q,p); rr=np.random.default_rng(100+k)
        wob=1+sum(rr.normal(0,.030/i)*np.cos(i*th+rr.uniform(0,6.3)) for i in (2,3,4,5)); e=2.35; d=(np.abs(p)**e+np.abs(q)**e)**(1/e)/wob; if_pad=k==4
        if if_pad: d=(np.abs(p)**2.2+np.abs(q+.10*np.cos(p*2.6)*(q<0)*-1)**2.2)**(1/2.2)/(1+.09*np.cos(3*(th+np.pi/2)))
        R=min(rx,ry); A=ss(1+1.3/R,1-1.3/R,d); hgt=np.sqrt(np.clip(1-np.clip(d,0,1)**2.6,0,1)); C=hx(c); tile=im[y0:y1,x0:x1]
        off=int(R*.30)+4; mv=lambda a,o: np.pad(a,((o,0),(0,o)))[:a.shape[0],o:]; sh=gf(mv(A,off),R*.12+3); tile=tile*(1-.42*sh[...,None]*np.array([1,.75,.68]))
        glow=gf(mv(A*hgt,int(off*1.25)),R*.20+2); tile=tile+(glow**1.6)[...,None]*C*.42
        gy,gx=np.gradient(gf(hgt,max(1.2,R*.05))); nz=1/np.sqrt(1+(gx*R*.9)**2+(gy*R*.9)**2); nx,ny=gx*R*.9*nz,gy*R*.9*nz
        L=np.array([.52,-.58,.63]); dif=np.clip(-(nx*L[0]+ny*L[1])+nz*L[2],0,1)
        back=np.stack([gf(tile[...,i],R*.10+2) for i in range(3)],-1); grain=np.clip(1+.035*rr.normal(size=d.shape),.8,1.2)[...,None]
        thin=ss(.55,1.0,d)[...,None]; body=back*.42*(C*1.15+.15)+C*(.34+.42*dif[...,None])+ (1-hgt[...,None])*.10; body=body*(1-.22*thin)+thin*(C*.55+.34)*.42
        far=np.clip((nx*L[0]+ny*L[1]),0,1)[...,None]; body=body+far*(C*.8+.25)*.55
        half=L+np.array([0,0,1]); half/=np.linalg.norm(half); sp=np.clip(-(nx*half[0]+ny*half[1])+nz*half[2],0,1); body=body*grain+(sp**26)[...,None]*.42+(sp**140)[...,None]*.35
        tile=tile*(1-A[...,None])+body.clip(0,1.05)*A[...,None]; im[y0:y1,x0:x1]=tile
    beam=sum(np.exp(-(((X-Y*-.55)/W-c0)/w0)**2)*a0 for c0,w0,a0 in ((.72,.05,.10),(.93,.09,.13),(1.18,.05,.10),(1.34,.08,.10)))*(1-v)**1.3
    im=1-(1-im.clip(0,1))*(1-beam[...,None]*np.array([.62,.78,.72])); save('sea',im)
def rain():
    im=ramp(v,[(0,'#0c1626'),(.45,'#1b2c44'),(.72,'#3a3f52'),(1,'#141a28')]); B=np.zeros((H,W,3),np.float32)
    r=np.random.default_rng(12)
    blocks=[];x=0
    # buildings
    while x<W:
        w=r.integers(90,260); h=r.uniform(.28,.72); t=int(H*(1-h)); c=hx('#0f1a2c')*(.8+r.random()*.7); im[t:,x:x+w]=im[t:,x:x+w]*.35+c*.65
        for yy in range(t+24,int(H*.86),30):
            for xx in range(x+14,x+w-20,26):
                if r.random()<.23: B[yy:yy+14,xx:xx+11]+=hx(r.choice(['#ffd28a','#ffb75c','#ffe7bd','#9fd8ff']))*r.uniform(.25,1.0)
        x+=w
    for _ in range(70):
        x0,y0=r.integers(0,W),int(H*r.uniform(.70,.92)); s=r.integers(10,26); B[y0:y0+s,x0:x0+s]+=hx(r.choice(['#ffb14a','#ff7a3c','#ff4d4d','#ffd9a0','#4fd6c0','#ffc46b']))*r.uniform(3,9)
    B[int(H*.86):]+=B[int(H*.72):int(H*.86)][::-1][:H-int(H*.86)]*.5 if H-int(H*.86)<=int(H*.86)-int(H*.72) else 0
    from scipy.signal import fftconvolve
    def disk(R): q=np.mgrid[-R:R+1,-R:R+1]; k=(np.hypot(*q)<=R).astype(np.float32); k*=.75+.25*(np.hypot(*q)/R)**4; return k/k.sum()
    bk=np.stack([fftconvolve(B[...,i],disk(34),'same') for i in range(3)],-1); im=np.stack([gf(im[...,i],22) for i in range(3)],-1)+bk.clip(0)*2.6+np.stack([gf(B[...,i],70) for i in range(3)],-1)*1.6
    scene=im
    # drops: height field
    hgt=np.zeros((H,W),np.float32); drops=[]
    for lo,hi,n in((3,7,5200),(7,14,900),(14,26,230),(26,44,46)):
        for _ in range(n): drops.append((r.uniform(0,W),r.uniform(0,H),r.uniform(lo,hi)))
    trails=[(r.uniform(0,W),r.uniform(.1,.95)*H,r.uniform(14,26)) for _ in range(26)]
    clear=np.zeros((H,W),np.float32)
    for x0,y0,R in trails:
        x=x0; y=y0; xs=[]
        while y>-20: xs.append((x,y)); y-=7; x+=r.normal(0,1.1)
        for k,(a,b) in enumerate(xs):
            w=R*.55; i0,i1,j0,j1=int(b-w),int(b+w),int(a-w),int(a+w)
            if i0>=0 and j0>=0 and i1<H and j1<W: clear[i0:i1,j0:j1]=1
            if k>4 and r.random()<.10: drops.append((a+r.normal(0,2),b,r.uniform(3,8)))
        drops.append((x0,y0,R))
    for x,y,R in sorted(drops,key=lambda d:d[2]):
        q=int(R*1.8)+2; i,j=int(y),int(x)
        if i-q<0 or j-q<0 or i+q>=H or j+q>=W: continue
        yy,xx=np.mgrid[-q:q+1,-q:q+1]; sy=1.18+.25*r.random(); d=np.hypot(xx*(1+.12*yy/q),yy/sy)/R; h=np.sqrt(np.clip(1-d*d,0,1))*R; p=hgt[i-q:i+q+1,j-q:j+q+1]; hgt[i-q:i+q+1,j-q:j+q+1]=np.where(d<1.02,np.maximum(h,p*0+h),p)
    a=gf((hgt>0).astype(np.float32),.8); hs=gf(hgt,.9); gy,gx=np.gradient(hs)
    mist=gf(np.random.default_rng(5).random((H,W)).astype(np.float32),1.2); mist=(mist-.5)*3; cl=gf(clear,3)
    fog=np.stack([gf(scene[...,i],26) for i in range(3)],-1); base=scene*(.72+.28*cl[...,None])+fog*.16*(1-cl[...,None])+hx('#8fb0d0')*.045*(1-cl[...,None])+(mist*.02*(1-cl))[...,None]
    amp=150; Yr,Xr=np.clip(Y+gy*amp,0,H-1),np.clip(X+gx*amp,0,W-1); ref=np.stack([mc(scene[...,i],[Yr,Xr],order=1) for i in range(3)],-1)
    nl=np.clip((-gx*.45-gy*.8),-1.5,1.5); ref=ref*(1.12+.30*nl[...,None])+np.clip(gy,0,1.4)[...,None]*np.array([.16,.17,.2])+(np.clip(nl-1.0,0,1)**2)[...,None]*1.1
    edge=np.clip(np.hypot(gx,gy)-1.2,0,1); ref*=1-.4*edge[...,None]
    sh=gf(np.roll(a,(3,1),(0,1)),2.5)*(1-a); im=base*(1-.35*sh[...,None]); im=im*(1-a[...,None])+ref*a[...,None]
    # soft warm lamp from inside at the lower left
    g=np.exp(-((u-.0)**2/.10+(v-1.0)**2/.22))[...,None]; im+=g*np.array([1,.62,.28])*.20; im=1-np.exp(-im*1.3); g=im.mean(-1,keepdims=True); save('rain',(g+(im-g)*1.55).clip(0,1)**1.08)
def deep():
    im=ramp(v,[(0,'#1fb4c9'),(.16,'#0f86b0'),(.42,'#0a4f8c'),(.72,'#082a5e'),(1,'#050f30')])
    # rays
    sx,sy=1500,-520; an=np.arctan2(X-sx,Y-sy); l=np.interp(an,np.linspace(-1.5,1.5,900),gf(np.random.default_rng(3).random(900),5)); l=(l-l.min())/(l.max()-l.min()); ry=ss(.45,1,l)*np.exp(-v*1.9)*np.exp(-((u-.6)/.52)**2); im+=ry[...,None]*np.array([.42,.85,.85])*.75
    w=fbm(9,26,4,7); im+=(ss(.5,2.4,w)*np.exp(-v*16))[...,None]*np.array([.6,1,.95])*.8
    # distant reef layers
    for k,(y0,am,c,sd) in enumerate(((.80,46,'#0b3f78',3),(.87,56,'#0a2c5e',5),(.94,44,'#071c44',8))):
        t=ridge(y0*H,am,5+3*k,sd); bump=np.zeros(W)
        r=np.random.default_rng(sd)
        for _ in range(16): 
            c0,ww,hh=r.uniform(0,W),r.uniform(30,95),r.uniform(20,95); bump=np.maximum(bump,hh*np.sqrt(np.clip(1-((np.arange(W)-c0)/ww)**2,0,1)))
        A=ss(-1.5,1.5,Y-(t-bump)[None]); im=over(im,hx(c),gf(A,1.6-.5*k)*.96)
    # kelp
    r=np.random.default_rng(21)
    def kelp(x,h,s,c,blur):
        nonlocal im
        def f(d):
            pts=[]; ph=r.uniform(0,6)
            for k in range(60): t=k/59; pts.append((x+np.sin(t*5+ph)*s*1.6*t+t*t*s*1.2,H+20-t*h))
            d.line(pts,fill=255,width=max(3,int(s*.12)),joint='curve')
            for k in range(4,60,3):
                a,b=pts[k]; sd=1 if (k//3)%2 else -1; L=s*(1.15-.65*k/60); an=-.55+.25*np.sin(k+ph)
                ex,ey=a+sd*L*np.cos(an),b+L*np.sin(an); nx,ny=-(ey-b)/L,(ex-a)/L; q=s*.17
                d.polygon([(a,b)]+[(a+(ex-a)*t+nx*q*np.sin(np.pi*t)*z,b+(ey-b)*t+ny*q*np.sin(np.pi*t)*z) for z,ts in((1,np.linspace(.1,1,10)),(-1,np.linspace(1,.1,10))) for t in ts],fill=255)
        m=gf(mask(f),blur); rim=np.clip(m-np.roll(m,5,0),0,1); im=over(im,hx(c),m); im+=(rim*.22*(1-v))[...,None]*np.array([.3,1,.9])
    for x,h,s,c,b in((90,1050,95,'#0a3a6c',3),(2470,1120,100,'#0a3a6c',3),(2300,780,80,'#08305e',2),(230,760,78,'#072653',1.2),(-10,1260,130,'#051a3c',.8),(2560,1330,140,'#051a3c',.8),(2400,520,70,'#051a3c',.8)): kelp(x,h,s,c,b)
    # jellyfish
    def jelly(cx,cy,R,c1,c2,al):
        nonlocal im; r=np.random.default_rng(int(cx)); x=(X-cx)/R; y=(Y-cy)/R
        dome=np.sqrt(x*x+(np.where(y<0,y/.92,y/.30))**2); edge=.035*np.sin(np.arctan2(y,x)*16)*(y>0); D=dome+edge; b=ss(1.01,.985,D)
        rim=np.exp(-((D-.97)/.05)**2)*(D<1.02); inner=np.sqrt((x/.62)**2+((y+.12)/.55)**2); core=ss(1,.5,inner)
        glow=np.exp(-np.clip(np.hypot(x,y+.05)-.6,0,None)*2.2)*.42; im+=(glow*al)[...,None]*hx(c1)*.55
        def arms(d):
            for k in range(26):
                x0=cx+R*(-.86+1.72*k/25); ph=r.uniform(0,6); L=R*r.uniform(1.5,3.3); d.line([(x0+np.sin(t*4.5+ph)*R*.10*(t+.2)+(cx-x0)*t*.25,cy+R*.16+t*L) for t in np.linspace(0,1,50)],fill=150,width=max(2,int(R*.012)))
        def ruff(d):
            for k in range(5):
                x0=cx+R*(-.3+.15*k); ph=r.uniform(0,6); L=R*r.uniform(1.6,2.3)
                for t in np.linspace(0,1,140): q=R*(.085*(1-t)+.015)*(1+.35*np.sin(t*60+ph)); a=x0+np.sin(t*4+ph)*R*.14*t; e=cy+R*.1+t*L; d.ellipse([a-q,e-q,a+q,e+q],fill=int(200*(1-t*.75)))
        fall=np.exp(-np.clip(y,0,None)*.55)
        for fn,k in((arms,.75),(ruff,.55)): m=gf(mask(fn),1)*fall*al*k*(1-b*.7); im=over(im,hx(c2)*1.15,m.clip(0,1))
        rad=np.abs(np.sin(np.arctan2(x,-(y-.9))*17)); body=.30+.25*core+.16*rad**8*(y<.1)+.45*rim+.25*np.clip(-y,0,1)
        col=hx(c1)*(1-core[...,None]*.55)+hx(c2)*core[...,None]*.7+rim[...,None]*.35+np.clip(-y-.45,0,1)[...,None]*.5; im=over(im,col.clip(0,1.15),(b*body*al*1.25).clip(0,.94))
    jelly(1900,430,205,'#ff8f7c','#ffd0b0',1.); jelly(1430,250,92,'#ff9d92','#ffd9c4',.72); jelly(2250,840,118,'#7be9e0','#d9fff6',.8); jelly(1130,560,58,'#7be9e0','#cffff6',.5)
    # plankton and bubbles
    g=np.zeros((H,W),np.float32); r=np.random.default_rng(31)
    for _ in range(520): g[r.integers(0,H),r.integers(0,W)]+=r.uniform(.3,1)
    im+=(gf(g,1.5)*11+gf(g*(np.random.default_rng(1).random(g.shape)<.16),7)*110)[...,None]*np.array([.5,1,.92])*.55
    for _ in range(34):
        a,b,q=r.uniform(1020,1300)+r.normal(0,30),r.uniform(60,1300),r.uniform(4,15); d=np.hypot(X-a,Y-b)/q; im+=(np.exp(-((d-.92)/.10)**2)*.35+np.exp(-(np.hypot(X-a+q*.35,Y-b+q*.38)/(q*.18))**2)*.8)[...,None]*np.array([.7,1,1])
    save('deep',im)
for n in sys.argv[1:]: globals()[n]()
