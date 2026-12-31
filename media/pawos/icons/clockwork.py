#!/usr/bin/env python3
"""The Clockwork Workshop icons: carved wood, brass and glowing moonstone, for the look Clockwork Cabin.

    python3 clockwork.py [NAMES]     draws them in 3D into clockwork/ (Blender's bpy, a second or two each)

They have the names of the Paper Moon pictures in paper.py. make_icons.py --set builds the look's icon file.
"""
import bpy, numpy as np, math, sys
from mathutils import Vector
def reset(w,h,samples,transparent=False):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s=bpy.context.scene; s.render.engine='CYCLES'; s.cycles.device='CPU'
    s.cycles.samples=samples; s.cycles.use_denoising=True; s.cycles.denoiser='OPENIMAGEDENOISE'
    s.cycles.use_adaptive_sampling=True; s.cycles.adaptive_threshold=.03
    s.render.resolution_x=w; s.render.resolution_y=h; s.render.film_transparent=transparent
    s.render.image_settings.file_format='PNG'; s.view_settings.view_transform='AgX'
    s.world=bpy.data.worlds.new('w'); s.world.use_nodes=True
    return s
def cam(s,loc,target,lens=35):
    c=bpy.data.cameras.new('c'); o=bpy.data.objects.new('c',c); s.collection.objects.link(o)
    o.location=loc; o.rotation_euler=(Vector(target)-Vector(loc)).to_track_quat('-Z','Y').to_euler(); c.lens=lens; c.clip_end=5000; s.camera=o; return o
def light(s,kind,loc,target,energy,color=(1,1,1),size=1):
    l=bpy.data.lights.new('l',kind); l.energy=energy; l.color=color
    if kind=='AREA': l.size=size
    if kind=='SUN': l.angle=size
    o=bpy.data.objects.new('l',l); s.collection.objects.link(o); o.location=loc
    o.rotation_euler=(Vector(target)-Vector(loc)).to_track_quat('-Z','Y').to_euler(); return o
def mat(name,**kw):
    m=bpy.data.materials.new(name); m.use_nodes=True; b=m.node_tree.nodes['Principled BSDF']
    for k,v in kw.items(): b.inputs[k.replace('_',' ')].default_value=v
    return m
def world_gradient(s,stops,strength=1):
    nt=s.world.node_tree; n=nt.nodes; L=nt.links; bg=n.get('Background') or n.new('ShaderNodeBackground')
    out=n.get('World Output') or n.new('ShaderNodeOutputWorld'); L.new(bg.outputs[0],out.inputs[0])
    tc=n.new('ShaderNodeTexCoord'); sep=n.new('ShaderNodeSeparateXYZ'); r=n.new('ShaderNodeValToRGB')
    L.new(tc.outputs['Generated'],sep.inputs[0]); L.new(sep.outputs['Z'],r.inputs[0]); L.new(r.outputs[0],bg.inputs[0]); bg.inputs[1].default_value=strength
    e=r.color_ramp.elements
    while len(e)<len(stops): e.new(.5)
    for i,(p,c) in enumerate(stops): e[i].position=p; e[i].color=(*c,1)
def srgb(h):
    h=h.lstrip('#'); c=[int(h[i:i+2],16)/255 for i in (0,2,4)]
    return tuple(x/12.92 if x<=.04045 else ((x+.055)/1.055)**2.4 for x in c)
# paw: toes (x,y,rx,ry,rot) and pad blobs, unit ~ 1 radius
TOES=[(-.66,.20,.20,.29,.38),(-.25,.60,.215,.31,.12),(.25,.60,.215,.31,-.12),(.66,.20,.20,.29,-.38)]
PAD=[(0,-.20,.36,.34,0),(-.27,-.42,.27,.25,.3),(.27,-.42,.27,.25,-.3),(0,-.40,.36,.24,0)]
s=reset(320,320,40,True); s.view_settings.view_transform='Standard'
objs=[]
def M(c,r=.35,coat=0,metal=0,em=0,sheen=0,c2=None,wood=False):
    m=mat('m',Base_Color=(*srgb(c),1),Roughness=r,Coat_Weight=coat,Coat_Roughness=.08,Metallic=metal,Sheen_Weight=sheen)
    b=m.node_tree.nodes['Principled BSDF']
    if em: b.inputs['Emission Color'].default_value=(*srgb(c),1); b.inputs['Emission Strength'].default_value=em
    if wood:
        n=m.node_tree.nodes; L=m.node_tree.links; tc=n.new('ShaderNodeTexCoord'); mp=n.new('ShaderNodeMapping'); mp.inputs['Scale'].default_value=wood
        t=n.new('ShaderNodeTexNoise'); t.inputs['Scale'].default_value=2.2; t.inputs['Detail'].default_value=5; t.inputs['Distortion'].default_value=.8
        r_=n.new('ShaderNodeValToRGB'); e=r_.color_ramp.elements; e[0].position=.36; e[1].position=.62; e[0].color=(*srgb(c2),1); e[1].color=(*srgb(c),1)
        L.new(tc.outputs['Object'],mp.inputs[0]); L.new(mp.outputs[0],t.inputs['Vector']); L.new(t.outputs[0],r_.inputs[0]); L.new(r_.outputs[0],b.inputs['Base Color'])
        bp=n.new('ShaderNodeBump'); bp.inputs['Strength'].default_value=.25; bp.inputs['Distance'].default_value=.05; L.new(t.outputs[0],bp.inputs['Height']); L.new(bp.outputs[0],b.inputs['Normal'])
    return m
def grad(stops,em=.6,axis='Z'):
    "glowing gradient in object space, stops over -1..1"
    m=M('#000000',.25); n=m.node_tree.nodes; L=m.node_tree.links; b=n['Principled BSDF']
    tc=n.new('ShaderNodeTexCoord'); sp=n.new('ShaderNodeSeparateXYZ'); mr=n.new('ShaderNodeMapRange'); mr.inputs[1].default_value=-1; r=n.new('ShaderNodeValToRGB'); e=r.color_ramp.elements
    while len(e)<len(stops): e.new(.5)
    for i,(p,c) in enumerate(stops): e[i].position=p; e[i].color=(*srgb(c),1)
    L.new(tc.outputs['Object'],sp.inputs[0]); L.new(sp.outputs[axis],mr.inputs[0]); L.new(mr.outputs[0],r.inputs[0]); L.new(r.outputs[0],b.inputs['Base Color']); L.new(r.outputs[0],b.inputs['Emission Color']); b.inputs['Emission Strength'].default_value=em
    return m
def fin(o,m,rot=(0,0,0),loc=(0,0,0),smooth=True):
    o.location=loc; o.rotation_euler=rot; o.data.materials.clear(); o.data.materials.append(m)
    for p in o.data.polygons: p.use_smooth=smooth
    objs.append(o); return o
def box(sx,sy,sz,m,loc=(0,0,0),rot=(0,0,0),b=.08):
    bpy.ops.mesh.primitive_cube_add(size=1); o=bpy.context.object; o.scale=(sx,sy,sz); bpy.ops.object.transform_apply(scale=True)
    d=o.modifiers.new('b','BEVEL'); d.width=min(b,min(sx,sy,sz)*.49); d.segments=8; return fin(o,m,rot,loc)
def ball(sx,sy,sz,m,loc=(0,0,0),rot=(0,0,0)):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=64,ring_count=32,radius=1); o=bpy.context.object; o.scale=(sx,sy,sz); bpy.ops.object.transform_apply(scale=True); return fin(o,m,rot,loc)
def cyl(r,h,m,loc=(0,0,0),rot=(0,0,0),r2=None,b=.05,v=96):
    bpy.ops.mesh.primitive_cone_add(vertices=v,radius1=r,radius2=r if r2 is None else r2,depth=h); o=bpy.context.object
    d=o.modifiers.new('b','BEVEL'); d.width=b; d.segments=6; d.limit_method='ANGLE'; return fin(o,m,rot,loc)
def tor(R,r,m,loc=(0,0,0),rot=(0,0,0)):
    bpy.ops.mesh.primitive_torus_add(major_radius=R,minor_radius=r,major_segments=96,minor_segments=24); return fin(bpy.context.object,m,rot,loc)
