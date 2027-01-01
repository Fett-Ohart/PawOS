#!/usr/bin/env python3
# callconv.py MESA : writes VKAPI_CALL in front of ANV's Vulkan functions. Only 32-bit Windows programs need it: Vulkan's
# functions tidy up their arguments themselves there (stdcall). Linux has no such difference, so Intel's files don't say it.
# Safe to run twice.
import re, sys, glob
m = sys.argv[1]
names = set(re.findall(r'<name>vk(\w+)</name>', open(m + '/src/vulkan/registry/vk.xml').read())) | set(re.findall(r'<command name="vk(\w+)"', open(m + '/src/vulkan/registry/vk.xml').read()))
n = 0
def put(x):
    global n
    if (x[3] or x[4]) not in names: return x[0]
    n += 1
    return x[1] + 'VKAPI_CALL ' + x[2]
for f in glob.glob(m + '/src/intel/vulkan/**/*.c', recursive=True) + glob.glob(m + '/src/intel/vulkan/**/*.h', recursive=True):
    old = open(f).read()
    # a definition: its return type stands at the start of the line, or alone on the line before
    new = re.sub(r'^((?:static )?(?:void|Vk\w+|uint\w+|PFN_\w+)[ \n])((?:anv_(?:[a-z0-9]+_)*([A-Z]\w+)|genX\((\w+)\))\()', put, old, flags=re.M)
    if f.endswith('anv_wsi.c'): new = new.replace('\nanv_wsi_proc_addr(', '\nVKAPI_CALL anv_wsi_proc_addr(') # handed to Mesa's window code as such a function
    if new != old: open(f, 'w').write(new)
print('VKAPI_CALL written %d times' % n)
