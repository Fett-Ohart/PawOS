from common import *
kind,sz,S,out=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]),sys.argv[4]
s=reset(sz,sz,S,True); s.view_settings.view_transform='Standard'
# paw as inflated heightfield relief built from the field
n=420; g=np.linspace(-1.05,1.05,n); X,Y=np.meshgrid(g,g); sd=paw_sdf(X,Y); d=np.clip(-sd,0,None); 
Z=.34*np.sqrt(np.clip(1-(1-np.clip(d/.24,0,1))**2,0,1))
def relief(X,Y,Z,mask,name):
    idx=-np.ones(X.shape,int); idx[mask]=np.arange(mask.sum()); V=np.stack([X[mask],Y[mask],Z[mask]],-1)
    q=np.stack([idx[:-1,:-1],idx[:-1,1:],idx[1:,1:],idx[1:,:-1]],-1).reshape(-1,4); q=q[(q>=0).all(1)]
    me=bpy.data.meshes.new(name); me.from_pydata(V.tolist(),[],q.tolist()); me.polygons.foreach_set('use_smooth',[True]*len(me.polygons)); o=bpy.data.objects.new(name,me); s.collection.objects.link(o)
    sm=o.modifiers.new('s','SMOOTH'); sm.iterations=6; return o
paw=relief(X,Y,Z,sd<.012,'paw'); paw.scale=(.72,.72,.72); paw.location=(0,-.03,.09)
def lathe(prof,name,seg=160):
    V=[];F=[]; m=len(prof)
    for j in range(seg):
        th=2*np.pi*j/seg
        for r,z in prof: V.append((r*np.cos(th),r*np.sin(th),z))
    for j in range(seg):
        for k in range(m-1): F.append((j*m+k,((j+1)%seg)*m+k,((j+1)%seg)*m+k+1,j*m+k+1))
    me=bpy.data.meshes.new(name); me.from_pydata(V,[],F); me.polygons.foreach_set('use_smooth',[True]*len(F)); o=bpy.data.objects.new(name,me); s.collection.objects.link(o); return o
arc=lambda c,r,a0,a1,z0,k=14:[(c+r*np.cos(a),z0+r*np.sin(a)) for a in np.linspace(a0,a1,k)]
ring=lathe([(1.0,-.1)]+arc(.93,.10,0,np.pi,.06)+[(.82,0)],'ring'); disc=lathe([(.84,.0),(.5,.05),(.001,.075)],'disc')
if kind=='copper':
    ring.data.materials.append(mat('c',Base_Color=(*srgb('#d98a4e'),1),Metallic=1,Roughness=.22)); disc.data.materials.append(mat('w',Base_Color=(*srgb('#5b2f1a'),1),Roughness=.3,Coat_Weight=1,Coat_Roughness=.06)); paw.data.materials.append(mat('p',Base_Color=(*srgb('#ffe9c8'),1),Roughness=.28,Coat_Weight=1,Coat_Roughness=.05))
if kind=='rune':
    ring.data.materials.append(mat('c',Base_Color=(*srgb('#6b5a86'),1),Metallic=1,Roughness=.2)); disc.data.materials.append(mat('w',Base_Color=(*srgb('#1d1230'),1),Roughness=.18,Coat_Weight=1,Coat_Roughness=.03)); paw.data.materials.append(mat('p',Base_Color=(*srgb('#3fe6cf'),1),Roughness=.18,Coat_Weight=1,Coat_Roughness=.03,Emission_Color=(*srgb('#2ce0c8'),1),Emission_Strength=.45))
if kind=='frost':
    ring.data.materials.append(mat('c',Base_Color=(*srgb('#dfe6ee'),1),Metallic=1,Roughness=.16)); disc.data.materials.append(mat('w',Base_Color=(*srgb('#1a5cb4'),1),Roughness=.2,Coat_Weight=1,Coat_Roughness=.03)); paw.data.materials.append(mat('p',Base_Color=(*srgb('#f6fbff'),1),Roughness=.2,Coat_Weight=1,Coat_Roughness=.03))
world_gradient(s,[(0,(.05,.05,.06)),(.45,(.15,.15,.18)),(.6,(.9,.92,1)),(1,(.75,.8,.9))],.75)
light(s,'AREA',(-1.6,2.4,3.2),(0,0,0),130,size=1.6); light(s,'AREA',(2.5,-1.5,2.2),(0,0,0),35,(1,.9,.8),1.5)
c=cam(s,(0,-.9,6.2),(0,0,.02),85); c.data.type='ORTHO'; c.data.ortho_scale=2.12
s.render.filepath=out; bpy.ops.render.render(write_still=True)
