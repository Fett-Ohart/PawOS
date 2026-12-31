import sys; sys.path.insert(0,'.'); from common import *
W,H,S=map(int,sys.argv[1:4]); out=sys.argv[4]
s=reset(W,H,S,True); rng=np.random.default_rng(2)
C=np.array([0,-4.6,2.3])
def base(x,y):
    return .5*np.sin(x*.13+.6)*np.sin(y*.11)+.16*np.sin(x*.45+y*.3)+.05*np.sin(x*1.3-y*.9+np.sin(y))+np.exp(-((x-26)/18)**2-((y-50)/16)**2)*6+np.exp(-((x+30)/22)**2-((y-62)/18)**2)*8
# grid: perspective aligned
nr,na=1500,1300; r=np.exp(np.linspace(np.log(1.7),np.log(160),nr)); a=np.linspace(-.8,.8,na); R,A=np.meshgrid(r,a,indexing='ij'); X=C[0]+R*np.sin(A); Y=C[1]+R*np.cos(A)
Z=base(X,Y)
# trail
path=lambda q:np.stack([.15+1.9*np.sin(q*.17+.2)*(q/12)**.6, q],-1)
q=-2.6; k=0
while q<34:
    p=path(np.array(q)); d=path(np.array(q+.05))-p; d/=np.linalg.norm(d); side=(-1)**k*.24; nrm=np.array([d[1],-d[0]]); c=p+nrm*side
    dx,dy=X-c[0],Y-c[1]; u=(dx*nrm[0]+dy*nrm[1])/.27; v=(dx*d[0]+dy*d[1])/.27
    m=(np.abs(u)<1.7)&(np.abs(v)<1.7)
    if m.any():
        sd=paw_sdf(u[m],v[m]); Z[m]+= -.13*(1/(1+np.exp(np.clip(sd*26,-40,40))))+.022*np.exp(-((sd-.13)/.09)**2)
    q+=.92+.0*k; k+=1
from scipy.ndimage import gaussian_filter as gf
nn=gf(rng.normal(0,1,Z.shape),(3,3)); nn/=nn.std(); n2=gf(rng.normal(0,1,Z.shape),(18,30)); n2/=n2.std(); Z+=(.0011*nn+.004*n2)*R/4*(R<60)
v=np.stack([X,Y,Z],-1).reshape(-1,3); i=np.arange(nr*na).reshape(nr,na); f=np.stack([i[:-1,:-1],i[:-1,1:],i[1:,1:],i[1:,:-1]],-1).reshape(-1,4)
me=bpy.data.meshes.new('g'); me.vertices.add(len(v)); me.vertices.foreach_set('co',v.astype(np.float32).ravel()); me.loops.add(f.size); me.loops.foreach_set('vertex_index',f.ravel().astype(np.int32)); me.polygons.add(len(f)); me.polygons.foreach_set('loop_start',np.arange(0,f.size,4,dtype=np.int32)); me.update(calc_edges=True); me.polygons.foreach_set('use_smooth',[True]*len(f))
o=bpy.data.objects.new('g',me); s.collection.objects.link(o)
m=mat('snow',Base_Color=(.86,.90,.96,1),Roughness=.55,Subsurface_Weight=.0,Coat_Weight=.12,Coat_Roughness=.35); me.materials.append(m)
# pines: stacked snowy cones
def cone(r1,r2,h): bpy.ops.mesh.primitive_cone_add(vertices=14,radius1=r1,radius2=r2,depth=h); return bpy.context.object
green=mat('pine',Base_Color=(*srgb('#23475a'),1),Roughness=.9); sn=mat('sn',Base_Color=(.85,.9,.97,1),Roughness=.6)
def treemesh(seed):
    g=np.random.default_rng(seed); V=[];F=[];M=[]
    for l in range(15):
        rr=1.3*(1-l/16)**.9; z0=.4+l*.36; n=26; b=len(V)
        for j in range(n): 
            th=2*np.pi*j/n; q=rr*(1.0 if j%2 else .72)*g.uniform(.88,1.1); V.append((q*np.cos(th),q*np.sin(th),z0-.12*(j%2)))
        for j in range(n):
            th=2*np.pi*j/n; q=rr*.62; V.append((q*np.cos(th),q*np.sin(th),z0+.26))
        V.append((0,0,z0+.62))
        for j in range(n): F.append((b+j,b+(j+1)%n,b+n+(j+1)%n,b+n+j)); M.append(0 if g.random()<.72 else 1); F.append((b+n+j,b+n+(j+1)%n,b+2*n)); M.append(1 if g.random()<.7 else 0)
    t=bpy.data.meshes.new('t'); t.from_pydata(V,[],F); t.materials.append(green); t.materials.append(sn); t.polygons.foreach_set('material_index',M); return t
T=[treemesh(k) for k in range(5)]
for k in range(330):
    y=rng.uniform(20,115); x=rng.uniform(-.95,.95)*(y+6)
    if abs(x-2)<5+.05*y and y<60: continue
    if rng.random()<.35 and y<40: continue
    o=bpy.data.objects.new('t',T[k%5]); s.collection.objects.link(o); sc=rng.uniform(.7,1.5); o.scale=(sc,sc,sc*rng.uniform(1,1.3)); o.location=(x,y,base(x,y)-.3); o.rotation_euler=(0,0,rng.uniform(0,6))
# mountains
for (yy,h,c,sd) in [(300,58,'#6f9fd8',1),(420,105,'#94bdec',5)]:
    n=260; g=np.random.default_rng(sd); xx=np.linspace(-420,420,n); hh=np.zeros(n)
    for o_ in range(1,8): hh+=np.interp(np.linspace(0,3*2**o_,n),np.arange(3*2**o_+1),g.random(3*2**o_+1))/1.75**o_
    hh=(hh-hh.min())/(hh.max()-hh.min())*h+4
    V=[(x,yy,-20) for x in xx]+[(x,yy,q) for x,q in zip(xx,hh)]; F=[(j,j+1,n+j+1,n+j) for j in range(n-1)]
    t=bpy.data.meshes.new('m'); t.from_pydata(V,[],F); mm=bpy.data.materials.new('m'); mm.use_nodes=True; nt=mm.node_tree; nt.nodes.clear(); e=nt.nodes.new('ShaderNodeEmission'); e.inputs[0].default_value=(*srgb(c),1); e.inputs[1].default_value=.85; O=nt.nodes.new('ShaderNodeOutputMaterial'); nt.links.new(e.outputs[0],O.inputs[0]); t.materials.append(mm); ob=bpy.data.objects.new('m',t); ob.visible_shadow=False; s.collection.objects.link(ob)
world_gradient(s,[(0,srgb('#dcecfa')),(.10,srgb('#b9d8f4')),(.35,srgb('#6fa9e2')),(.7,srgb('#2f6fc0')),(1,srgb('#1f56a6'))],1.15)
light(s,'SUN',(-30,18,9.5),(0,0,0),6.2,(1,.86,.68),.012)
cam(s,tuple(C),(.5,9,.75),30)
s.view_settings.look='AgX - Medium High Contrast'; s.view_settings.exposure=.35
s.render.filepath=out; bpy.ops.render.render(write_still=True)