FR=(math.pi/2,0,0)
def poly(pts,th,m,loc=(0,0,0),rot=(0,0,0),b=.04):
    n=len(pts); v=[(x,-th/2,z) for x,z in pts]+[(x,th/2,z) for x,z in pts]
    f=[tuple(range(n)),tuple(range(2*n-1,n-1,-1))]+[(i,i+n,(i+1)%n+n,(i+1)%n) for i in range(n)]
    me=bpy.data.meshes.new('p'); me.from_pydata(v,[],f); o=bpy.data.objects.new('p',me); s.collection.objects.link(o); bpy.ops.object.select_all(action='DESELECT'); bpy.context.view_layer.objects.active=o
    o.select_set(True); bpy.ops.object.mode_set(mode='EDIT'); bpy.ops.mesh.select_all(action='SELECT'); bpy.ops.mesh.normals_make_consistent(inside=False); bpy.ops.object.mode_set(mode='OBJECT')
    if b: d=o.modifiers.new('b','BEVEL'); d.width=b; d.segments=5; d.limit_method='ANGLE'; d.angle_limit=math.radians(50)
    o=fin(o,m,rot,loc,False); 
    w=o.modifiers.new('n','WEIGHTED_NORMAL') if 0 else None
    return o
def tube(pts,m,loc=(0,0,0),rot=(0,0,0),res=16):
    "pts: (x,y,z,radius)"
    c=bpy.data.curves.new('c','CURVE'); c.dimensions='3D'; c.bevel_depth=1; c.bevel_resolution=8; c.use_fill_caps=True; c.resolution_u=res
    sp=c.splines.new('NURBS'); sp.points.add(len(pts)-1); sp.use_endpoint_u=True; sp.order_u=4
    for p,q in zip(sp.points,pts): p.co=(*q[:3],1); p.radius=q[3]
    o=bpy.data.objects.new('c',c); s.collection.objects.link(o); bpy.ops.object.select_all(action='DESELECT'); o.select_set(True); bpy.context.view_layer.objects.active=o; bpy.ops.object.convert(target='MESH')
    return fin(bpy.context.object,m,rot,loc)
def arc(cx,cz,R,a0,a1,n=48): return [(cx+R*math.cos(math.radians(a0+(a1-a0)*i/n)),cz+R*math.sin(math.radians(a0+(a1-a0)*i/n))) for i in range(n+1)]
def crescent(k,m,loc,th=.1,open=35,b=.02,rot=0):
    "moon, horns to the upper right"
    o=arc(0,0,1,50,310); cx=.42; r=math.hypot(math.cos(math.radians(50))-cx,math.sin(math.radians(50))); a=math.degrees(math.atan2(math.sin(math.radians(50)),math.cos(math.radians(50))-cx))
    i=arc(cx,0,r,360-a,a)[1:-1]
    return poly([(x*k,z*k) for x,z in o+i],th,m,loc,(0,-math.radians(open)+rot,0),b)
def shield(k=1,w=1): 
    q=[(0,1.05),(.45*w,.93),(.92*w,.86)]+[(w*.92*(1-t**2.3)**.95,.25-1.45*t) for t in [i/16 for i in range(16)]]+[(0,-1.2)]
    return [(x*k,z*k) for x,z in q]+[(-x*k,z*k) for x,z in q[-2:0:-1]]
def render(path,flat=False,tilt=0,yaw=0,lens=None,warm=False,h=3.4):
    e=bpy.data.objects.new('e',None); s.collection.objects.link(e)
    for o in objs: o.parent=e
    e.rotation_euler=(0,0,yaw)
    cam(s,(0,-14,.6 if flat else h),(0,0,.0),128)
    light(s,'AREA',(-5,-7,8),(0,0,0),900,(1,.97,.93),4); light(s,'AREA',(6,-7,1),(0,0,0),230,(.8,.88,1),5); light(s,'AREA',(3,6,6),(0,0,0),900,(.9,.92,1),3)
    world_gradient(s,[(0,(.30,.30,.38)),(.5,(.55,.55,.62)),(1,(1,1,1))],.7)
    s.render.filepath=path; bpy.ops.render.render(write_still=True)
W=lambda ax='x',d=0:M(('#c47a3c','#8a4a22')[d],.42,.35,c2=('#8f4f22','#552810')[d],wood=dict(x=(.6,5,5),z=(5,5,.6))[ax])
BR=lambda:M('#ffc04d',.22,metal=1); BR2=lambda:M('#e08a4a',.25,metal=1)
MOON=lambda e=.7:grad([(0,'#0fb5b8'),(.45,'#39e6d2'),(1,'#d8fff2')],e)
DK=lambda:M('#2a1510',.5); CR=lambda:M('#fff0d2',.6)
def gear(R,n,th,m,loc,rot=0,hole=.3):
    p=[]
    for i in range(n):
        for f,r in((-.32,R*.8),(-.2,R),(.2,R),(.32,R*.8)): a=2*math.pi*(i+f)/n+rot; p.append((r*math.cos(a),r*math.sin(a)))
    poly(p,th,m,loc,b=.025); tor(R*.5,R*.07,m,(loc[0],loc[1]-th/2,loc[2]),FR); cyl(R*.2,th*1.6,M('#e08a4a',.25,metal=1),loc,FR,b=.03)
def rivet(x,y,z,r=.06): ball(r,r*.7,r,BR(),(x,y,z))
def key(loc,k=1,yaw=0,m=None):
    "wind-up key sticking out in +X"
    m=m or BR(); x,y,z=loc; cyl(.09*k,.5*k,m,(x+.2*k,y,z),(0,math.pi/2,0),b=.02)
    for q in(-1,1): tor(.2*k,.075*k,m,(x+.52*k,y,z+q*.21*k),FR)
def toe(x,z,rx,rz,a):
    o=cyl(1,.3,BR(),(x,-.1,z),(math.pi/2,0,0),b=.0); o.data.transform(__import__('mathutils').Matrix.Diagonal((rx*1.22,rz*1.18,1,1))); o.rotation_euler=(math.pi/2,-a,0)
    d=o.modifiers[0]; d.width=.07
    ball(rx,.18,rz,MOON(.55),(x,-.24,z),(0,-a,0))
def guard():
    poly([(x,z-.42) for x,z in shield(.80,1.12)],.34,BR(),b=.08); poly([(x,z-.40) for x,z in shield(.64,1.14)],.40,W('z'),(0,-.06,0),b=.04)
    crescent(.33,MOON(.8),(-.02,-.32,-.42),.12,30,b=.03)
    for a in((-.98,.52,.25,.36,.40),(-.36,.96,.27,.40,.12),(.36,.96,.27,.40,-.12),(.98,.52,.25,.36,-.40)): toe(*a)
def I_guard(): guard(); return dict(flat=True)
def I_guarddog():
    guard()
    for o in objs: o.location=[c*.84+d for c,d in zip(o.location,(-.32,0,.16))]; o.scale=(.84,)*3
    x,y,z=.80,-1.2,-.42; w=W('z'); w2=W('z',1)
    tube([(x+.02,y+.1,z-.68,.36),(x+.02,y+.05,z-.3,.35),(x,y,z+.1,.22)],w); ball(.38,.34,.33,w,(x,y-.1,z+.36)); ball(.2,.24,.15,CR(),(x,y-.38,z+.25)); ball(.09,.06,.065,DK(),(x,y-.62,z+.32))
    for q in(-1,1):
        ball(.12,.1,.28,w2,(x+q*.40,y-.1,z+.30),(0,q*-.2,0)); ball(.075,.05,.085,MOON(1),(x+q*.16,y-.41,z+.44))
        tube([(x+q*.17,y-.22,z-.3,.1),(x+q*.18,y-.28,z-.6,.09),(x+q*.18,y-.3,z-.8,.09)],w); ball(.13,.2,.1,w2,(x+q*.2,y-.34,z-.88))
    tor(.23,.055,BR(),(x,y-.02,z+.08),(.2,0,0)); key((x+.32,y+.15,z-.35),.72)
    return dict(flat=True)
def I_update():
    R=.93; p=[((R+.2)*math.cos(math.radians(a)),(R+.2)*math.sin(math.radians(a))) for a in range(75,361,5)]+[((R-.2)*math.cos(math.radians(a)),(R-.2)*math.sin(math.radians(a))) for a in range(360,74,-5)]
    poly(p,.26,MOON(.45),b=.06); poly([(R-.48,-.02+.02),(R+.48,0.02),(R,.62)][::-1],.28,MOON(.45),b=.06)
    cyl(.60,.2,W('x'),(0,.02,0),FR,b=.05); tor(.6,.07,BR(),(0,-.06,0),FR)
    for o in objs[:2]: o.scale.x=-1
    cyl(.14,.5,BR2(),(0,-.3,0),FR,b=.03); m=BR()
    for q in(-1,1): tor(.24,.09,m,(q*.27,-.5,q*.0),FR)
    ball(.14,.12,.14,m,(0,-.5,0)); return dict(flat=True)
