"""Draws the PawOS icons in 3D with Blender: python3 render.py [name,name]  (pip install bpy, about a second each).

The pictures land in art/. make_icons.py turns them into .ico files. Everything here is drawn from scratch by Rune Paw.
"""
import math, sys
from pathlib import Path
import bpy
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
pal='moon'; only=sys.argv[1].split(',') if len(sys.argv)>1 else None
PAL={
'sun': dict(fold='#ffb81f',fold2='#ff9500',main='#1668e8',main2='#0a45b8',acc='#2fae2c',hot='#f2471d',paper='#ffffff',metal='#cfd9e6',dark='#1b2b47',scr='#2f9bff',r=.22,coat=1,metalic=0),
'toy':dict(fold='#f0a63c',fold2='#dc7a2a',main='#4f9d8e',main2='#2f7468',acc='#8aa83c',hot='#dd5236',paper='#fff6e2',metal='#eadbc0',dark='#4b3426',scr='#7cc7b8',r=.55,coat=.12,metalic=0),
'moon':dict(fold='#8a4fff',fold2='#5a26d6',main='#12c9bd',main2='#0a7f94',acc='#12c9bd',hot='#ff3d94',paper='#f3ecff',metal='#a99ad6',dark='#1a0f3a',scr='#22e6cf',gold='#ffc23d',r=.16,coat=1,metalic=0)}[pal]
FLAT=('keyboard','cmd','calc','battery','programs','access','key','mine','cards','radar','chart','card','plug','moon','page','blank','app','find','power','heart','disc','floppy','lock','font','net','phone','warn','stop','info','ask','plus','ok')
s=reset(320,320,40,True); s.view_settings.view_transform='Standard'
def M(c,r=None,em=0):
    c=PAL.get(c,c); m=mat('m',Base_Color=(*srgb(c),1),Roughness=PAL['r'] if r is None else r,Coat_Weight=PAL['coat'],Coat_Roughness=.08)
    if em: b=m.node_tree.nodes['Principled BSDF']; b.inputs['Emission Color'].default_value=(*srgb(c),1); b.inputs['Emission Strength'].default_value=em
    return m
objs=[]
def fin(o,m,rot=(0,0,0),loc=(0,0,0)):
    o.location=loc; o.rotation_euler=rot; o.data.materials.append(m)
    for p in o.data.polygons: p.use_smooth=True
    objs.append(o); return o
def box(sx,sy,sz,m,loc=(0,0,0),rot=(0,0,0),b=.08):
    bpy.ops.mesh.primitive_cube_add(size=1); o=bpy.context.object; o.scale=(sx,sy,sz); bpy.ops.object.transform_apply(scale=True)
    d=o.modifiers.new('b','BEVEL'); d.width=min(b,min(sx,sy,sz)*.49); d.segments=8; return fin(o,m,rot,loc)
def ball(sx,sy,sz,m,loc=(0,0,0),rot=(0,0,0)):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=64,ring_count=32,radius=1); o=bpy.context.object; o.scale=(sx,sy,sz); bpy.ops.object.transform_apply(scale=True); return fin(o,m,rot,loc)
def cyl(r,h,m,loc=(0,0,0),rot=(0,0,0),r2=None,b=.05):
    bpy.ops.mesh.primitive_cone_add(vertices=96,radius1=r,radius2=r if r2 is None else r2,depth=h); o=bpy.context.object
    d=o.modifiers.new('b','BEVEL'); d.width=b; d.segments=6; d.limit_method='ANGLE'; return fin(o,m,rot,loc)
def tor(R,r,m,loc=(0,0,0),rot=(0,0,0)):
    bpy.ops.mesh.primitive_torus_add(major_radius=R,minor_radius=r,major_segments=96,minor_segments=24); return fin(bpy.context.object,m,rot,loc)
