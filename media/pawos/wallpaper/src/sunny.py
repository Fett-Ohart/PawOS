# our own sunny hills: a path over soft hills to one big old tree
import sys; sys.path.insert(0,'.'); from common import *
W,H,S,N=int(sys.argv[1]),int(sys.argv[2]),int(sys.argv[3]),int(float(sys.argv[4])); out=sys.argv[5]
s=reset(W,H,S,True); rng=np.random.default_rng(9)
G=lambda x,y,cx,cy,rx,ry,h: h*np.exp(-((x-cx)/rx)**2-((y-cy)/ry)**2)
def z0(x,y): return G(x,y,15,38,20,15,6.2)+G(x,y,-22,30,16,11,3.6)+G(x,y,-34,75,34,18,9.5)+G(x,y,46,88,36,20,12)+G(x,y,0,140,90,22,12)+G(x,y,4,2,9,7,.7)+.2*np.sin(x*.28+y*.2)+.14*np.sin(x*.16-y*.37)
path=lambda y: np.interp(y,[-6,0,6,12,18,24,30,36,41],[-3.5,-1.2,1.6,1.0,-1.2,.8,6.2,11.2,14.5])
pw=lambda y: .95+.012*y
def pd(x,y): return np.where(y<40,np.abs(x-path(y))/pw(y),9)
def z(x,y): return z0(x,y)-.16*np.exp(-pd(x,y)**4)
C=np.array([0,-6,3.6]); T0=np.array([17.5,42.]); T=np.array([*T0,float(z(*T0))])
nx=900; gx,gy=np.meshgrid(np.linspace(-150,150,nx),np.linspace(-7,190,nx)); gz=z(gx,gy); v=np.stack([gx,gy,gz-.02],-1).reshape(-1,3)
i=np.arange(nx*nx).reshape(nx,nx); f=np.stack([i[:-1,:-1],i[:-1,1:],i[1:,1:],i[1:,:-1]],-1).reshape(-1,4)
me=bpy.data.meshes.new('g'); me.from_pydata(v.tolist(),[],f.tolist()); me.polygons.foreach_set('use_smooth',[True]*len(me.polygons)); o=bpy.data.objects.new('g',me); s.collection.objects.link(o)
def att(nm,name,tr):
    m=bpy.data.materials.new(nm); m.use_nodes=True; nt=m.node_tree; nt.nodes.clear(); O=nt.nodes.new('ShaderNodeOutputMaterial'); A=nt.nodes.new('ShaderNodeAttribute'); A.attribute_name=name
    d=nt.nodes.new('ShaderNodeBsdfDiffuse'); q=nt.nodes.new('ShaderNodeBsdfTranslucent'); mx=nt.nodes.new('ShaderNodeMixShader'); mx.inputs[0].default_value=tr
    for b in(d,q): nt.links.new(A.outputs['Color'],b.inputs['Color'])
    nt.links.new(d.outputs[0],mx.inputs[1]); nt.links.new(q.outputs[0],mx.inputs[2]); nt.links.new(mx.outputs[0],O.inputs[0]); return m