def I_computer():
    box(2.6,.75,1.95,W('x'),(0,.15,.28),b=.22); box(2.2,.1,1.52,BR(),(0,-.24,.28),b=.2)
    box(1.98,.1,1.3,grad([(0,'#2b1a7a'),(.25,'#7a2fd0'),(.45,'#ff5aa5'),(.62,'#1fd9c8'),(1,'#0a2a6a')],.75),(0,-.28,.28),b=.16)
    poly([(-.97,-.62),(.97,-.62),(.97,-.28),(.72,-.05),(.5,-.3),(.3,-.0),(.05,-.33),(-.2,-.12),(-.42,-.36),(-.68,-.02),(-.97,-.3)],.03,M('#1a0d3a',.6),(0,-.345,.28),b=.004)
    crescent(.2,M('#fff3c8',.4,em=.9),(.5,-.35,.60),.03,30,b=.005)
    for x in(-1.12,1.12):
        for z in(-.5,1.06): rivet(x*1.05,-.24,z)
    box(.6,.5,.35,BR2(),(0,.15,-.8),b=.08); box(1.7,.95,.22,W('x',1),(0,.05,-1.02),b=.09); key((1.3,.15,.35),1.05)
    for o in objs: o.location.x-=.28
    return dict(yaw=-.14)
def I_folder():
    box(2.5,.16,1.7,W('x',1),(0,.28,.08),b=.1); box(1.0,.16,.5,W('x',1),(-.68,.28,.92),b=.1)
    box(2.1,.05,1.5,CR(),(.05,.13,.22),(0,.03,0),b=.02); box(2.1,.05,1.4,M('#ffe2ae',.6),(-.02,.05,.18),(0,-.02,0),b=.02)
    objs2=len(objs); a=-.16
    box(2.55,.2,1.5,W('x'),(0,-.2,-.1),(a,0,0),b=.1)
    for x in(-1,1):
        for z in(-1,1): poly([(x*1.31,z*.79),(x*.80,z*.79),(x*1.31,z*.28)],.27,BR(),(0,-.2,-.1),(a,0,0),b=.05)
    cyl(.40,.1,BR(),(0,-.33,-.1),(math.pi/2+a,0,0),b=.04); cyl(.31,.12,M('#2a1510',.4),(0,-.34,-.1),(math.pi/2+a,0,0),b=.03); crescent(.22,MOON(.9),(-.01,-.42,-.09),.06,30,b=.015)
    return dict(yaw=-.2)
def I_bin():
    n=18
    for i in range(n):
        a=2*math.pi*i/n; w=W('z',i%2) if 0 else W('z'); f=lambda r,t:(r*math.sin(t),-r*math.cos(t)); h=math.pi/n*.95
        v=[(*f(r,a+t),z) for r,z in((.80,-1.15),(1.03,.2)) for t in(-h,h)]+[(*f(r-.12,a+t),z) for r,z in((.80,-1.15),(1.03,.2)) for t in(-h,h)]
        me=bpy.data.meshes.new('v'); me.from_pydata(v,[],[(0,1,3,2),(4,6,7,5),(2,3,7,6),(0,4,5,1),(0,2,6,4),(1,5,7,3)]); o=bpy.data.objects.new('v',me); s.collection.objects.link(o); d=o.modifiers.new('b','BEVEL'); d.width=.03; d.segments=4; fin(o,w)
    for r,z in((.84,-.95),(1.0,-.02)): cyl(r+.035,.17,BR(),(0,0,z),r2=r+.065,b=.02)
    cyl(.93,.05,DK(),(0,0,.0))
    box(1.15,.05,1.25,CR(),(.05,.1,.82),(.0,.06,0),b=.02)
    for i in range(3): box(.7-.2*(i==2),.03,.06,M('#c9a878'),(.05-.1*(i==2),.06,1.2-.18*i),(0,.06,0),b=.01)
    gear(.52,10,.2,BR(),(-.5,-.28,.45),.1); gear(.52,10,.2,BR2(),(.5,-.28,.45),.42)
    return dict(h=3)
def I_control():
    poly([(-1.25,-1.05),(1.25,-1.05),(1.25,.95),(1.05,1.12),(-1.05,1.12),(-1.25,.95)],.5,W('x'),b=.12); 
    box(2.16,.1,1.8,BR(),(0,-.24,.03),b=.1); box(2.0,.12,1.64,W('x',1),(0,-.26,.03),b=.07)
    cyl(.44,.16,BR(),(-.48,-.36,.38),FR,b=.05); cyl(.36,.18,CR(),(-.48,-.37,.38),FR,b=.03)
    for i in range(7): t=math.radians(-105+35*i); box(.04,.02,.09,DK(),(-.48+.29*math.sin(t),-.47,.38+.29*math.cos(t)),(0,t,0),b=.004)
    box(.06,.04,.32,M('#e0303a',.4),(-.48+.07,-.49,.38+.09),(0,.65,0),b=.02); ball(.07,.05,.07,BR(),(-.48,-.5,.38))
    for x,c in((.32,'#ff4b6e'),(.72,'#ffc23a')): cyl(.17,.12,BR(),(x,-.36,.58),FR,b=.03); ball(.13,.12,.13,M(c,.12,1,em=.5),(x,-.42,.58))
    cyl(.17,.12,BR(),(.52,-.36,.2),FR,b=.03); ball(.13,.12,.13,MOON(.9),(.52,-.42,.2))
    for i,(x,h) in enumerate(((-.7,.1),(-.35,-.12),(0,.04))): box(.09,.04,.6,DK(),(x,-.33,-.46),b=.02); box(.27,.16,.15,BR(),(x,-.42,-.46+h),b=.05)
    cyl(.24,.12,BR(),(.58,-.36,-.55),FR,b=.04); tube([(.58,-.4,-.55,.06),(.66,-.7,-.35,.06),(.78,-.95,-.1,.055)],BR2()); ball(.17,.17,.17,M('#e0303a',.15,1),(.79,-.98,-.04))
    return dict(flat=True)
def I_overpaw():
    box(1.35,1.1,1.25,W('x'),(-.62,0,-.25),b=.12)
    for x in(-1.24,-.0): box(.12,1.16,1.3,BR(),(x,0,-.25),b=.04)
    box(1.6,1.3,.16,W('x',1),(-.62,0,-.95),b=.06); cyl(.34,.5,BR(),(-.62,0,.55),b=.04); cyl(.5,.12,BR(),(-.62,0,.86),r2=.2,b=.02)
    for x,z,rx,rz,r in TOES: ball(rx*.42,.06,rz*.42,MOON(1.2),(-.62+x*.42,-.56,-.24+z*.42),(0,-r,0))
    for x,z,rx,rz,r in PAD: ball(rx*.42,.06,rz*.42,MOON(1.2),(-.62+x*.42,-.56,-.24+z*.42))
    cyl(.36,.42,BR(),(.2,0,-.25),(0,math.pi/2,0),r2=.46,b=.03)
    C=['#ff3d6e','#ff9a2b','#ffe04a','#4fe08a','#25c9f0','#8a5bff']; n=len(C)
    for i,c in enumerate(C):
        a=lambda t:.36-.72*t; b=lambda t:1.02-2.04*t
        poly([(.45,-.25+a(i/n)),(1.75,-.0+b(i/n)),(1.75,-.0+b((i+1)/n)),(.45,-.25+a((i+1)/n))],.10,M(c,.4,em=.55),(0,.0,0),b=0)
    for o in objs: o.location.x-=.12
    return dict(yaw=-.1,h=2.4)

# ---- the rest of the set
EN = lambda c, em=0: M(c, .18, 1, em=em)   # enamel
RED, GOLD, TEAL, PINK, GREEN, BLUE = '#d8323c', '#ffc23a', '#12a79c', '#ff4b8e', '#43b26a', '#3f86e8'
INKM = lambda: M('#1c1230', .35, .6)
def fp(x, y, z, k, m=None, th=.05):
    m = m or MOON(1)
    for a, b, rx, rz, r in TOES: ball(rx*k, th, rz*k, m, (x+a*k, y, z+b*k), (0, -r, 0))
    for a, b, rx, rz, r in PAD: ball(rx*k, th, rz*k, m, (x+a*k, y, z+b*k))