def poly(pts,th,m,loc=(0,0,0),rot=(0,0,0),b=.04):
    "polygon in XZ facing -Y"
    n=len(pts); v=[(x,-th/2,z) for x,z in pts]+[(x,th/2,z) for x,z in pts]
    f=[tuple(range(n)),tuple(range(2*n-1,n-1,-1))]+[(i,i+n,(i+1)%n+n,(i+1)%n) for i in range(n)]
    me=bpy.data.meshes.new('p'); me.from_pydata(v,[],f); o=bpy.data.objects.new('p',me); s.collection.objects.link(o); bpy.context.view_layer.objects.active=o
    o.select_set(True); bpy.ops.object.mode_set(mode='EDIT'); bpy.ops.mesh.select_all(action='SELECT'); bpy.ops.mesh.normals_make_consistent(inside=False); bpy.ops.object.mode_set(mode='OBJECT')
    d=o.modifiers.new('b','BEVEL'); d.width=b; d.segments=5; d.limit_method='ANGLE'; return fin(o,m,rot,loc)
def paw(m,k,loc,th=.35):
    for x,z,rx,rz,r in TOES: ball(rx*k,th*k,rz*k,m,(loc[0]+x*k,loc[1],loc[2]+z*k),(0,-r if x<0 else -r,0))
    for x,z,rx,rz,r in PAD: ball(rx*k,th*k,rz*k,m,(loc[0]+x*k,loc[1],loc[2]+z*k))
def folder(front=True):
    box(2.3,.16,1.65,M('fold2'),(0,.25,.1),b=.12); box(.95,.16,.5,M('fold2'),(-.62,.25,.85),b=.12)
    box(1.95,.05,1.4,M('paper',.5),(.03,.12,.22),(0,.03,0),b=.03); box(2.4,.18,1.42,M('fold'),(0,-.16,-.1),(-.2,0,0),b=.14)
def I_folder(): folder()
def I_docs(): 
    folder(); box(1.05,.05,.5,M('paper',.5),(-.1,-.38,-.08),(-.2,0,0),b=.02)
    for i in range(2): box(.75-.25*i,.06,.06,M('main'),(-.12-.12*i,-.41-.04*(-i),.03-.18*i),(-.2,0,0),b=.02)
def I_paws(): folder(); paw(M('paper'),.42,(0,-.36,-.1),.3)
def I_computer():
    box(2.5,.26,1.65,M('metal' if pal!='moon' else 'dark'),(0,0,.35),b=.14); box(2.22,.05,1.38,M('scr',.15,.45),(0,-.13,.37),b=.06)
    ball(1.4,.02,.55,M('acc',.3,.3),(.35,-.15,-.12)) if 0 else None
    poly([(-1.09,-.28),(1.09,-.28),(1.09,.02),(.6,.2),(.1,.02),(-.4,.12),(-1.09,-.08)],.02,M('acc',.3,.35),(0,-.165,0),b=.005)
    cyl(.17,.5,M('metal'),(0,.05,-.65)); cyl(.75,.13,M('metal'),(0,.0,-.92),b=.05)
def I_pics():
    box(2.1,.1,1.6,M('paper'),(.15,.22,.2),(0,.16,0),b=.06); box(2.2,.12,1.7,M('paper'),(-.05,-.05,-.05),(0,-.07,0),b=.07)
    box(1.9,.05,1.38,M('scr',.3,.25),(-.05,-.12,-.05),(0,-.07,0),b=.03)
    poly([(-.95,-.62),(.86,-.74),(.9,-.2),(.45,.12),(.1,-.2),(-.35,.28),(-.92,-.18)],.05,M('acc'),(0,-.16,0),b=.02); ball(.2,.06,.2,M('fold',.3,.3),(.42,-.17,.33))
def I_music():
    m=M('hot'); ball(.42,.3,.33,m,(-.62,0,-.72),(0,.3,0)); ball(.42,.3,.33,m,(.7,0,-.5),(0,.3,0))
    cyl(.085,1.5,m,(-.27,0,.05)); cyl(.085,1.5,m,(1.04,0,.27)); poly([(-.355,.62),(1.125,.86),(1.125,1.25),(-.355,1.0)],.2,m)