soil=np.array(srgb('#c79a5e')); turf=np.array(srgb('#5b9a22')); p=np.clip(1.25-pd(v[:,0],v[:,1]),0,1)[:,None]; p=np.clip(p*3,0,1)*rng.uniform(.88,1.1,(len(v),1))
ca=me.attributes.new('coat','FLOAT_COLOR','POINT'); ca.data.foreach_set('color',np.concatenate([turf*(1-p)+soil*p,np.ones((len(v),1))],-1).astype(np.float32).ravel()); me.materials.append(att('soil','coat',0))
r=np.exp(rng.uniform(np.log(1.5),np.log(185),N)); a=rng.uniform(-.85,.85,N); x=C[0]+r*np.sin(a); y=C[1]+r*np.cos(a)
k=rng.random(N)<np.clip((pd(x,y)-.72)*3.5,.012,1); r,x,y=r[k],x[k],y[k]; zz=z(x,y); N=len(x); e=.02
n=np.stack([-(z(x+e,y)-z(x-e,y))/(2*e),-(z(x,y+e)-z(x,y-e))/(2*e),np.ones(N)*1.6],-1); n/=np.linalg.norm(n,axis=1)[:,None]
wind=np.stack([-.55-.35*np.sin(y*.3+x*.13),.2*np.sin(x*.35),0*x],-1)
sc=np.clip(r/9,.6,3.5); L=(.2+.14*rng.random(N))*sc**.8*np.clip(.35+pd(x,y)*.35,.4,1); P=5; t=np.linspace(0,1,P); jit=rng.normal(0,.35,(N,3)); jit[:,2]*=.3
pts=np.stack([x,y,zz-.03],-1)[:,None]+L[:,None,None]*(n[:,None]*(t[None,:,None]-.25*t[None,:,None]**2)+(wind[:,None]*.45+jit[:,None])*(t[None,:,None]**1.7*.7))
hc=bpy.data.hair_curves.new('g'); hc.add_curves([P]*N); hc.points.foreach_set('position',pts.astype(np.float32).ravel()); w0=.0011*r*rng.uniform(.7,1.4,N)+.0016
ra=hc.attributes.get('radius') or hc.attributes.new('radius','FLOAT','POINT'); ra.data.foreach_set('value',(w0[:,None]*np.array([1,.95,.8,.5,.06])).astype(np.float32).ravel())
lo=np.array(srgb('#2f8420')); hi=np.array(srgb('#b4e64a')); col=np.repeat((lo*(1-t[:,None])+hi*t[:,None])[None],N,0)
pt=np.sin(x*.16+1.5*np.sin(y*.11))*np.sin(y*.13+1.2*np.sin(x*.09)); col=col*(1+.2*pt[:,None,None]); cool=np.clip(np.sin(x*.07+y*.12)*1.4-.5,0,1)[:,None,None]; col=col*(1-cool*.45)+np.array(srgb('#4fb86a'))*cool*.45*(.4+t[None,:,None])
col*=rng.uniform(.78,1.18,(N,1,1)); hz=(1-np.exp(-np.clip(r-28,0,None)/150))[:,None,None]; col=col*(1-hz)+np.array(srgb('#9fd3df'))*hz
ca=hc.attributes.new('coat','FLOAT_COLOR','POINT'); ca.data.foreach_set('color',np.concatenate([col,np.ones((N,P,1))],-1).astype(np.float32).ravel()); hc.materials.append(att('gr','coat',.38)); s.collection.objects.link(bpy.data.objects.new('g',hc))
# the tree
bark=mat('b',Base_Color=(*srgb('#6b4a33'),1),Roughness=.95)
def limb(a,b,r1,r2):
    a,b=np.array(a),np.array(b); d=b-a; bpy.ops.mesh.primitive_cone_add(vertices=20,radius1=r1,radius2=r2,depth=float(np.linalg.norm(d)),location=tuple((a+b)/2)); q=bpy.context.object
    from mathutils import Vector; q.rotation_euler=Vector(d).to_track_quat('Z','Y').to_euler(); q.data.materials.append(bark)