def disc(r, y, m, x=0, z=0, th=.12, b=.04): return cyl(r, th, m, (x, y, z), FR, b=b)
def rod(x1, z1, x2, z2, r, m, y=0): return tube([(x1, y, z1, r), ((x1*2+x2)/3, y, (z1*2+z2)/3, r), ((x1+x2*2)/3, y, (z1+z2*2)/3, r), (x2, y, z2, r)], m)
def stroke(p, r, m, y=0): return tube([(x, y, z, r) for x, z in p], m)
def medal(m, r=1.14): disc(r, 0, BR(), th=.34, b=.09); disc(r-.13, -.05, m, th=.36, b=.05)
def screen(w, h, z=0, y=-.1):
    box(w, .06, h, grad([(0, '#2b1a7a'), (.3, '#7a2fd0'), (.5, '#ff5aa5'), (.68, '#1fd9c8'), (1, '#0a2a6a')], .75), (0, y, z), b=min(w, h)*.08)
    a, b = w/2, h/2
    poly([(-a*.98, -b*.96), (a*.98, -b*.96), (a*.98, -b*.4), (a*.6, 0), (a*.3, -b*.45), (0, -b*.02), (-a*.3, -b*.5), (-a*.65, -b*.05), (-a*.98, -b*.45)], .03, M('#1a0d3a', .6), (0, y-.04, z), b=.004)
    crescent(h*.16, M('#fff3c8', .4, em=.9), (w*.24, y-.045, z+h*.26), .03, 30, b=.005)
def sheetp(x=0, z=0, k=1, y=0, lines=4, c='#fff0d2'):
    m = M(c, .6)
    poly([(x+a*k, z+b*k) for a, b in ((-.85, -1.15), (.85, -1.15), (.85, .7), (.4, 1.15), (-.85, 1.15))], .10, m, (0, y, 0), b=.03)
    poly([(x+a*k, z+b*k) for a, b in ((.4, 1.15), (.4, .7), (.85, .7))], .12, BR(), (0, y-.03, 0), b=.02)
    for i in range(lines): box((1.2 if i < lines-1 else .75)*k, .03, .10*k, M('#a8703c', .6), (x-(0 if i < lines-1 else .22)*k, y-.06, z+(.42-.36*i)*k), b=.01)
def frame(w, h, d=.3, wood='x', t=.16):
    box(w, d, h, W(wood), b=.12); box(w-t*1.3, .08, h-t*1.3, BR(), (0, -d/2, 0), b=.08)
def I_open():
    box(2.5, .16, 1.7, W('x', 1), (0, .3, .1), b=.1); box(1.0, .16, .5, W('x', 1), (-.68, .3, .95), b=.1)
    for i in range(3): box(2.05, .05, 1.5, CR(), (-.05+.06*i, .2-.12*i, .42-.12*i), (-.05*i, 0, 0), b=.02)
    a = -.62; box(2.65, .18, 1.35, W('x'), (0, -.42, -.32), (a, 0, 0), b=.1)
    disc(.36, -.52, BR(), z=-.25).rotation_euler.x += a
    c = crescent(.24, MOON(.9), (0, -.58, -.2), .08, 30, b=.015); c.rotation_mode = 'YXZ'; c.rotation_euler.x += a
    return dict(yaw=-.2)
def I_empty():
    I_bin()
    for o in list(objs)[-19-17*0:]: pass
    # the same bucket with nothing in it
    for o in objs[21:]: o.hide_render = True
    return dict(h=4.4)
def I_drive():
    box(2.4, .8, 1.5, W('x'), b=.14); box(2.1, .06, 1.2, BR(), (0, -.41, 0), b=.08); box(2.0, .08, 1.1, W('x', 1), (0, -.42, 0), b=.06)
    for r, m in ((.5, BR()), (.42, CR()), (.30, M('#c47a3c', .4)), (.2, CR()), (.09, BR())): disc(r, -.47-.02*(.5-r), m, -.35, 0, b=.02)
    rod(.6, .32, -.1, .08, .05, BR(), -.56); ball(.11, .1, .11, BR(), (.62, -.55, .33)); ball(.1, .08, .1, MOON(1.3), (.7, -.48, -.33)); return dict(yaw=-.12)
def I_disc():
    disc(1.15, 0, BR(), b=.05); disc(1.08, -.02, M('#f4e6d8', .12, 1, .35), b=.03)
    for i, c in enumerate(('#ff3d6e', '#ffc23a', '#3ee0cf', '#8a5bff')):
        for q in (0, math.pi): a = .45+i*.2+q; poly([(.42*math.cos(a), .42*math.sin(a)), (1.04*math.cos(a), 1.04*math.sin(a)), (1.04*math.cos(a+.2), 1.04*math.sin(a+.2)), (.42*math.cos(a+.2), .42*math.sin(a+.2))], .02, M(c, .25, 1), (0, -.09, 0), b=0)
    disc(.40, -.06, W('x'), b=.03); disc(.2, -.12, BR(), b=.02); disc(.1, -.16, DK(), b=.01); return dict(flat=True)
def I_floppy():
    poly([(-1.1, -1.1), (1.1, -1.1), (1.1, .75), (.75, 1.1), (-1.1, 1.1)], .25, W('x'), b=.08); box(1.15, .12, .68, BR(), (-.05, -.12, .74), b=.04); box(.24, .14, .44, DK(), (.25, -.13, .74), b=.03)
    box(1.5, .08, 1.0, CR(), (0, -.12, -.5), b=.04); crescent(.3, W('x', 1), (0, -.18, -.5), .06, 30, b=.01); return dict(flat=True)
def I_card():
    box(.14, .3, 1.7, BR(), (-1.2, 0, 0), b=.04); box(2.2, .2, 1.1, W('x', 1), (.05, 0, .12), b=.07); box(1.1, .16, .24, BR(), (.1, 0, -.55), b=.03)
    disc(.46, -.12, BR(), -.4, .12); disc(.38, -.15, DK(), -.4, .12)
    for i in range(7): a = i*math.tau/7; ball(.15, .04, .075, MOON(.8), (-.4+.21*math.cos(a), -.23, .12+.21*math.sin(a)), (0, -a+.5, 0))
    disc(.08, -.26, BR(), -.4, .12); box(.6, .1, .6, BR(), (.62, -.13, .12), b=.05); crescent(.18, MOON(.9), (.62, -.2, .12), .05, 30, b=.01); return dict(flat=True)
def I_chip():
    for i in range(4):
        q = -.63+.42*i; box(.17, .16, 2.4, BR(), (q, 0, 0), b=.05); box(2.4, .16, .17, BR(), (0, 0, q), b=.05)
    box(1.85, .36, 1.85, W('x'), b=.12); box(1.3, .1, 1.3, BR(), (0, -.18, 0), b=.08); box(1.15, .1, 1.15, DK(), (0, -.21, 0), b=.06); fp(0, -.28, 0, .55); return dict(flat=True)
def I_web():
    m = M('#2f7fd0', .2, 1); n = m.node_tree.nodes; L = m.node_tree.links; t = n.new('ShaderNodeTexNoise'); t.inputs['Scale'].default_value = 1.3; r = n.new('ShaderNodeValToRGB'); e = r.color_ramp.elements
    e[0].position = .515; e[1].position = .53; e[0].color = (*srgb('#1a8fa0'), 1); e[1].color = (*srgb('#c47a3c'), 1); c = n.new('ShaderNodeTexCoord'); L.new(c.outputs['Object'], t.inputs['Vector']); L.new(t.outputs[0], r.inputs[0]); L.new(r.outputs[0], n['Principled BSDF'].inputs['Base Color'])
    ball(.82, .82, .82, m, (0, 0, .2)); tor(1.0, .06, BR(), (0, 0, .2), (math.pi/2, .45, 0)); 
    for q in (-1, 1): ball(.1, .1, .1, BR(), (q*.44, 0, .2+q*.9))
    cyl(.1, .3, BR(), (0, 0, -.88), b=.02); cyl(.6, .16, W('x'), (0, 0, -1.05), b=.05); return dict(h=1.6)
def I_net():
    stroke([(-.6, -.1), (-.6, -.8), (-.55, -.95), (.1, -.95)], .07, BR())
    for x, z in ((-.6, .5), (.55, -.45)):
        box(1.15, .3, .95, W('x'), (x, 0, z), b=.09); box(.92, .08, .7, BR(), (x, -.13, z), b=.05); box(.82, .08, .6, grad([(0, '#2b1a7a'), (.5, '#ff5aa5'), (1, '#1fd9c8')], .8), (x, -.15, z), b=.05); crescent(.15, M('#fff3c8', em=1), (x, -.21, z), .03, 30, b=.005); box(.6, .4, .1, BR(), (x, 0, z-.6), b=.03)
    gear(.36, 9, .14, BR(), (.62, 0, .65)); return dict(flat=True)
def I_plug():
    for x in (-.35, .35): box(.17, .17, .7, BR(), (x, 0, .85), b=.05)
    cyl(.62, .9, W('z'), (0, 0, .1), r2=.78, b=.08); cyl(.82, .16, BR(), (0, 0, .52), b=.04); cyl(.3, .3, BR(), (0, 0, -.48), r2=.5, b=.03); stroke([(0, -.6), (0, -1.1), (.5, -1.2), (.95, -1.05), (1.0, -.6)], .09, DK()); crescent(.24, MOON(1), (0, -.74, .08), .06, 30, b=.01); return dict(flat=True)