def I_bin():
    m=M('metal'); o=cyl(.72,1.7,m,(0,0,-.1),r2=.98); tor(.98,.09,M('main'),(0,0,.75)); cyl(.9,.04,M('dark',.6),(0,0,.755)); paw(M('main'),.42,(0,-.85,-.15),.22)
    ball(.4,.36,.3,M('paper',.6),(-.25,.1,.85)); ball(.36,.36,.32,M('paper',.6),(.33,.2,.84))
def I_empty():
    m=M('metal'); cyl(.72,1.7,m,(0,0,-.1),r2=.98); tor(.98,.09,M('main'),(0,0,.75)); cyl(.9,.04,M('dark',.6),(0,0,.755)); paw(M('main'),.42,(0,-.85,-.15),.22)
def I_web():
    m=M('main'); b=m.node_tree.nodes['Principled BSDF']; n=m.node_tree.nodes; L=m.node_tree.links; t=n.new('ShaderNodeTexNoise'); t.inputs['Scale'].default_value=1.25; t.inputs['Detail'].default_value=3
    r=n.new('ShaderNodeValToRGB'); r.color_ramp.elements[0].position=.515; r.color_ramp.elements[1].position=.53; r.color_ramp.elements[0].color=(*srgb(PAL['scr' if pal!='moon' else 'main2']),1); r.color_ramp.elements[1].color=(*srgb(PAL['acc']),1)
    c=n.new('ShaderNodeTexCoord'); L.new(c.outputs['Object'],t.inputs['Vector']); L.new(t.outputs[0],r.inputs[0]); L.new(r.outputs[0],b.inputs['Base Color']); ball(1.05,1.05,1.05,m); tor(1.32,.07,M('fold' if pal!='moon' else 'hot'),(0,0,0),(.35,.45,0))
def I_mail():
    box(2.4,.22,1.6,M('paper'),(0,0,0),b=.1); poly([(-1.12,.74),(1.12,.74),(.12,-.12),(-.12,-.12)],.09,M('main'),(0,-.13,0),b=.04); ball(.27,.12,.27,M('hot'),(0,-.2,-.02))
def I_gear():
    m=M('metal'); tor(.62,.24,m,rot=(math.pi/2,0,0)); cyl(.72,.4,m,rot=(math.pi/2,0,0),b=.06)
    for i in range(8): a=i*math.pi/4; box(.4,.4,.5,m,(math.cos(a)*.92,0,math.sin(a)*.92),(0,-a+math.pi/2,0),b=.09)
    cyl(.4,.5,M('main'),rot=(math.pi/2,0,0),b=.08)
def I_games():
    m=M('main2' if pal=='moon' else 'main'); box(2.2,.5,1.0,m,(0,0,.15),b=.24); ball(.48,.32,.8,m,(-.88,0,-.25),(0,.35,0)); ball(.48,.32,.8,m,(.88,0,-.25),(0,-.35,0))
    box(.52,.14,.17,M('paper'),(-.68,-.27,.25),b=.05); box(.17,.14,.52,M('paper'),(-.68,-.27,.25),b=.05)
    for x,z,c in [(.68,.45,'fold'),(.68,.05,'acc' if pal!='moon' else 'paper'),(.48,.25,'hot'),(.88,.25,'paper')]: ball(.11,.08,.11,M(c),(x,-.27,z))
def I_drive():
    box(2.4,1.1,.6,M('metal'),(0,0,0),b=.14); box(1.2,.04,.08,M('dark'),(-.35,-.56,0),b=.02); ball(.08,.05,.08,M('acc',.3,1.5),(.85,-.56,0))
