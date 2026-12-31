"""make.py NotoSansCJK-Regular.ttc NotoSansCJK-Bold.ttc OUTDIR
Keeps the four plain Sans faces (Japanese, Korean, Simplified and Traditional Chinese) of Google's collections and
leaves out Hong Kong and the monospaced ones: every face costs the start of PawOS time and memory. Letters are unchanged.
Source: https://github.com/notofonts/noto-cjk, Sans 2.004 (SIL Open Font License 1.1)."""
import sys,os
from fontTools.ttLib import TTCollection
for f in sys.argv[1:3]:
    c=TTCollection(f,lazy=True)
    c.fonts=[x for x in c.fonts if x['name'].getDebugName(1) in tuple('Noto Sans CJK '+l for l in('JP','KR','SC','TC'))]
    print([x['name'].getDebugName(4) for x in c.fonts])
    o=os.path.join(sys.argv[3],os.path.basename(f)); c.save(o,shareTables=True); print(o,os.path.getsize(o))