def wf(n):
    ball(.2, .2, .2, MOON(1) if n else BR2(), (0, 0, -.8))
    for i, R in enumerate((.65, 1.12, 1.6)):
        a = [math.pi/2+math.radians(d) for d in range(42, -43, -6)]; poly([(R*math.cos(q), R*math.sin(q)-.8) for q in a]+[((R-.26)*math.cos(q), (R-.26)*math.sin(q)-.8) for q in a[::-1]], .26, (BR() if n > i+1 else W('x', 1)), b=.05)
    return dict(flat=True)
def I_wifi(): return wf(4)
def I_bluetooth():
    ball(.72, .42, .62, M('#f2e4c8', .2, 1), (-.3, 0, .45))
    for q in (-1, 1): tube([(-.3+q*.34, 0, .3, .36), (-.3+q*.36, 0, -.3, .27), (-.3+q*.3, 0, -.95, .1)], M('#f2e4c8', .2, 1))
    cyl(.74, .2, BR(), (-.3, 0, .25), r2=.76, b=.04)
    for R in (.45, .8): stroke([(.35+R*math.cos(math.radians(d)), .3+R*math.sin(math.radians(d))) for d in range(-45, 46, 15)], .075, MOON(.8))
    return dict(flat=True)
def I_phone():
    poly([(-.95, -1.0), (.95, -1.0), (.62, .2), (-.62, .2)], .6, W('x'), b=.14); stroke([(-.95, .35), (-.8, .75), (0, .85), (.8, .75), (.95, .35)], .17, DK())
    for q in (-1, 1): ball(.32, .32, .22, BR(), (q*.95, 0, .38), (0, q*.4, 0))
    disc(.44, -.32, BR(), 0, -.42); disc(.36, -.36, CR(), 0, -.42)
    for i in range(8): a = i*math.tau/8; disc(.055, -.42, DK(), .25*math.cos(a), -.42+.25*math.sin(a), b=.01)
    disc(.12, -.42, MOON(.8), 0, -.42, b=.02); return dict(flat=True)
def I_mobile(): box(1.3, .25, 2.3, W('z'), b=.16); box(1.12, .08, 2.0, BR(), (0, -.11, 0), b=.1); screen(1.0, 1.6, .08, -.14); disc(.09, -.16, MOON(1), 0, -.88, b=.02); return dict(flat=True)
def I_mouse():
    ball(.76, .55, 1.0, W('z'), (0, 0, -.15)); tor(.74, .045, BR(), (0, -.05, .05), (.0, 0, 0)); cyl(.12, .3, BR(), (0, -.46, .45), (0, math.pi/2, 0), b=.03); stroke([(0, .8), (.05, 1.1), (.5, 1.15), (.9, 1.0)], .06, BR())
    for q in (-1, 1): ball(.24, .1, .24, BR(), (q*.52, .1, .72)); ball(.15, .1, .15, EN(PINK), (q*.52, .03, .72))
    return dict(flat=True)
def I_keyboard():
    box(2.5, .3, 1.35, W('x'), b=.12)
    for r in range(2):
        for i in range(6): disc(.155, -.2, BR(), -1.0+i*.4, .38-r*.4, b=.03); disc(.115, -.24, CR(), -1.0+i*.4, .38-r*.4, b=.02)
    box(1.3, .16, .24, BR(), (0, -.2, -.42), b=.06); disc(.155, -.2, BR(), -1.0, -.42); disc(.115, -.24, EN(RED), -1.0, -.42); disc(.155, -.2, BR(), 1.0, -.42); disc(.115, -.24, MOON(1), 1.0, -.42); return dict(flat=True)
def I_printer():
    box(1.35, .06, 1.2, CR(), (0, .15, .7), (-.08, 0, 0), b=.02); box(2.4, .9, 1.0, W('x'), b=.14); box(2.44, .94, .1, BR(), (0, 0, .28), b=.03); box(1.6, .1, .14, DK(), (0, -.44, -.08), b=.03)
    box(1.35, .06, .95, CR(), (0, -.62, -.52), (.22, 0, 0), b=.02); fp(0, -.72, -.62, .32, W('x', 1), .02); ball(.09, .07, .09, MOON(1.2), (.95, -.46, .08)); return dict(yaw=-.1)
def I_scanner():
    box(2.4, .9, .5, W('x'), (0, 0, -.55), b=.1); box(2.1, .08, .16, MOON(1), (0, -.46, -.42), b=.03); box(2.4, .14, 1.35, W('x', 1), (0, .42, .3), (-.3, 0, 0), b=.08); box(2.1, .05, 1.05, CR(), (0, .30, .28), (-.3, 0, 0), b=.04); box(2.44, .94, .08, BR(), (0, 0, -.72), b=.02); return dict(yaw=-.12)
def I_camera():
    box(.8, .5, .4, BR(), (0, 0, .8), b=.08); box(2.4, .6, 1.45, W('x'), b=.16); box(2.44, .64, .12, BR(), (0, 0, .5), b=.03); disc(.62, -.36, BR(), 0, -.12, .3); disc(.5, -.46, DK(), 0, -.12, .2); ball(.42, .16, .42, M('#155a78', .05, 1, em=.15), (0, -.55, -.12)); crescent(.22, MOON(.8), (-.05, -.73, -.1), .03, 30, b=.005); disc(.12, -.34, EN(RED), .95, .28); return dict(flat=True)
def I_webcam(): poly([(-.55, -1.2), (.55, -1.2), (.25, -.7), (-.25, -.7)], .5, W('x'), b=.06); ball(.95, .7, .95, BR(), (0, 0, .2)); disc(.66, -.6, W('x', 1), 0, .2, .3); disc(.5, -.72, DK(), 0, .2, .2); ball(.4, .14, .4, M('#155a78', .05, 1, em=.15), (0, -.8, .2)); crescent(.2, MOON(.8), (0, -.95, .2), .03, 30, b=.005); return dict(flat=True)
def horn(off=0):
    box(.6, .7, .75, W('x'), (-.9, 0, 0), b=.1); m = BR(); cyl(.22, 1.05, m, (-.15, 0, 0), (0, math.pi/2, 0), r2=1.0, b=.01); tor(1.0, .06, BR2(), (.38, 0, 0), (0, math.pi/2, 0)); 
    if not off:
        for R in (.5, .85): stroke([(.4+R*math.cos(math.radians(d)), R*math.sin(math.radians(d))) for d in range(-42, 43, 14)], .07, MOON(.9))
    return dict(yaw=.35, h=1.5)
def I_speaker(): return horn()
def I_mic(): cyl(.62, .16, W('x'), (0, 0, -1.08), b=.05); cyl(.08, .6, BR(), (0, 0, -.75), b=.01); stroke([(-.62, .3), (-.6, -.25), (0, -.52), (.6, -.25), (.62, .3)], .07, BR()); ball(.44, .44, .5, BR(), (0, 0, .65)); cyl(.44, .7, W('z'), (0, 0, .25), b=.1); cyl(.47, .1, BR(), (0, 0, .5), b=.02); [box(.7, .9, .04, DK(), (0, 0, z), b=.01) for z in (.72, .86, 1.0)]; return dict(flat=True)
def I_phones():
    stroke([(1.0*math.cos(math.radians(d)), .1+1.0*math.sin(math.radians(d))) for d in range(0, 181, 15)], .11, BR())
    for q in (-1, 1): ball(.34, .4, .54, W('z'), (q*1.0, 0, -.4)); ball(.2, .42, .42, DK(), (q*.74, 0, -.4)); disc(.17, -.42, BR(), q*1.0, -.4, .1); 
    return dict(flat=True)
def I_games():
    m = W('x'); box(2.1, .45, 1.0, m, (0, 0, .15), b=.2); ball(.46, .3, .78, m, (-.86, 0, -.22), (0, .35, 0)); ball(.46, .3, .78, m, (.86, 0, -.22), (0, -.35, 0)); disc(.36, -.24, BR(), -.64, .2); fp(-.64, -.33, .19, .3)
    for x, z, c in ((.64, .46, GOLD), (.64, -.02, GREEN), (.4, .22, PINK), (.88, .22, BLUE)): disc(.14, -.23, BR(), x, z, b=.03); ball(.1, .08, .1, EN(c, .3), (x, -.31, z))
    return dict(flat=True)
