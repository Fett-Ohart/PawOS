# walnut wall with working gears, brass, teal light behind a paw window
import sys; sys.path.insert(0,'.'); from common import *
W,H,S=int(sys.argv[1]),int(sys.argv[2]),int(sys.argv[3]); s=reset(W,H,S); rng=np.random.default_rng(6); PI=math.pi
def wood(c1,c2,scale=1,rough=.38,along='X',coat=.35):
    m=bpy.data.materials.new('w'); m.use_nodes=True; n=m.node_tree.nodes; L=m.node_tree.links; b=n['Principled BSDF']; b.inputs['Roughness'].default_value=rough; b.inputs['Coat Weight'].default_value=coat; b.inputs['Coat Roughness'].default_value=.18
    tc=n.new('ShaderNodeTexCoord'); oi=n.new('ShaderNodeObjectInfo'); mp=n.new('ShaderNodeMapping'); mp.inputs['Scale'].default_value={'X':(.35*scale,6*scale,6*scale),'Z':(6*scale,6*scale,.35*scale)}[along]
    ad=n.new('ShaderNodeVectorMath'); ad.operation='ADD'; ml=n.new('ShaderNodeVectorMath'); ml.operation='SCALE'; ml.inputs['Scale'].default_value=37; cx=n.new('ShaderNodeCombineXYZ'); [L.new(oi.outputs['Random'],cx.inputs[i]) for i in range(3)]; L.new(cx.outputs[0],ml.inputs[0]); L.new(tc.outputs['Object'],mp.inputs[0]); L.new(mp.outputs[0],ad.inputs[0]); L.new(ml.outputs[0],ad.inputs[1])
    nz=n.new('ShaderNodeTexNoise'); nz.inputs['Scale'].default_value=1.1; nz.inputs['Detail'].default_value=9; nz.inputs['Distortion'].default_value=1.3; L.new(ad.outputs[0],nz.inputs['Vector'])
    wv=n.new('ShaderNodeTexNoise'); wv.inputs['Scale'].default_value=7; wv.inputs['Detail'].default_value=4; L.new(ad.outputs[0],wv.inputs['Vector'])
    mx=n.new('ShaderNodeMath'); mx.operation='MULTIPLY_ADD'; L.new(wv.outputs[0],mx.inputs[0]); mx.inputs[1].default_value=.35; L.new(nz.outputs[0],mx.inputs[2])
    r=n.new('ShaderNodeValToRGB'); r.color_ramp.elements[0].position=.47; r.color_ramp.elements[1].position=.86; r.color_ramp.elements[0].color=(*srgb(c1),1); r.color_ramp.elements[1].color=(*srgb(c2),1); L.new(mx.outputs[0],r.inputs[0]); L.new(r.outputs[0],b.inputs['Base Color'])
    bp=n.new('ShaderNodeBump'); bp.inputs['Strength'].default_value=.16; bp.inputs['Distance'].default_value=.02; L.new(mx.outputs[0],bp.inputs['Height']); L.new(bp.outputs[0],b.inputs['Normal']); return m
def metal(c,r=.26):
    m=mat('m',Base_Color=(*srgb(c),1),Metallic=1,Roughness=r); n=m.node_tree.nodes; L=m.node_tree.links; t=n.new('ShaderNodeTexNoise'); t.inputs['Scale'].default_value=3; t.inputs['Detail'].default_value=8; q=n.new('ShaderNodeMapRange'); q.inputs['To Min'].default_value=r*.7; q.inputs['To Max'].default_value=r*1.7; L.new(t.outputs[0],q.inputs['Value']); L.new(q.outputs[0],n['Principled BSDF'].inputs['Roughness']); return m
WAL=wood('#24120a','#6b3a1e'); WAL2=wood('#3a1d0e','#8f5229'); OAK=wood('#7a4620','#d79a55',1.3); BR=metal('#e0a848'); BR2=metal('#b87333',.3); IR=metal('#4a4550',.38)
def glow(c,e): m=mat('g',Base_Color=(*srgb(c),1)); b=m.node_tree.nodes['Principled BSDF']; b.inputs['Emission Color'].default_value=(*srgb(c),1); b.inputs['Emission Strength'].default_value=e; return m
TEAL=glow('#17d8c2',1.15)
def put(o,m,loc,b=.03,seg=4):
    o.location=loc; o.data.materials.append(m); d=o.modifiers.new('b','BEVEL'); d.width=b; d.segments=seg; d.limit_method='ANGLE'; d.angle_limit=.6
    return o