def I_notes():
    box(1.7,.16,2.1,M('main'),(0,.08,0),(0,.06,0),b=.09); box(1.55,.1,1.9,M('paper',.5),(0,-.05,-.04),(0,.06,0),b=.04)
    for i in range(4): box(1.1 if i<3 else .6,.03,.07,M('metal'),(-.02 if i<3 else -.27,-.11,.45-.32*i),(0,.06,0),b=.01)
    cyl(.11,1.7,M('fold'),(.65,-.3,-.15),(0,.6,0),b=.02); cyl(.11,.28,M('dark'),(.09,-.3,-.97),(0,.6+math.pi,0),r2=.01,b=.005)
def I_help(): ball(1.1,.5,1.1,M('main')); paw(M('paper'),.62,(0,-.42,0),.3)
def I_orb(): ball(1.15,.55,1.15,M({'sun':'acc','toy':'hot','moon':'hot'}[pal])); paw(M('paper',.25,.15),.72,(0,-.47,0),.3)
def I_speaker():
    box(1.5,1.1,2.4,M('dark'),(0,0,0),b=.2); cyl(.52,.12,M('metal'),(0,-.56,-.42),(math.pi/2,0,0)); ball(.4,.16,.4,M('main'),(0,-.62,-.42)); cyl(.3,.12,M('metal'),(0,-.56,.62),(math.pi/2,0,0)); ball(.2,.12,.2,M('hot'),(0,-.62,.62))
def I_phones():
    m=M('fold')
    bpy.ops.mesh.primitive_torus_add(major_radius=1.0,minor_radius=.12,major_segments=96,minor_segments=20); fin(bpy.context.object,m,(math.pi/2,0,0),(0,0,.1))
    for x in(-1,1): ball(.34,.42,.55,M('hot'),(x,0,-.35)); ball(.2,.46,.42,M('paper'),(x*.82,0,-.35))
    box(1.5,1,.9,M('fold'),(0,0,-1.4)); bpy.data.objects.remove(objs.pop())
def I_shield():
    p=[(0,-1.2),(.62,-.75),(.95,-.1),(.95,.8),(0,1.15),(-.95,.8),(-.95,-.1),(-.62,-.75)]; poly(p,.36,M('main'),b=.1); paw(M('paper'),.6,(0,-.22,.05),.25)
def I_update():
    ball(1.12,.5,1.12,M('hot')); poly([(-.2,-.68),(.2,-.68),(.2,.05),(.56,.05),(0,.72),(-.56,.05),(-.2,.05)],.2,M('paper'),(0,-.5,0),b=.05)
def I_backup():
    box(2.3,.9,1.7,M('fold'),(0,0,-.15),b=.16); box(2.4,1.0,.42,M('fold2'),(0,0,.72),b=.14); box(.55,.12,.5,M('hot'),(0,-.52,.5),b=.07); paw(M('paper'),.45,(0,-.5,-.38),.25)
def I_chip():
    for i in range(5):
        for a in(0,1): box(*((.16,.22,2.5) if a else (2.5,.22,.16)),M('metal'),((-.6+.3*i,0,0) if a else (0,0,-.6+.3*i)),b=.05)
    box(1.95,.4,1.95,M('dark'),b=.12); box(1.1,.12,1.1,M('main'),(0,-.22,0),b=.08); paw(M('paper'),.4,(0,-.31,0),.2)
def I_brush():
    cyl(.17,1.5,M('hot'),(.5,0,.6),(0,.75,0),r2=.12); cyl(.23,.42,M('metal'),(-.18,0,-.12),(0,.75,0)); ball(.3,.26,.58,M('main'),(-.55,0,-.52),(0,.75,0))
def I_users():
    ball(.42,.4,.42,M('hot'),(.45,.4,.62)); ball(.7,.42,.62,M('hot'),(.5,.4,-.35)); ball(.48,.46,.48,M('main'),(-.3,-.1,.5)); ball(.82,.5,.7,M('main'),(-.3,-.1,-.6))
def I_printer():
    box(1.5,.7,1.1,M('paper'),(0,.15,.75),(-.12,0,0),b=.03); box(2.4,1.3,1.0,M('metal'),b=.18); box(1.6,.5,.08,M('dark'),(0,-.55,-.05),b=.03); box(1.4,.9,.06,M('paper'),(0,-.85,-.3),(.25,0,0),b=.02); ball(.07,.05,.07,M('acc',.3,1.5),(.9,-.66,.25))