def bt(n):
    cyl(.38, .24, BR(), (0, 0, 1.1), b=.05); c = ('#ec3a5c', '#ec3a5c', '#ffb52e', '#43c27c', '#43c27c', '#43c27c')[n]; box(1.5, .6, 2.0, W('z'), (0, 0, -.05), b=.16); box(1.14, .12, 1.62, BR(), (0, -.28, -.05), b=.12); box(1.0, .12, 1.48, DK(), (0, -.31, -.05), b=.1)
    if n: h = 1.4*n/5; box(.92, .12, h, M(c, .15, 1, em=.8), (0, -.36, -.75+h/2), b=.07)
    else: rod(-.25, -.3, .25, .2, .07, EN(RED, .6), -.4); rod(.25, -.3, -.25, .2, .07, EN(RED, .6), -.4)
    for z in (.35, -.05, -.45): box(1.02, .05, .05, BR(), (0, -.44, z), b=.01) if n else 0
    return dict(flat=True)
def I_battery(): return bt(5)
def I_mine():
    for i in range(8): a = i*math.pi/4; cyl(.13, .4, BR(), (.95*math.cos(a), 0, .95*math.sin(a)), (0, math.pi/2-a, 0), r2=.05, b=.02)
    ball(.88, .88, .88, M('#3a3550', .25, .8, .5)); tor(.88, .06, BR(), (0, 0, 0), FR); disc(.34, -.84, BR(), th=.14); ball(.24, .12, .24, EN(RED, .6), (0, -.92, 0)); return dict(flat=True)
def I_blank(): sheetp(lines=0); crescent(.4, W('x'), (-.05, -.08, -.2), .05, 30, b=.01); return dict(flat=True)
def I_page(): sheetp(); return dict(flat=True)
def I_docs(): sheetp(.28, .2, .82, .15, 0, '#e8c896'); sheetp(-.2, -.12, .88); return dict(flat=True)
def I_copy(): return I_docs()
def I_notes():
    box(1.9, .2, 2.2, W('z', 1), (0, .08, -.05), b=.1); box(1.7, .12, 1.95, CR(), (0, -.05, -.08), b=.04)
    for i in range(4): box(1.2 if i < 3 else .7, .03, .08, M('#a8703c', .6), (0 if i < 3 else -.25, -.12, .4-.33*i), b=.01); tor(.13, .035, BR(), (-.6+.4*i, -.06, 1.02), (0, math.pi/2, 0))
    rod(.35, -.95, 1.05, .35, .08, BR(), -.25); ball(.05, .05, .09, DK(), (.32, -.25, -1.0)); return dict(flat=True)
def I_app(): box(2.4, .25, 2.0, W('x'), b=.12); box(2.15, .06, 1.75, BR(), (0, -.12, 0), b=.08); screen(2.0, 1.25, -.18, -.15); [disc(.09, -.17, m, -.9+i*.27, .68, b=.02) for i, m in enumerate((EN(RED), EN(GOLD), MOON(.9)))]; return dict(flat=True)
def I_cmd(): box(2.4, .3, 2.0, W('x'), b=.14); box(2.1, .06, 1.7, BR(), (0, -.14, 0), b=.1); box(1.96, .08, 1.56, INKM(), (0, -.16, 0), b=.1); stroke([(-.62, .42), (-.4, .24), (-.18, .06), (-.4, -.12), (-.62, -.3)], .075, MOON(1), -.24); box(.6, .06, .14, EN(GOLD, .8), (.4, -.24, -.32), b=.04); return dict(flat=True)
def I_programs():
    box(2.0, 1.2, 1.2, W('x'), (0, 0, -.45), b=.08); [box(.14, 1.26, 1.26, BR(), (q*.95, 0, -.45), b=.04) for q in (-1, 1)]; fp(0, -.63, -.42, .42); gear(.48, 9, .16, BR(), (-.5, 0, .45)); box(.7, .12, .85, EN(TEAL), (.15, .1, .55), (0, .15, 0), b=.08); crescent(.2, MOON(1), (.17, .02, .7), .04, 30, b=.01); cyl(.18, .8, BR2(), (.7, .05, .5), (0, .3, 0), b=.03); return dict(yaw=-.18)
def I_backup():
    ball(.86, .8, .95, W('z'), (0, 0, -.25)); ball(.12, .12, .16, DK(), (0, 0, -1.2)); ball(1.02, .95, .55, BR2(), (0, 0, .38)); tor(.98, .09, BR(), (0, 0, .2)); tube([(0, 0, .8, .09), (.02, 0, 1.0, .08), (.12, 0, 1.15, .08), (.2, 0, 1.22, .06)], W('z', 1)); crescent(.3, MOON(1), (-.02, -.82, -.35), .06, 30, b=.01); return dict(flat=True)
def I_archive(): box(1.9, .7, 2.0, W('x', 1), (0, 0, -.1), b=.2); poly([(-.98, 1.0), (.98, 1.0), (.98, .35), (.3, 0), (-.3, 0), (-.98, .35)], .8, W('x'), b=.08); stroke([(-.4, 1.0), (-.35, 1.3), (.35, 1.3), (.4, 1.0)], .07, BR()); box(.42, .16, .5, BR(), (0, -.44, .02), b=.06); disc(.09, -.53, DK(), 0, .02, b=.01); [rivet(q*.78, -.4, z) for q in (-1, 1) for z in (-.9, .75)]; return dict(flat=True)
def I_mail(): box(2.4, .2, 1.6, CR(), b=.08); rod(-1.1, -.7, 0, .1, .025, M('#a8703c'), -.11); rod(1.1, -.7, 0, .1, .025, M('#a8703c'), -.11); poly([(-1.14, .74), (1.14, .74), (.12, -.1), (-.12, -.1)], .09, M('#e8c896', .6), (0, -.13, 0), b=.04); disc(.32, -.2, EN(RED), 0, -.05, .16, .06); crescent(.17, BR(), (0, -.3, -.05), .04, 30, b=.01); return dict(flat=True)
def I_calc():
    box(1.75, .3, 2.35, W('z'), b=.14); box(1.4, .1, .48, BR(), (0, -.14, .75), b=.05); box(1.28, .1, .36, MOON(.7), (0, -.17, .75), b=.04)
    for i in range(3):
        for j in range(3): x, z = -.45+i*.45, .2-j*.45; disc(.18, -.15, BR(), x, z, b=.03); disc(.135, -.19, EN(RED) if i == j == 2 else EN(GOLD) if i == 2 else CR(), x, z, b=.02)
    return dict(flat=True)
def I_font():
    m = W('z'); poly([(-1.1, -1.05), (-.22, 1.1), (.22, 1.1), (1.1, -1.05), (.62, -1.05), (.42, -.5), (-.42, -.5), (-.62, -1.05)], .4, m, b=.07); poly([(-.25, -.1), (.25, -.1), (0, .58)], .44, DK(), b=.02); box(1.9, .1, .12, BR(), (0, -.22, -.3), b=.03).scale.x = .52; [box(.62, .5, .16, BR(), (q*.86, 0, -1.08), b=.05) for q in (-1, 1)]; return dict(flat=True)
