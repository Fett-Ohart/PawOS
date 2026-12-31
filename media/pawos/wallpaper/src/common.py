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
def paw_sdf(x,y):
    "approx signed field: <0 inside"
    def ell(a):
        cx,cy,rx,ry,r=a; dx,dy=x-cx,y-cy; c,s=np.cos(-r),np.sin(-r); u=(c*dx-s*dy)/rx; v=(s*dx+c*dy)/ry
        return (np.sqrt(u*u+v*v)-1)*min(rx,ry)
    t=np.min([ell(a) for a in TOES],0); p=[ell(a) for a in PAD]; k=.10
    d=p[0]
    for q in p[1:]:
        h=np.clip(.5+.5*(d-q)/k,0,1); d=d*(1-h)+q*h-k*h*(1-h)
    return np.minimum(t,d)