def I_clock():
    cyl(1.12,.4,M('fold'),rot=(math.pi/2,0,0),b=.1); cyl(.92,.42,M('paper'),rot=(math.pi/2,0,0),b=.04); box(.12,.08,.62,M('dark'),(0,-.26,.26),b=.03); box(.5,.08,.12,M('hot'),(.22,-.26,0),b=.03); ball(.1,.08,.1,M('dark'),(0,-.27,0))
def I_mic():
    ball(.48,.48,.75,M('hot'),(0,0,.5)); tor(.5,.07,M('metal'),(0,0,.35)); cyl(.1,.7,M('metal'),(0,0,-.55)); cyl(.62,.14,M('dark'),(0,0,-.95))
def I_mouse():
    ball(.72,.6,1.1,M('paper')); box(.07,.1,.55,M('dark'),(0,-.56,.45),(-.35,0,0),b=.03); ball(.13,.14,.24,M('hot'),(0,-.55,.45),(-.35,0,0))
def I_tasks():
    box(2.4,.26,1.9,M('dark'),b=.16)
    for i,(h,c) in enumerate([(.5,'main'),(.95,'main'),(.7,'hot'),(1.3,'main'),(1.05,'fold')]): box(.28,.16,h,M(c,.2,.25),(-.8+.4*i,-.18,-.7+h/2),b=.06)
def I_wifi():
    ball(.2,.2,.2,M('hot'),(0,0,-.8))
    for R in(.6,1.1,1.6):
        a=[math.pi/2+math.radians(d) for d in range(42,-43,-6)]; poly([(R*math.cos(q),R*math.sin(q)-.8) for q in a]+[((R-.24)*math.cos(q),(R-.24)*math.sin(q)-.8) for q in a[::-1]],.26,M('main'),b=.05)
def I_page():
    box(1.7,.12,2.2,M('paper'),(0,0,0),(0,.05,0),b=.07)
    for i in range(5): box(1.15 if i<4 else .6,.03,.08,M('metal' if i else 'fold'),(0 if i<4 else -.28,-.08,.68-.32*i),(0,.05,0),b=.01)
def I_blank(): box(1.7,.12,2.2,M('paper'),(0,0,0),(0,.05,0),b=.07); box(1.1,.03,.16,M('fold'),(0,-.08,.78),(0,.05,0),b=.02)
def I_app():
    box(2.3,.2,1.8,M('dark'),b=.16); box(2.1,.06,1.2,M('paper'),(0,-.1,-.18),b=.05); box(2.1,.06,.26,M('fold'),(0,-.1,.66),b=.05); ball(.08,.05,.08,M('hot',.3,.4),(.85,-.16,.66))
    paw(M('main'),.42,(0,-.15,-.13),.2)
def I_open():
    box(2.3,.16,1.65,M('fold2'),(0,.35,.15),b=.12); box(.95,.16,.5,M('fold2'),(-.62,.35,.9),b=.12)
    box(1.95,.05,1.4,M('paper',.5),(.03,.15,.35),(0,.03,0),b=.03); box(2.5,.18,1.3,M('fold'),(.05,-.45,-.2),(-.75,0,0),b=.14)
def I_find():
    tor(.72,.16,M('fold'),(-.25,0,.3),(math.pi/2,0,0)); ball(.64,.1,.64,M('scr',.1,.25),(-.25,0,.3)); cyl(.17,1.05,M('hot'),(.68,0,-.63),(0,-math.pi/4,0)); ball(.2,.02,.12,M('paper',.2,.5),(-.45,-.1,.58),(0,-.6,0))