def box(sx,sy,sz,m,loc,b=.04): bpy.ops.mesh.primitive_cube_add(size=1); o=bpy.context.object; o.scale=(sx,sy,sz); bpy.ops.object.transform_apply(scale=True); return put(o,m,loc,b)
def cyl(r,h,m,loc,b=.03,rot=(PI/2,0,0)): bpy.ops.mesh.primitive_cylinder_add(vertices=128,radius=r,depth=h); o=bpy.context.object; o.rotation_euler=rot; put(o,m,loc,b); [setattr(p,'use_smooth',len(p.vertices)<5) for p in o.data.polygons]; return o
def tor(R,r,m,loc): bpy.ops.mesh.primitive_torus_add(major_radius=R,minor_radius=r,major_segments=160,minor_segments=28); o=bpy.context.object; o.rotation_euler=(PI/2,0,0); o.location=loc; o.data.materials.append(m); [setattr(p,'use_smooth',True) for p in o.data.polygons]; return o
def flat(outer,holes,th,m,loc,rot=0,b=.03):
    c=bpy.data.curves.new('c','CURVE'); c.dimensions='2D'; c.fill_mode='BOTH'; c.extrude=th/2; c.bevel_depth=b; c.bevel_resolution=3
    for ps in [outer]+holes: sp=c.splines.new('POLY'); sp.points.add(len(ps)-1); [setattr(sp.points[i],'co',(x,y,0,1)) for i,(x,y) in enumerate(ps)]; sp.use_cyclic_u=True
    o=bpy.data.objects.new('f',c); s.collection.objects.link(o); o.rotation_euler=(PI/2,rot,0); o.location=loc; c.materials.append(m); return o
circ=lambda r,n=96,cx=0,cy=0:[(cx+r*math.cos(2*PI*i/n),cy+r*math.sin(2*PI*i/n)) for i in range(n)]
MOD=.155
def gear(cx,cz,N,m,y=0,th=.22,rot=0,spokes=5,rim=.24,hub=BR,style='spoke'):
    R=N*MOD/2; o=[]
    for i in range(N):
        a=2*PI*i/N; p=2*PI/N
        for da,rr in((-.27,R-.09),(-.17,R+.075),(.17,R+.075),(.27,R-.09)): q=a+da*p; o.append((rr*math.cos(q),rr*math.sin(q)))
    holes=[]; ri=R-.09-rim; rh=max(.17,R*.24)
    if style=='spoke' and ri-rh>.16:
        for k in range(spokes):
            a0,a1=2*PI*(k)/spokes,2*PI*(k+1)/spokes; g=.085; h=[]
            for i in range(17): a=a0+math.asin(min(.9,g/ri))+(a1-a0-2*math.asin(min(.9,g/ri)))*i/16; h.append((ri*math.cos(a),ri*math.sin(a)))
            for i in range(17): e=math.asin(min(.9,g/rh)); a=a1-e-(a1-a0-2*e)*i/16; h.append((rh*math.cos(a),rh*math.sin(a)))
            holes.append(h)
    elif style=='holes':
        for k in range(spokes): a=2*PI*k/spokes; rm=(ri+rh)/2+.02; holes.append(circ((ri-rh)*.40,40,rm*math.cos(a),rm*math.sin(a)))
    flat(o,holes,th,m,(cx,y,cz),rot,.02); cyl(rh*.72,th+.16,hub,(cx,y-.04,cz),.03); cyl(rh*.34,th+.3,IR if hub is BR else BR,(cx,y-.05,cz),.02); return R
def mesh_to(x,z,Na,rota,Nb,ang):
    d=(Na+Nb)*MOD/2+.01; r=-(ang)*(1) ; phase=(ang+rota)*Na/Nb+ang+PI+PI/Nb; return x+d*math.cos(ang),z+d*math.sin(ang),phase
# wall of planks
z=-4.6; k=0
while z<4.8:
    h=rng.uniform(.62,.86); x=-9-rng.uniform(0,3)
    while x<9: L=rng.uniform(3.4,5.6); box(L-.02,.3,h-.02,WAL if rng.random()<.72 else WAL2,(x+L/2,1.0+rng.uniform(-.02,.02),z+h/2),.03); x+=L
    z+=h