up=lambda x,y,h: T+np.array([x,y,h])
limb(up(0,0,-.5),up(.15,0,3.2),.62,.42); limb(up(.1,0,2.8),up(-2.2,.3,5.6),.33,.12); limb(up(.1,0,2.9),up(2.4,-.2,5.8),.33,.12); limb(up(.15,0,3),up(.3,.4,7),.36,.12); limb(up(-.6,0,3.6),up(-1.2,-1.4,6),.2,.08)
B=[(-3.1,0,5.6,2.1),(-1.4,.6,7.3,2.3),(1.1,.2,8.1,2.4),(3.1,-.1,6.3,2.2),(0,-1.2,6.1,2.3),(1.9,.8,6.6,2.2),(-2.2,-.8,4.9,1.6),(3.6,.4,5.1,1.5)]
M=150000; bi=rng.choice(len(B),M,p=np.array([b[3]**2 for b in B])/sum(b[3]**2 for b in B)); Q=np.array(B)[bi]; d=rng.normal(size=(M,3)); d/=np.linalg.norm(d,axis=1)[:,None]; d[:,2]*=.82
lump=1+.16*np.sin(d[:,0]*7+bi)*np.sin(d[:,1]*6+2*bi)*np.sin(d[:,2]*8); c0=T+Q[:,:3]+d*(Q[:,3]*lump*rng.uniform(.72,1.02,M)**.6)[:,None]
u=rng.normal(size=(M,3)); u/=np.linalg.norm(u,axis=1)[:,None]; w=np.cross(u,rng.normal(size=(M,3))); w/=np.linalg.norm(w,axis=1)[:,None]; q=rng.uniform(.055,.12,(M,1))
V=np.stack([c0-u*q*1.5,c0+w*q,c0+u*q*1.5,c0-w*q],1).reshape(-1,3); F=np.arange(4*M).reshape(-1,4); lm=bpy.data.meshes.new('l'); lm.from_pydata(V.tolist(),[],F.tolist())
lc=np.array(srgb('#4a9a26'))*(1-rng.random((M,1)))+np.array(srgb('#9ed63c'))*1; lc=np.array(srgb('#3f8f22'))+(np.array(srgb('#a4d93f'))-np.array(srgb('#3f8f22')))*rng.random((M,1))**1.3
ca=lm.attributes.new('coat','FLOAT_COLOR','POINT'); ca.data.foreach_set('color',np.repeat(np.concatenate([lc,np.ones((M,1))],-1),4,0).astype(np.float32).ravel()); lm.materials.append(att('leaf','coat',.42)); s.collection.objects.link(bpy.data.objects.new('l',lm))
# far little trees
for _ in range(46):
    tx=rng.choice([-1,1])*rng.uniform(16,95); ty=rng.uniform(66,125); h=float(z(tx,ty)); k=rng.uniform(1.0,2.1); bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=4,radius=k,location=(tx,ty,h+k*.8)); q=bpy.context.object; q.scale=(1,1,.95)
    tt=bpy.data.textures.new('n','CLOUDS'); tt.noise_scale=.5; dm=q.modifiers.new('d','DISPLACE'); dm.texture=tt; dm.strength=.6; q.data.materials.append(mat('ft',Base_Color=(*srgb(rng.choice(['#5fa84a','#6cb552','#559c58'])),1),Roughness=1))
# flowers in drifts
F=90000; fr=np.exp(rng.uniform(np.log(2),np.log(70),F)); fa=rng.uniform(-.85,.85,F); fx=fr*np.sin(fa); fy=C[1]+fr*np.cos(fa); fz=z(fx,fy); dr=np.sin(fx*.42+1.3*np.sin(fy*.27))*np.sin(fy*.36+fx*.12)
k=(pd(fx,fy)>1.15)&(rng.random(F)<np.clip(dr*1.35-.2,0,1)**1.6*.7+.008); fx,fy,fz,fr=fx[k],fy[k],fz[k],fr[k]
bpy.ops.mesh.primitive_uv_sphere_add(segments=10,ring_count=6,radius=1); b=bpy.context.object; bv=np.array([q.co for q in b.data.vertices]); bf=[tuple(p.vertices) for p in b.data.polygons]; bpy.data.objects.remove(b)
kind=(np.sin(fx*.3+fy*.2)*1.5+rng.normal(0,.7,len(fx)))
for lo_,hi_,cc in((-9,-.7,'#ffffff'),(-.7,.1,'#ffd83a'),(.1,.9,'#ff8fb8'),(.9,9,'#8f7bff')):
    j=np.where((kind>=lo_)&(kind<hi_))[0]; V=[];Fs=[]
    for q,m in enumerate(j): V.append(bv*np.array([1,1,.55])*(.022+.0024*fr[m])*rng.uniform(.7,1.2)+[fx[m],fy[m],fz[m]+.22*max(.6,fr[m]/9)**.8]); Fs+=[tuple(w_+q*len(bv) for w_ in ff) for ff in bf]
    if V: me=bpy.data.meshes.new('f'); me.from_pydata(np.concatenate(V).tolist(),[],Fs); me.materials.append(mat('f',Base_Color=(*srgb(cc),1),Roughness=.6)); s.collection.objects.link(bpy.data.objects.new('f',me))
s.cycles_curves.shape='RIBBONS'; s.cycles.max_bounces=5; s.render.film_transparent=True
world_gradient(s,[(0,srgb('#d3ecfb')),(.12,srgb('#a9d8fb')),(.4,srgb('#58a4f0')),(1,srgb('#2a72d8'))],.95)
light(s,'SUN',(36,14,27),(0,16,0),5.2,(1,.93,.78),.02); cam(s,tuple(C),(1.5,16,4.7),28)
s.view_settings.view_transform='Standard'; s.view_settings.exposure=-.1; s.render.filepath=out; bpy.ops.render.render(write_still=True)