def I_power():
    cyl(1.15,.4,M('hot'),rot=(math.pi/2,0,0),b=.12)
    a=[math.radians(d) for d in range(130,411,8)]; poly([(.6*math.cos(q),.6*math.sin(q)-.05) for q in a]+[(.4*math.cos(q),.4*math.sin(q)-.05) for q in a[::-1]],.14,M('paper'),(0,-.24,0),b=.03); box(.2,.14,.75,M('paper'),(0,-.24,.45),b=.05)
def I_heart():
    p=[]
    for d in range(0,360,8): t=math.radians(d); p.append((.068*16*math.sin(t)**3,.068*(13*math.cos(t)-5*math.cos(2*t)-2*math.cos(3*t)-math.cos(4*t))+.1))
    poly(p[::-1],.7,M('hot'),b=.24)
def I_disc():
    cyl(1.15,.08,M('metal',.12),rot=(math.pi/2,0,0),b=.03); cyl(.95,.09,M('fold',.1),rot=(math.pi/2,0,0),b=.02); cyl(.78,.1,M('metal',.12),rot=(math.pi/2,0,0),b=.02); cyl(.42,.12,M('main'),rot=(math.pi/2,0,0),b=.03); cyl(.15,.16,M('dark'),rot=(math.pi/2,0,0),b=.02)
def I_floppy(): box(2,.22,2,M('fold'),b=.12); box(1.4,.06,.95,M('paper'),(0,-.12,-.4),b=.03); box(1.0,.08,.66,M('metal'),(.05,-.12,.62),b=.03); box(.24,.1,.44,M('dark'),(.3,-.13,.62),b=.02)
def I_lock(): tor(.55,.15,M('metal'),(0,0,.35),(math.pi/2,0,0)); box(1.7,.7,1.3,M('main'),(0,-.05,-.4),b=.18); paw(M('paper'),.42,(0,-.42,-.36),.25)
def I_font(): box(2.1,.16,2.1,M('paper'),b=.12); poly([(-.72,-.7),(-.4,-.7),(-.24,-.28),(.24,-.28),(.4,-.7),(.72,-.7),(.18,.75),(-.18,.75)],.12,M('fold'),(0,-.12,0),b=.03); poly([(-.15,-.03),(.15,-.03),(0,.42)],.1,M('paper'),(0,-.15,0),b=.01)
def I_net():
    for x,z in((-.55,.35),(.6,-.3)):
        box(1.35,.2,.95,M('dark'),(x,x*.1,z),b=.09); box(1.17,.04,.77,M('scr',.15,.45),(x,x*.1-.1,z),b=.04); cyl(.35,.09,M('metal'),(x,x*.1,z-.68)); cyl(.09,.3,M('metal'),(x,x*.1,z-.55))
def I_phone(): box(1.1,.24,2.1,M('dark'),(0,0,0),(0,.12,0),b=.2); box(.94,.05,1.7,M('scr',.15,.4),(0,-.12,0),(0,.12,0),b=.1)
def I_camera(): box(2.3,.7,1.4,M('dark'),(0,0,-.1),b=.2); box(.8,.6,.4,M('metal'),(0,0,.68),b=.1); cyl(.55,.4,M('metal'),(0,-.45,-.1),(math.pi/2,0,0)); ball(.42,.18,.42,M('scr',.1,.3),(0,-.62,-.1)); ball(.1,.08,.1,M('hot',.3,.6),(.85,-.36,.35))
def I_film(): box(2.3,.2,1.5,M('dark'),(0,0,-.25),b=.08); box(2.3,.22,.34,M('paper'),(0,0,.82),(0,-.16,0),b=.05); poly([(-.35,-.5),(.5,-.0),(-.35,.5)],.1,M('hot'),(0,-.14,-.25),b=.05)
def I_warn(): poly([(-1.2,-.95),(1.2,-.95),(0,1.15)],.4,M('gold'),b=.2); box(.24,.14,.72,M('dark'),(0,-.24,.05),b=.08); ball(.15,.09,.15,M('dark'),(0,-.24,-.6))
def I_stop():
    cyl(1.15,.4,M('hot'),rot=(math.pi/2,0,0),b=.12)
    for a in(1,-1): box(.27,.14,1.25,M('paper'),(0,-.24-.01*a,0),(0,a*math.pi/4,0),b=.06)