# paw window: brass ring, dark glass, glowing paw
PX,PZ=2.95,1.95; tor(1.62,.13,BR,(PX,.72,PZ)); cyl(1.6,.12,IR,(PX,.84,PZ),.02); tor(1.40,.045,BR2,(PX,.74,PZ))
for i in range(12): a=2*PI*i/12+.13; bpy.ops.mesh.primitive_uv_sphere_add(radius=.055,location=(PX+1.62*math.cos(a),.585,PZ+1.62*math.sin(a))); bpy.context.object.data.materials.append(BR2)
PP=[]
for x,y_,rx,ry,r in TOES: PP.append([(x+rx*math.cos(t)*math.cos(-r)+ry*math.sin(t)*math.sin(-r), y_-rx*math.cos(t)*math.sin(-r)+ry*math.sin(t)*math.cos(-r)) for t in np.linspace(0,2*PI,60)[:-1]])
rr=np.linspace(0,1,2000); pad=[]
for t in np.linspace(0,2*PI,140)[:-1]:
    X_,Y_=rr*math.cos(t),-.35+rr*math.sin(t); TT=paw_sdf(X_,Y_)<0; k=np.argmax(~TT); pad.append((X_[k],Y_[k]))
for ps in PP+[pad]: flat([(a*1.18,b*1.18+.06) for a,b in ps],[],.06,TEAL,(PX,.74,PZ),0,.025)
l=bpy.data.lights.new('p','POINT'); l.energy=95; l.color=srgb('#2cf0d6'); l.shadow_soft_size=.7; o=bpy.data.objects.new('p',l); o.location=(PX,-.5,PZ); s.collection.objects.link(o)
# gear train: a wooden giant at the lower right, brass beside it
A=(5.75,-2.15,40,.03); gear(A[0],A[1],A[2],OAK,.42,.3,-A[3],7,.42,BR)
def chain(a,N,ang,m,y=.42,th=.22,**k): x,z_,ph=mesh_to(a[0],a[1],a[2],-a[3],N,ang); gear(x,z_,N,m,y,th,-ph,**k); return (x,z_,N,ph)
b=chain(A,17,2.9,BR,spokes=5,rim=.14,hub=BR2); c=chain(b,26,3.45,WAL2,spokes=6,rim=.26); d=chain(c,12,1.2,BR2,style='holes',spokes=5,rim=.10); e=chain(c,14,-2.95,BR,spokes=4,rim=.12,hub=BR2); f=chain(A,13,1.62,BR2,style='holes',spokes=6,rim=.11)
g2=chain(e,30,3.02,OAK,spokes=7,rim=.32); chain(g2,18,3.35,BR2,spokes=5,rim=.15)
# upper left cluster
A2=(-6.7,3.5,30,.0); gear(A2[0],A2[1],30,WAL2,.42,.26,0,6,.32); b2=chain(A2,13,-.75,BR,spokes=5,style='holes',rim=.11,hub=BR2); chain(b2,20,.75,BR2,spokes=5,rim=.18)
# brass pipe and gauge along the top right
cyl(.09,9,BR2,(3.0,.55,3.72),.0,(0,PI/2,0)); 
for x in(-.6,1.9,5.6): cyl(.14,.22,BR,(x,.55,3.72),.03,(0,PI/2,0)); box(.12,.3,.36,IR,(x+.35,.75,3.72),.03)
world_gradient(s,[(0,srgb('#1a0d08')),(.5,srgb('#3a2010')),(1,srgb('#ffd9a0'))],.35)
light(s,'AREA',(-6,-7,6.5),(0,.5,0),900,(1,.74,.44),3.2); light(s,'AREA',(7,-6,5),(4,.5,0),260,(1,.62,.34),2); light(s,'AREA',(-1,-9,-3),(0,1,0),120,(1,.82,.62),6)
cam(s,(0,-13.2,.0),(0,.6,0),34); s.view_settings.view_transform='AgX'; s.view_settings.look='AgX - Medium High Contrast'; s.view_settings.exposure=.5; s.render.filepath=sys.argv[4]; bpy.ops.render.render(write_still=True)