def I_chart(): box(2.4, .7, .2, W('x'), (0, 0, -1.0), b=.06); [(cyl(.28, h, m, (x, 0, -.9+h/2), b=.05), cyl(.31, .1, BR(), (x, 0, -.9+h), b=.03)) for x, h, m in ((-.75, .8, EN(PINK)), (0, 1.3, EN(GOLD)), (.75, 1.95, EN(TEAL)))]; return dict(h=1.6)
def I_tasks(): box(2.4, .35, 1.75, W('x'), (0, 0, .15), b=.16); box(2.1, .06, 1.45, BR(), (0, -.17, .15), b=.1); box(1.96, .08, 1.3, INKM(), (0, -.19, .15), b=.1); stroke([(-.9, -.1), (-.6, .3), (-.45, .1), (-.2, .15), (0, .75), (.2, -.3), (.4, .2), (.65, .15), (.9, .5)], .055, MOON(1.2), -.27); box(1.2, .5, .18, BR(), (0, 0, -.95), b=.05); return dict(flat=True)
def I_defrag():
    box(2.3, .4, 2.3, W('x'), b=.16); box(2.0, .08, 2.0, BR(), (0, -.19, 0), b=.1); box(1.86, .1, 1.86, INKM(), (0, -.21, 0), b=.1)
    for i in range(8): box(.5, .16, .5, EN((TEAL, GOLD, PINK)[i // 3]), (-.58 + .58 * (i % 3), -.3, -.58 + .58 * (i // 3)), b=.07)
    box(.52, .18, .52, W('z'), (.64, -.42, .72), (0, .28, 0), b=.07); return dict(flat=True)
def I_clock(): medal(CR()); [box(.07, .04, .2, DK(), (.78*math.sin(a*math.pi/6), -.25, .78*math.cos(a*math.pi/6)), (0, a*math.pi/6, 0), b=.01) for a in range(12) if a % 3 == 0]; rod(0, 0, 0, .62, .06, DK(), -.3); rod(0, 0, .42, -.2, .06, EN(RED), -.33); disc(.11, -.34, BR(), b=.03); return dict(flat=True)
def I_cards(): box(1.35, .08, 1.9, W('z', 1), (-.42, .1, -.02), (0, -.24, 0), b=.04).data; crescent(.35, BR(), (-.5, .03, .1), .06, 30, b=.01); box(1.4, .08, 1.95, CR(), (.36, -.05, -.05), (0, .16, 0), b=.04); poly([(0, -.42), (.5, .12), (.42, .42), (.18, .46), (0, .28), (-.18, .46), (-.42, .42), (-.5, .12)], .08, EN(RED), (.36, -.12, -.05), (0, .16, 0), b=.03); return dict(flat=True)
def I_find(): rod(.5, -.5, 1.15, -1.15, .15, W('x')); rod(.42, -.42, .62, -.62, .18, BR()); tor(.76, .12, BR(), (-.25, 0, .25), FR); disc(.72, .03, grad([(0, '#7a2fd0'), (.4, '#ff5aa5'), (.65, '#1fd9c8'), (1, '#0a2a6a')], .7), -.25, .25, .06, .01); crescent(.26, M('#fff3c8', em=.9), (-.1, -.05, .4), .04, 30, b=.01); return dict(flat=True)
def bk(k=1, x=0, z=0):
    n = len(objs); box(2.4, .16, 1.65, W('x', 1), (0, .12, 0), b=.08); [box(1.1, .16, 1.5, CR(), (q*.57, -.02, .03), (0, 0, -q*.10), b=.05) for q in (-1, 1)]; [box(.7, .03, .08, M('#a8703c'), (-.58, -.13, .4-.27*i), b=.01) for i in range(4)]; crescent(.3, W('x'), (.56, -.14, .05), .05, 30, b=.01); box(.12, .1, 1.8, BR(), (0, -.05, 0), b=.03)
    for o in objs[n:]: o.location = [a*k+b for a, b in zip(o.location, (x, 0, z))]; o.scale = [a*k for a in o.scale]
def I_book(): bk(); return dict(flat=True)
def I_readaloud(): bk(.8, -.3, -.1); [stroke([(.6+R*math.cos(math.radians(d)), -.1+R*math.sin(math.radians(d))) for d in range(-42, 43, 14)], .06, BR()) for R in (.35, .62)]; return dict(flat=True)
def I_play(): box(2.45, .35, 1.8, W('x'), b=.2); box(2.2, .06, 1.55, BR(), (0, -.17, 0), b=.14); screen(2.05, 1.4, 0, -.2); disc(.52, -.3, BR(), b=.04); poly([(-.2, -.3), (.34, 0), (-.2, .3)], .12, EN(RED, .2), (0, -.4, 0), b=.04); return dict(flat=True)
def I_music():
    m = BR(); ball(.42, .26, .31, W('x'), (-.66, 0, -.75), (0, .3, 0)); ball(.42, .26, .31, W('x'), (.66, 0, -.52), (0, .3, 0)); cyl(.08, 1.5, m, (-.3, 0, .02), b=.02); cyl(.08, 1.5, m, (1.02, 0, .25), b=.02); poly([(-.38, .55), (1.1, .8), (1.1, 1.2), (-.38, .95)], .2, m, b=.04); return dict(flat=True)
def I_film():
    box(2.3, .25, 1.4, W('x'), (0, 0, -.35), b=.08); screen(1.95, 1.0, -.38, -.13); n = len(objs); box(2.35, .28, .36, CR(), (0, 0, .72), (0, -.2, 0), b=.05)
    for i in range(4): poly([(-.14, -.17), (.1, -.17), (.24, .17), (0, .17)], .31, DK(), (-.86+.56*i, 0, .72+.2*(-.86+.56*i)), (0, -.2, 0), b=0)
    rivet(-1.02, -.18, .42, .1); return dict(flat=True)
def I_pics(): box(2.0, .1, 1.6, M('#e8c896', .6), (.15, .2, .18), (0, .16, 0), b=.04); box(2.3, .2, 1.85, W('x'), (-.02, 0, -.05), (0, -.05, 0), b=.08); box(2.0, .06, 1.55, BR(), (-.02, -.1, -.05), (0, -.05, 0), b=.05); screen(1.85, 1.4, -.05, -.12); return dict(flat=True)
def I_brush(): cyl(.13, 1.6, W('z'), (.52, 0, .5), (0, .78, 0), r2=.09, b=.03); cyl(.2, .42, BR(), (-.2, 0, -.22), (0, .78, 0), b=.04); ball(.27, .24, .55, EN(PINK), (-.58, 0, -.6), (0, .78, 0)); ball(.17, .2, .25, MOON(.8), (-.85, -.04, -.86), (0, .78, 0)); return dict(flat=True)
def I_info(): medal(EN(BLUE)); ball(.16, .12, .16, CR(), (0, -.28, .5)); box(.27, .16, .85, CR(), (0, -.27, -.2), b=.08); return dict(flat=True)
def qm(k, z, m, y): stroke([(-.32*k, .3*k+z), (-.3*k, .62*k+z), (0, .72*k+z), (.34*k, .58*k+z), (.34*k, .22*k+z), (0, .06*k+z), (0, -.2*k+z)], .12*k, m, y); ball(.14*k, .1, .14*k, m, (0, y, -.52*k+z))
def I_ask(): medal(EN(TEAL)); qm(1, -.08, CR(), -.28); return dict(flat=True)
def I_help():
    tor(.24, .05, BR(), (0, 0, 1.08), FR); cyl(.75, .42, BR(), (0, 0, .78), r2=.18, b=.02, v=8); box(1.25, .8, 1.35, M('#ffd98a', .2, 1, em=.75), (0, 0, -.12), b=.06); [box(.13, .13, 1.4, W('z', 1), (q*.62, y, -.12), b=.03) for q in (-1, 1) for y in (-.4, .4)]; box(1.55, 1.0, .2, W('x'), (0, 0, -.92), b=.05); qm(.85, -.18, DK(), -.46); return dict(flat=True)
def I_warn(): t = lambda k, z=0: [(-1.15*k, -.95*k+z), (1.15*k, -.95*k+z), (1.2*k, -.78*k+z), (.14*k, 1.08*k+z), (-.14*k, 1.08*k+z), (-1.2*k, -.78*k+z)]; poly(t(1), .3, BR2(), b=.08); poly(t(.82, -.05), .36, EN(GOLD), b=.05); box(.24, .1, .8, DK(), (0, -.2, .08), b=.06); ball(.14, .08, .14, DK(), (0, -.2, -.56)); return dict(flat=True)
def I_stop(): medal(EN(RED)); rod(-.42, -.42, .42, .42, .13, CR(), -.28); rod(.42, -.42, -.42, .42, .13, CR(), -.28); return dict(flat=True)
def I_ok(): medal(EN(GREEN)); stroke([(-.52, 0), (-.35, -.2), (-.15, -.42), (.15, -.05), (.52, .42)], .13, CR(), -.28); return dict(flat=True)
def I_plus(): medal(EN(GREEN)); rod(-.58, 0, .58, 0, .13, CR(), -.28); rod(0, -.58, 0, .58, .13, CR(), -.28); return dict(flat=True)
def I_minus(): medal(EN(RED)); rod(-.58, 0, .58, 0, .13, CR(), -.28); return dict(flat=True)
def I_next(): medal(EN(TEAL)); rod(-.6, 0, .55, 0, .12, CR(), -.28); rod(.1, .48, .58, 0, .12, CR(), -.28); rod(.1, -.48, .58, 0, .12, CR(), -.28); return dict(flat=True)
def I_power(): medal(EN(RED)); stroke([(.5*math.cos(math.radians(d)), -.06+.5*math.sin(math.radians(d))) for d in range(125, 416, 14)], .1, CR(), -.28); rod(0, .1, 0, .66, .1, CR(), -.28); return dict(flat=True)
def heart(k): return [(0, -1.05*k)]+[(x*k, z*k) for x, z in ((.55, -.55), (1.02, .02), (1.13, .45), (.98, .82), (.62, .98), (.25, .88), (0, .58))]+[(-x*k, z*k) for x, z in ((.25, .88), (.62, .98), (.98, .82), (1.13, .45), (1.02, .02), (.55, -.55))]
def I_heart(): poly(heart(1), .4, BR(), b=.12); poly(heart(.84), .46, EN(PINK), b=.1); crescent(.32, CR(), (0, -.3, .12), .08, 30, b=.02); return dict(flat=True)
def I_key(): tor(.46, .14, BR(), (-.5, 0, .5), FR); crescent(.26, MOON(1), (-.5, -.05, .5), .1, 30, b=.02); rod(-.15, .15, .95, -.95, .11, BR()); rod(.55, -.55, .85, -.25, .1, BR()); rod(.82, -.82, 1.08, -.56, .1, BR()); return dict(flat=True)
def I_lock(): stroke([(-.48, .2), (-.48, .75), (0, 1.15), (.48, .75), (.48, .2)], .13, M('#b9b2c4', .2, metal=1)); box(1.75, .6, 1.35, W('x'), (0, 0, -.4), b=.14); box(1.8, .64, .16, BR(), (0, 0, .1), b=.04); box(1.8, .64, .16, BR(), (0, 0, -.9), b=.04); disc(.3, -.32, BR(), 0, -.38); disc(.1, -.39, DK(), 0, -.32, b=.01); box(.08, .1, .22, DK(), (0, -.38, -.46), b=.02); return dict(flat=True)
def I_moon(): medal(INKM()); crescent(.66, MOON(1), (-.05, -.28, -.02), .1, 30, b=.03); [ball(r, .05, r, EN(GOLD, .8), (x, -.27, z)) for x, z, r in ((.5, .45, .08), (.62, .05, .05), (.2, .66, .05))]; return dict(flat=True)
def I_gear(): gear(1.15, 10, .34, BR(), (0, 0, 0), .1); disc(.5, -.2, W('x', 1), b=.04); crescent(.32, MOON(1), (-.02, -.3, 0), .08, 30, b=.02); return dict(flat=True)
def I_access(): medal(EN(BLUE)); ball(.17, .12, .17, CR(), (0, -.3, .58)); m = CR(); rod(-.55, .24, .55, .24, .1, m, -.28); rod(0, .2, 0, -.18, .13, m, -.28); rod(0, -.15, -.3, -.68, .1, m, -.28); rod(0, -.15, .3, -.68, .1, m, -.28); return dict(flat=True)
def bot(x, y, z, k, w=0, eye=None):   # a wooden somebody, with a key in the back
    ball(.82*k, .5*k, .72*k, W('z', w), (x, y, z-.72*k)); cyl(.3*k, .18*k, BR(), (x, y, z-.08*k), b=.03); box(1.1*k, .8*k, .9*k, W('x', w), (x, y, z+.42*k), b=.3*k); box(.86*k, .1, .48*k, BR(), (x, y-.38*k, z+.45*k), b=.1); box(.76*k, .1, .38*k, INKM(), (x, y-.41*k, z+.45*k), b=.1)
    [ball(.1*k, .05, .1*k, eye or MOON(1.4), (x+q*.18*k, y-.47*k-.02, z+.46*k)) for q in (-1, 1)]; [poly([(-.16*k, 0), (.16*k, 0), (0, .34*k)], .14*k, BR(), (x+q*.38*k, y, z+.84*k), (0, q*.25, 0), b=.02) for q in (-1, 1)]; crescent(.17*k, BR(), (x, y-.5*k, z-.66*k), .05, 30, b=.01)
def I_user(): bot(0, 0, .1, 1.05); return dict(flat=True)
def I_users(): bot(.5, .5, .25, .8, 1, EN(GOLD, 1)); bot(-.35, -.2, -.02, .92); return dict(flat=True)
def I_shield(): poly(shield(1.12), .34, BR(), b=.08); poly(shield(.93), .42, W('z'), (0, -.03, 0), b=.04); crescent(.5, MOON(.9), (-.03, -.28, .02), .12, 30, b=.03); return dict(flat=True)
def I_paws():
    box(1.7, .8, 1.9, W('x', 1), (0, 0, -.15), b=.34); [box(.35, .5, .75, W('z'), (q*.98, 0, -.5), b=.12) for q in (-1, 1)]; ball(.88, .5, .62, W('x'), (0, -.04, .42)); stroke([(-.25, .95), (-.22, 1.22), (.22, 1.22), (.25, .95)], .07, BR()); box(1.15, .2, .75, W('x'), (0, -.4, -.6), b=.1); fp(0, -.53, -.6, .32); box(.22, .14, .4, BR(), (0, -.5, .0), b=.04); return dict(flat=True)
def I_house(): box(1.7, 1.0, 1.15, W('x'), (0, 0, -.55), b=.05); poly([(-1.2, 0), (1.2, 0), (0, 1.1)], 1.25, W('x', 1), b=.05); [rod(q*1.2, 0, 0, 1.13, .07, BR(), -.62) for q in (-1, 1)]; box(.45, .1, .75, W('z', 1), (-.1, -.5, -.75), b=.05); box(.34, .1, .34, M('#ffd98a', em=1), (.5, -.5, -.5), b=.03); crescent(.2, MOON(1), (0, -.68, .42), .05, 30, b=.01); return dict(flat=True)
def I_data(): [(cyl(.95, .5, W('x'), (0, 0, z), b=.08), cyl(.98, .09, BR(), (0, 0, z+.16), b=.03)) for z in (-.72, -.1, .52)]; return dict(h=4)
def I_forest(): [(cyl(.6*k, .8*k, EN(c), (x, y, z+.0), r2=.12*k, b=.03), cyl(.48*k, .75*k, EN(c), (x, y, z+.5*k), r2=.03, b=.03), cyl(.12*k, .4*k, W('z', 1), (x, y, z-.55*k), b=.02)) for x, y, z, k, c in ((-.6, .3, -.3, 1, '#0b7f86'), (.62, .3, -.25, 1.05, '#0b7f86'), (0, -.3, -.3, 1.4, TEAL))]; return dict(flat=True)
def I_rename(): box(2.5, .2, 1.0, CR(), b=.08); poly([(-.95, -.3), (-.7, .32), (-.56, .32), (-.31, -.3), (-.46, -.3), (-.52, -.13), (-.75, -.13), (-.81, -.3)], .08, W('x', 1), (0, -.13, 0), b=.01); box(.45, .04, .09, M('#a8703c'), (.05, -.12, -.24), b=.01); rod(.65, -.75, .65, .75, .06, BR(), -.18); [rod(.45, z, .85, z, .06, BR(), -.18) for z in (-.75, .75)]; return dict(flat=True)
def I_pointer(): poly([(-.75, 1.1), (.75, -.25), (.1, -.32), (.45, -1.0), (.1, -1.15), (-.24, -.45), (-.75, -.9)], .3, BR(), b=.07); poly([(-.58, .72), (.36, -.12), (-.14, -.18), (-.3, -.3), (-.58, -.52)], .36, W('z'), b=.04); return dict(flat=True)
def I_radar(): medal(INKM()); tor(.55, .02, MOON(.8), (0, -.25, 0), FR); poly([(0, 0)]+arc(0, 0, .85, 30, 90, 8), .06, MOON(.9), (0, -.24, 0), b=0); ball(.1, .05, .1, EN(GOLD, 1), (-.4, -.27, -.3)); return dict(flat=True)
def I_box(): box(1.5, .9, 2.4, W('z'), b=.14); disc(.34, -.46, BR(), 0, .62); disc(.24, -.52, DK(), 0, .62); disc(.56, -.46, BR(), 0, -.42); disc(.44, -.52, DK(), 0, -.42); crescent(.2, MOON(1), (0, -.62, -.42), .05, 30, b=.01); return dict(flat=True)
def I_linkmark(): box(1, .2, 1, CR(), b=.18); stroke([(-.25, -.28), (-.22, .08), (.0, .16), (.25, .16)], .07, W('x', 1), -.14); rod(.05, .34, .27, .16, .07, W('x', 1), -.14); rod(.05, -.02, .27, .16, .07, W('x', 1), -.14); return dict(flat=True)
for n_ in range(1, 6): globals()[f'I_battery~{n_}'] = lambda n_=n_: bt(n_)
for n_ in range(0, 5): globals()[f'I_wifi~{n_}'] = lambda n_=n_: wf(n_)
globals()['I_battery~0'] = lambda: bt(0); globals()['I_speaker~1'] = lambda: horn(1)

if __name__ == '__main__':
    only = sys.argv[1].split(',') if len(sys.argv) > 1 else None
    out = __import__('pathlib').Path(__file__).resolve().parent / 'clockwork'; out.mkdir(exist_ok=True)
    for k, f in [(k[2:], v) for k, v in list(globals().items()) if k.startswith('I_')]:
        if only and k not in only: continue
        for o in list(s.collection.objects): bpy.data.objects.remove(o)
        objs.clear(); render(f'{out}/{k}.png', **(f() or {}))