def I_info(): cyl(1.15,.4,M('main'),rot=(math.pi/2,0,0),b=.12); box(.28,.14,.8,M('paper'),(0,-.24,-.22),b=.08); ball(.18,.1,.18,M('paper'),(0,-.24,.5))
def I_ask():
    cyl(1.15,.4,M('fold'),rot=(math.pi/2,0,0),b=.12); m=M('paper')
    a=[math.radians(d) for d in range(180,-91,-9)]; poly([(.45*math.cos(q),.45*math.sin(q)+.28) for q in a]+[(.2*math.cos(q),.2*math.sin(q)+.28) for q in a[::-1]],.14,m,(0,-.24,0),b=.04); box(.24,.14,.35,m,(.0,-.24,-.28),b=.05); ball(.15,.1,.15,m,(0,-.24,-.68))
def I_plus(): ball(1.1,.5,1.1,M('main')); box(1.2,.2,.32,M('paper'),(0,-.47,0),b=.08); box(.32,.22,1.2,M('paper'),(0,-.47,0),b=.08)
def I_ok(): ball(1.1,.5,1.1,M('main')); poly([(-.65,.02),(-.42,.25),(-.12,-.08),(.45,.55),(.68,.32),(-.12,-.55)],.2,M('paper'),(0,-.47,0),b=.05)
def I_keyboard():
    box(2.5,.3,1.3,M('metal'),(0,0,0),b=.12)
    for r in range(3):
        for c in range(6): box(.29,.14,.26,M('hot' if (r,c)==(0,0) else 'paper'),(-.95+.38*c,-.17,.36-.34*r),b=.05)
def I_cmd():
    box(2.4,.24,1.9,M('dark'),b=.16); poly([(-.8,.5),(-.6,.65),(-.05,.15),(-.6,-.35),(-.8,-.2),(-.4,.15)],.1,M('main',.2,.4),(0,-.14,0),b=.02); box(.75,.1,.16,M('main',.2,.4),(.45,-.14,-.35),b=.03)
def I_calc():
    box(1.6,.3,2.2,M('fold'),b=.16); box(1.25,.08,.5,M('scr',.15,.4),(0,-.15,.68),b=.04)
    for r in range(3):
        for c in range(3): box(.32,.16,.3,M('hot' if (r,c)==(2,2) else 'paper'),(-.45+.45*c,-.17,.1-.43*r),b=.07)
def I_battery(): box(1.2,.7,1.9,M('metal'),(0,0,-.1),b=.2); box(.5,.4,.25,M('dark'),(0,0,.95),b=.06); poly([(.12,.6),(-.42,-.2),(-.05,-.2),(-.15,-.85),(.42,.0),(.05,.0)],.12,M('main',.2,.3),(0,-.4,0),b=.03)
def I_programs(): box(1.5,.5,2.0,M('fold'),(-.25,.1,.1),b=.08); paw(M('paper'),.5,(-.25,-.17,.3),.2); cyl(.72,.07,M('metal',.12),(.5,-.4,-.5),(math.pi/2,0,0),b=.02); cyl(.3,.09,M('main'),(.5,-.4,-.5),(math.pi/2,0,0),b=.02); cyl(.1,.12,M('dark'),(.5,-.4,-.5),(math.pi/2,0,0),b=.01)
def I_access():
    cyl(1.15,.4,M('main'),rot=(math.pi/2,0,0),b=.12); m=M('paper'); ball(.17,.12,.17,m,(0,-.25,.68)); box(1.2,.14,.17,m,(0,-.24,.33),b=.06); box(.34,.14,.6,m,(0,-.25,.1),b=.08)
    for a in(1,-1): box(.18,.14,.72,m,(a*.17,-.24,-.42),(0,-a*.25,0),b=.06)
