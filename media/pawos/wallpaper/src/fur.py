from common import *
W,H,S,N=int(sys.argv[1]),int(sys.argv[2]),int(sys.argv[3]),int(float(sys.argv[4])); out=sys.argv[5]
s=reset(W,H,S,True); rng=np.random.default_rng(4)
G=lambda x,y,cx,cy,rx,ry,h: h*np.exp(-((x-cx)/rx)**2-((y-cy)/ry)**2)
def z(x,y):
    v=G(x,y,-9,17,9,6,4.2)+G(x,y,10,26,12,7,6.0)+G(x,y,-16,45,17,9,10.5)+G(x,y,20,62,24,12,14.5)+G(x,y,-25,95,45,16,20)
    return v+.35*np.sin(x*.33+y*.21)+.25*np.sin(x*.17-y*.4)+G(x,y,5,5,7,4,.9)
def hill(x,y):
    c=np.stack([G(x,y,-9,17,9,6,4.2),G(x,y,10,26,12,7,6.0),G(x,y,-16,45,17,9,10.5),G(x,y,20,62,24,12,14.5),G(x,y,-25,95,45,16,20),.8+0*x]); return c.argmax(0)
C=np.array([0,-5.5,3.4])
# ground
nx=500; gx,gy=np.meshgrid(np.linspace(-90,90,nx),np.linspace(-6,130,nx)); gz=z(gx,gy)
v=np.stack([gx,gy,gz-.02],-1).reshape(-1,3); i=np.arange(nx*nx).reshape(nx,nx); f=np.stack([i[:-1,:-1],i[:-1,1:],i[1:,1:],i[1:,:-1]],-1).reshape(-1,4)
me=bpy.data.meshes.new('g'); me.from_pydata(v.tolist(),[],f.tolist()); me.polygons.foreach_set('use_smooth',[True]*len(me.polygons)); o=bpy.data.objects.new('g',me); s.collection.objects.link(o)
me.materials.append(mat('skin',Base_Color=(*srgb('#7a4520'),1),Roughness=1))
# strands with density ~1/d^2
r=np.exp(rng.uniform(np.log(1.6),np.log(130),N)); a=rng.uniform(-.75,.75,N); x=C[0]+r*np.sin(a); y=C[1]+r*np.cos(a); zz=z(x,y)
e=.02; nxv=-(z(x+e,y)-z(x-e,y))/(2*e); nyv=-(z(x,y+e)-z(x,y-e))/(2*e); n=np.stack([nxv,nyv,np.ones(N)],-1); n/=np.linalg.norm(n,axis=1)[:,None]
# combing: downhill + swirl
comb=np.stack([nxv+.55+.5*np.sin(y*.35+x*.1),nyv-.35+.45*np.sin(x*.4),np.zeros(N)],-1); comb/=np.linalg.norm(comb,axis=1)[:,None]+1e-6
comb-=n*(comb*n).sum(1)[:,None]
scale=np.clip(r/9,.55,3.2); clump=(np.sin(x*9/scale+3*np.sin(y*4/scale))*np.sin(y*8/scale+2*np.sin(x*5/scale)))
L=(.34+.10*rng.random(N)+.05*clump)*scale**.75; P=5; t=np.linspace(0,1,P)
jit=rng.normal(0,.13,(N,3)); root=np.stack([x,y,zz-.02],-1)
pts=root[:,None]+L[:,None,None]*(n[:,None]*(t[None,:,None]*.75-.32*t[None,:,None]**2)+(comb[:,None]*(1+.25*clump[:,None,None])+jit[:,None])*(t[None,:,None]**1.5*.85))
hc=bpy.data.hair_curves.new('fur'); hc.add_curves([P]*N); hc.points.foreach_set('position',pts.astype(np.float32).ravel())
w0=.0011*r*rng.uniform(.7,1.3,N)*1.0+.0012
ra=hc.attributes.get('radius') or hc.attributes.new('radius','FLOAT','POINT'); ra.data.foreach_set('value',(w0[:,None]*np.array([1,.95,.8,.5,.08])).astype(np.float32).ravel())
# coats
hl=hill(x,y); col=np.zeros((N,P,3)); pal=lambda *q:np.array([srgb(k) for k in q])
nz=lambda f,p:np.sin(x*f+p+1.7*np.sin(y*f*.7+p))*np.sin(y*f*1.1+p*2+1.3*np.sin(x*f*.8))
gin=pal('#8c2c06','#ec6c1c'); crm=pal('#dc9f62','#ffdca2'); dark=pal('#3a2116','#6b3d22'); gry=pal('#5a5560','#b9b4bd'); 
def coat(c): return c[0]*(1-t[:,None])+c[1]*t[:,None]
base=[coat(gin),coat(crm),coat(gin),coat(gry),coat(gin),coat(gin)]
for k in range(6): col[hl==k]=base[k]
m=(hl==0); st=np.sin(x*2.1+.9*np.sin(y*.9)+.4*np.sin(y*2.7)); mm=m&(st>.45); col[mm]=coat(dark)*1.1       # tabby
m=(hl==1); mm=m&(nz(1.15,1)>.52); col[mm]=coat(gin)                                                    # fawn spots on cream
m=(hl==2); mm=m&(nz(.36,2)>.35); col[mm]=coat(crm)
m=(hl==3); mm=m&(nz(.2,.4)>.35); col[mm]=coat(crm)
fg=(hl==5)|((hl==0)&(y<9)); b=np.clip((np.sin(x*.55-y*.42+.8*np.sin(y*.6)+1.2)-.45)*5,0,1)*(hl==5); col=col*(1-b[:,None,None])+coat(crm)[None]*b[:,None,None]
col*=rng.uniform(.78,1.18,(N,1,1)); 
ca=hc.attributes.new('coat','FLOAT_COLOR','POINT'); ca.data.foreach_set('color',np.concatenate([col,np.ones((N,P,1))],-1).astype(np.float32).ravel())
ho=bpy.data.objects.new('fur',hc); s.collection.objects.link(ho)
m=bpy.data.materials.new('fur'); m.use_nodes=True; nt=m.node_tree; nt.nodes.clear(); O=nt.nodes.new('ShaderNodeOutputMaterial'); hb=nt.nodes.new('ShaderNodeBsdfHairPrincipled'); hb.parametrization='COLOR'
at=nt.nodes.new('ShaderNodeAttribute'); at.attribute_name='coat'; nt.links.new(at.outputs['Color'],hb.inputs['Color']); hb.inputs['Roughness'].default_value=.38; hb.inputs['Radial Roughness'].default_value=.6
nt.links.new(hb.outputs[0],O.inputs[0]); hc.materials.append(m)
s.cycles_curves.shape='RIBBONS'; s.cycles.max_bounces=6; s.cycles.transmission_bounces=4
world_gradient(s,[(0,srgb('#ffe3a6')),(.10,srgb('#ffd08a')),(.22,srgb('#f7b98c')),(.42,srgb('#8fc0d8')),(1,srgb('#3f86b8'))],1.0)
light(s,'SUN',(-30,34,17),(0,14,0),7,(1,.80,.52),.03)
s.view_layers[0].use_pass_mist=False
cam(s,tuple(C),(1.0,14,3.1),30)
s.view_settings.look='AgX - Medium High Contrast'; s.view_settings.exposure=.25
s.render.filepath=out; bpy.ops.render.render(write_still=True)