def I_key(): m=M('gold'); tor(.42,.15,m,(-.55,0,.5),(math.pi/2,0,0)); box(1.5,.24,.24,m,(.33,0,-.38),(0,math.pi/4,0),b=.06); box(.2,.22,.42,m,(.36,0,-.85),(0,math.pi/4,0),b=.05); box(.2,.22,.36,m,(.02,0,-.5),(0,math.pi/4,0),b=.05)
def I_mine():
    ball(.8,.8,.8,M('dark'))
    for i in range(8): a=i*math.pi/4; cyl(.1,.35,M('metal'),(math.cos(a)*.92,0,math.sin(a)*.92),(0,-a+math.pi/2,0),b=.03)
    paw(M('hot'),.5,(0,-.72,0),.3)
def I_cards():
    box(1.35,.08,1.9,M('hot'),(.35,.15,.05),(0,.25,0),b=.1); box(1.35,.08,1.9,M('paper'),(-.25,-.05,-.05),(0,-.12,0),b=.1); paw(M('fold'),.45,(-.25,-.12,-.05),.15)
def I_radar(): box(2.3,.2,1.9,M('paper'),b=.12); cyl(.75,.1,M('scr',.15,.3),(0,-.1,0),(math.pi/2,0,0)); poly([(0,0),(.75,0),(.65,.38),(.38,.65),(0,.75)],.14,M('hot'),(0,-.13,0),b=.02)
def I_chart(): cyl(1.1,.35,M('main'),rot=(math.pi/2,0,0),b=.08); poly([(0,0)]+[(1.12*math.cos(math.radians(d)),1.12*math.sin(math.radians(d))) for d in range(0,91,6)],.5,M('hot'),(.06,-.06,.06),b=.04)
def I_card(): box(2.4,.16,1.2,M('main2'),(0,0,.1),b=.08); box(.7,.12,.6,M('dark'),(-.45,-.12,.15),b=.05); box(.45,.12,.4,M('dark'),(.5,-.12,.2),b=.05); box(1.6,.12,.25,M('gold'),(-.1,0,-.6),b=.03)
def I_plug(): box(1.0,.5,1.1,M('dark'),(0,0,-.05),b=.14); box(.75,.36,.65,M('metal'),(0,0,.78),b=.05); cyl(.13,.8,M('main'),(0,0,-.85)); paw(M('main'),.35,(0,-.27,-.05),.15)
def I_moon():
    a=[math.radians(d) for d in range(70,291,8)]; p=[(1.05*math.cos(q),1.05*math.sin(q)) for q in a]
    a=[math.radians(d) for d in range(262,97,-8)]; p+=[(.5+.93*math.cos(q),.93*math.sin(q)) for q in a]; poly(p,.4,M('gold'),(.2,0,0),b=.04)
def I_user(): box(2.3,.3,2.3,M('fold' if pal!='moon' else 'main2'),b=.3); paw(M('paper'),.85,(0,-.18,0),.25)
for k,f in [(k[2:],v) for k,v in list(globals().items()) if k.startswith('I_')]:
    if only and k not in only: continue
    for o in list(s.collection.objects): bpy.data.objects.remove(o)
    objs.clear(); f(); flat=k in(*FLAT,'orb','user','help','shield','update','phones','clock','wifi','chip')
    e=bpy.data.objects.new('e',None); s.collection.objects.link(e)
    for o in objs: o.parent=e
    e.rotation_euler=(0,0,0 if flat else -.36)
    cam(s,(0,-14,.0 if flat else 4.2),(0,0,.02),188 if flat else 166)
    light(s,'AREA',(-5,-6,8),(0,0,0),900,(1,.98,.95),4); light(s,'AREA',(6,-7,1),(0,0,0),260,(.85,.92,1),5); light(s,'AREA',(2,6,6),(0,0,0),700,(1,1,1),3)
    world_gradient(s,[(0,(.35,.37,.42)),(1,(1,1,1))],.75)
    s.render.filepath=str(Path(__file__).parent/'art'/f'{k}.png'); bpy.ops.render.render(write_still=True)
