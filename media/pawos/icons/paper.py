#!/usr/bin/env python3
"""The Paper Moon icons: layered cut paper from a night forest, drawn as SVG in a 256 x 256 box.

Every function named i_NAME draws one picture. small() is true while drawing for 24 pixels and less: details go away
then, and the cream paper edge gets wider so that the icon stands out on any background.
"""
import math
INK, NIGHT, V, V2, LILAC = '#0e0830', '#1c1147', '#4a2aa8', '#7a4be8', '#b49bff'
TEAL, MINT, DTEAL, PINK, ROSE, CREAM = '#14b8ae', '#5ef0dc', '#0b7f86', '#ff4f9e', '#ffb3d4', '#fff3dc'
GOLD, SAND, ORANGE, RED, SKY, GREEN = '#ffc857', '#e6cfa6', '#ff8f4a', '#ec3a5c', '#4f9bff', '#43c27c'
BARK, BARK2, WOOD, GREY = '#a8623a', '#7a3f24', '#e9b27c', '#8d86b8'
_small = False


def small(): return _small
def big(s): return '' if _small else s
def F(s): return 'filter="url(#s)"' if s and not _small else ''
def p(d, f, s=1, x=''): return f'<path d="{d}" fill="{f}" {F(s)} {x}/>'
def ln(d, c, w, s=0): return f'<path d="{d}" fill="none" stroke="{c}" stroke-width="{w * (1.25 if _small else 1):.1f}" stroke-linecap="round" stroke-linejoin="round" {F(s).replace("#s", "#l")}/>'
def c(x, y, r, f, s=1): return f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="{f}" {F(s)}/>'
def e(x, y, a, b, f, r=0, s=1): return f'<ellipse cx="{x}" cy="{y}" rx="{a}" ry="{b}" fill="{f}" transform="rotate({r} {x} {y})" {F(s)}/>'
def rr(x, y, w, h, r, f, s=1, t=0): return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{f}" transform="rotate({t} {x + w / 2} {y + h / 2})" {F(s)}/>'
def g(s, x=0, y=0, k=1, r=0): return f'<g transform="translate({x} {y}) scale({k}) rotate({r})">{s}</g>'
_n = 0
def clip(shape, s):
    global _n; _n += 1
    return f'<clipPath id="k{_n}">{shape}</clipPath><g clip-path="url(#k{_n})">{s}</g>'
def moon(x, y, r, f=CREAM, rot=-28, s=1):
    a = .77 * r
    return f'<path d="M{.64 * r:.1f} {-a:.1f}A{r} {r} 0 1 0 {.64 * r:.1f} {a:.1f}A{.8 * r:.1f} {.8 * r:.1f} 0 1 1 {.64 * r:.1f} {-a:.1f}Z" fill="{f}" transform="translate({x} {y}) rotate({rot})" {F(s)}/>'
def tree(x, y, h, f, w=.55):
    q = h * w / 2
    return p(f'M{x} {y-h}L{x+q*.55} {y-h*.62}H{x+q*.3}L{x+q*.8} {y-h*.3}H{x+q*.45}L{x+q} {y}H{x-q}L{x-q*.45} {y-h*.3}H{x-q*.8}L{x-q*.3} {y-h*.62}H{x-q*.55}Z', f)
def star(x, y, r, f=CREAM, s=0):
    k = r * .22
    return p(f'M{x} {y-r}Q{x+k*.5} {y-k*.5} {x+r} {y}Q{x+k*.5} {y+k*.5} {x} {y+r}Q{x-k*.5} {y+k*.5} {x-r} {y}Q{x-k*.5} {y-k*.5} {x} {y-r}Z', f, s)
def leaf(x, y, k, r, f=TEAL, v=MINT): return g(p('M0 0Q-26 -34 0 -84Q26 -34 0 0Z', f) + big(ln('M0 -4V-62', v, 5)), x, y, k, r)
def paw(x, y, k, f, r=0, s=1):
    return g(''.join(e(a, b, m, n, f, t, s) for a, b, m, n, t in ((-52, -8, 16, 23, -24), (-20, -42, 17, 25, -8), (20, -42, 17, 25, 8), (52, -8, 16, 23, 24)))
             + p('M0 -4C-20 -4 -26 14 -40 25C-55 37 -49 58 -29 58C-17 58 -11 53 0 53C11 53 17 58 29 58C49 58 55 37 40 25C26 14 20 -4 0 -4Z', f, s), x, y, k, r)
def hills(x, y, w, h, sky=NIGHT, trees=1):
    """The night forest, to be clipped to a screen or a photo."""
    X, Y = lambda a: x + a * w, lambda b: y + b * h
    o = rr(x, y, w, h, 0, sky, 0)
    o += p(f'M{X(0)} {Y(.2)}Q{X(.26)} {Y(0)} {X(.46)} {Y(.22)}T{X(1)} {Y(.12)}V{Y(.5)}H{X(0)}Z', TEAL)
    o += p(f'M{X(0)} {Y(.42)}Q{X(.26)} {Y(.24)} {X(.5)} {Y(.48)}T{X(1)} {Y(.36)}V{Y(.8)}H{X(0)}Z', PINK)
    o += p(f'M{X(0)} {Y(.62)}Q{X(.2)} {Y(.46)} {X(.46)} {Y(.66)}T{X(1)} {Y(.56)}V{Y(1)}H{X(0)}Z', V)
    if trees and not _small: o += tree(X(.15), Y(.9), h * .36, NIGHT) + tree(X(.33), Y(.94), h * .26, INK) + tree(X(.84), Y(.92), h * .44, NIGHT) + tree(X(.69), Y(.96), h * .27, INK)
    o += p(f'M{X(0)} {Y(.88)}Q{X(.36)} {Y(.76)} {X(1)} {Y(.9)}V{Y(1)}H{X(0)}Z', INK)
    return o + moon(X(.78), Y(.26), h * (.2 if _small else .15))


# ---- the desktop
def i_computer():
    o = p('M112 178Q112 214 70 236Q98 230 108 238Q128 226 148 238Q158 230 186 236Q144 214 144 178Z', '#8a4a2c')
    o += rr(14, 18, 228, 170, 22, V2) + clip('<rect x="30" y="34" width="196" height="138" rx="12"/>', hills(30, 34, 196, 138))
    return o + big(p('M70 18Q80 -2 104 8Q92 10 92 18Z', TEAL))
def back(): return p('M20 60Q20 44 36 44H92Q100 44 106 52L112 60H220Q236 60 236 76V200H20Z', V)
def i_folder():
    o = back() + tree(66, 150, 84, TEAL) + tree(196, 150, 88, TEAL) + tree(108, 150, 106, MINT) + tree(158, 150, 74, MINT) + moon(150, 56, 21)
    return o + p('M12 108Q12 96 24 98Q80 112 128 102T232 98Q244 96 243 108L232 210Q230 224 216 224H40Q26 224 24 210Z', V2) + p('M24 172Q90 146 140 172T236 162L231 210Q230 224 216 224H40Q26 224 24 210Z', V)
def i_open():
    o = back() + tree(58, 176, 118, TEAL) + tree(202, 176, 124, TEAL) + tree(104, 176, 150, MINT) + tree(160, 176, 108, MINT) + moon(158, 38, 24)
    return o + p('M4 146Q4 134 16 136Q80 150 128 140T240 136Q252 134 250 146L232 212Q229 224 216 224H40Q27 224 24 212Z', V2) + p('M16 190Q90 168 140 190T242 180L232 212Q229 224 216 224H40Q27 224 24 212Z', V)
def stump():
    return p('M52 110Q56 190 30 230Q58 222 74 236Q100 222 128 238Q156 222 182 236Q198 222 226 230Q200 190 204 110Z', BARK) + big(ln('M96 130Q92 190 82 226M160 130Q162 190 172 226', BARK2, 8))
def i_bin(full=1):
    o = stump() + e(128, 108, 78, 26, WOOD) + e(128, 108, 62, 18, BARK2)
    if full: o += p('M74 108L64 70L88 48L118 58L124 40L156 34L170 58L192 72L184 108Q128 130 74 108Z', CREAM) + big(ln('M88 48L100 80L118 58M100 80L92 112M156 34L148 66L170 58M148 66L168 92M148 66L122 84', '#cdb9ea', 5))
    o += f'<path d="M60 111A72 24 0 0 0 196 111L204 110A78 27 0 0 1 52 110Z" fill="{WOOD}"/>'
    return o + leaf(196, 172, 1, 38) + moon(128, 176, 26, GOLD)
def i_empty(): return i_bin(0)
def i_orb(): return c(128, 128, 114, V) + c(128, 128, 98, NIGHT) + big(star(52, 92, 9, GOLD) + star(196, 178, 9, GOLD)) + paw(128, 128, 1.25, CREAM)

# ---- drives and other storage
def i_drive():  # a slab of tree: the disk inside is its rings
    o = p('M40 74Q42 58 58 58H198Q214 58 216 74L236 150H20Z', WOOD) + e(128, 104, 74, 32, BARK) + e(128, 104, 54, 22, WOOD) + e(128, 104, 33, 13, BARK) + e(128, 104, 13, 5, CREAM, 0, 0)
    return o + rr(18, 138, 220, 66, 18, BARK2) + rr(38, 164, 92, 14, 7, INK, 0) + c(204, 171, 13, MINT, 0)
def i_disc():
    o = c(128, 128, 114, CREAM) + clip('<circle cx="128" cy="128" r="114"/>', p('M128 128L20 60L70 0Z', MINT, 0) + p('M128 128L236 196L186 256Z', PINK, 0) + p('M128 128L270 170L256 210Z', GOLD, 0) + p('M128 128L-14 86L0 46Z', LILAC, 0))
    return o + big(c(84, 178, 13, SAND, 0) + c(170, 66, 17, SAND, 0) + c(196, 100, 7, SAND, 0)) + c(128, 128, 42, V) + c(128, 128, 20, INK, 0)
def i_floppy():
    return p('M24 44Q24 24 44 24H188L232 68V212Q232 232 212 232H44Q24 232 24 212Z', V2) + rr(74, 24, 100, 66, 8, GREY) + rr(136, 34, 22, 44, 5, NIGHT, 0) + rr(54, 122, 148, 110, 10, CREAM) + moon(128, 172, 30, V)
def i_card():
    return rr(14, 40, 20, 190, 6, GREY) + rr(30, 62, 212, 118, 14, DTEAL) + rr(64, 176, 118, 24, 4, GOLD) + c(98, 121, 44, NIGHT) + ''.join(g(p('M0 0Q26 -8 36 -30Q8 -36 0 0Z', MINT, 0), 98, 121, 1, a) for a in range(0, 360, 60)) + c(98, 121, 9, CREAM, 0) + rr(164, 88, 58, 58, 10, V) + moon(193, 117, 18)
def i_chip():
    o = ''.join(rr(18, y, 220, 14, 7, GOLD) + rr(y, 18, 14, 220, 7, GOLD) for y in ((74, 121, 168) if not _small else (76, 166)))
    return o + rr(44, 44, 168, 168, 22, DTEAL) + rr(72, 72, 112, 112, 14, NIGHT) + paw(128, 126, .72, MINT)

# ---- network
def i_web():
    o = c(128, 132, 100, SKY) + clip('<circle cx="128" cy="132" r="100"/>', p('M20 90Q70 60 104 92Q96 132 120 150Q110 196 74 190Q40 160 20 160Z', GREEN) + p('M150 20Q250 40 240 130Q200 140 180 110Q150 100 158 70Z', GREEN) + p('M150 176Q190 160 220 180L190 240H140Z', GREEN))
    o += tree(84, 88, 62, DTEAL) + tree(176, 90, 56, DTEAL) + (tree(128, 200, 44, DTEAL) if not _small else '')
    return o + ln('M22 164Q88 236 236 100', CREAM, 9, 1) + star(232, 96, 26, GOLD, 1)
def mini(x, y, f): return rr(x + 40, y + 78, 24, 24, 0, BARK2) + rr(x + 22, y + 98, 60, 13, 6, BARK) + rr(x, y, 104, 84, 13, f) + rr(x + 12, y + 12, 80, 60, 7, NIGHT, 0) + moon(x + 52, y + 42, 19)
def i_net(): return ln('M66 128V206Q66 226 90 226H128', GOLD, 11, 1) + mini(14, 18, V2) + mini(136, 112, TEAL) + star(196, 66, 28, GOLD, 1)
def i_plug(): return ln('M128 178Q128 236 184 224T236 170', GOLD, 13, 1) + rr(86, 14, 20, 64, 8, GREY) + rr(150, 14, 20, 64, 8, GREY) + p('M58 68H198V116Q198 184 128 184Q58 184 58 116Z', TEAL) + moon(128, 122, 28)
def i_wifi(n=4, off=0):
    o = ''
    for i, r in enumerate((50, 88, 126)):
        a = r * .7071
        o += ln(f'M{128 - a:.0f} {190 - a:.0f}A{r} {r} 0 0 1 {128 + a:.0f} {190 - a:.0f}', (MINT, TEAL, V2)[i] if n > i + 1 else GREY, 24, 1)
    return g(o + c(128, 190, 25, GOLD if n else GREY), 0, 12)
def i_bluetooth():  # the joke is free of charge: a blue tooth that sends
    return p('M22 92Q18 44 58 44Q78 44 94 54Q110 44 130 44Q170 44 166 92Q164 130 150 160Q146 226 128 226Q112 226 108 180Q104 156 94 156Q84 156 80 180Q76 226 60 226Q42 226 38 160Q24 130 22 92Z', SKY) + big(p('M44 88Q44 64 64 64', 'none', 0, f'stroke="{CREAM}" stroke-width="11" stroke-linecap="round"')) + ln('M186 74Q206 100 186 128', PINK, 16, 1) + ln('M214 46Q250 100 214 156', GOLD, 16, 1)
def i_phone():
    return p('M58 126H198L224 208Q228 230 206 230H50Q28 230 32 208Z', TEAL) + p('M18 82Q18 34 128 34T238 82V96Q238 110 222 110H190Q176 110 176 96V86H80V96Q80 110 66 110H34Q18 110 18 96Z', V2) + c(128, 172, 40, CREAM) + ''.join(c(128 + 25 * math.cos(a * .785), 172 + 25 * math.sin(a * .785), 6, V, 0) for a in range(8) if not _small) + (c(128, 172, 16, V, 0) if _small else '')
def i_mobile(): return rr(62, 10, 132, 236, 26, V) + clip('<rect x="76" y="34" width="104" height="180" rx="10"/>', hills(76, 34, 104, 180)) + c(128, 230, 7, CREAM, 0)

# ---- things you plug in
def i_mouse(b=0):
    if b: return e(128, 136, 88, 112, CREAM) + clip('<ellipse cx="128" cy="136" rx="88" ry="112"/>', rr(30 if b == 1 else 132, 20, 94, 104, 0, PINK, 0)) + ln('M128 26V124M42 124H214', SAND, 8)
    return ln('M128 56Q128 10 170 20T226 26', PINK, 12, 1) + c(78, 72, 30, V2) + c(178, 72, 30, V2) + c(78, 72, 15, ROSE, 0) + c(178, 72, 15, ROSE, 0) + e(128, 144, 74, 100, CREAM) + ln('M128 48V126M58 130Q128 152 198 130', SAND, 8) + rr(117, 70, 22, 46, 11, PINK)
def i_keyboard():
    o = rr(10, 62, 236, 138, 22, V)
    if _small: return o + ''.join(rr(34 + i * 50, 86, 36, 34, 8, CREAM, 0) for i in range(4)) + rr(64, 142, 128, 32, 10, MINT, 0)
    for r in range(3): o += ''.join(rr(28 + i * 35 + (0, 6, 0)[r], 80 + r * 36, 28, 28, 7, CREAM) for i in range(6) if not (r == 2 and 0 < i < 5) and not (r == 1 and i == 5))
    return o + rr(63, 152, 133, 28, 9, MINT) + rr(209, 116, 20, 28, 7, PINK)
def i_printer():
    return rr(62, 12, 132, 100, 8, CREAM) + big(ln('M84 40H172M84 62H150', LILAC, 8)) + rr(16, 82, 224, 108, 22, V2) + rr(46, 142, 164, 22, 11, INK, 0) + c(208, 110, 10, MINT, 0) + p('M58 152H198L208 240H48Z', CREAM) + clip('<path d="M68 160H188L196 230H60Z"/>', rr(50, 156, 160, 80, 0, NIGHT, 0) + p('M50 200Q100 176 140 200T210 190V240H50Z', TEAL) + big(tree(90, 226, 40, MINT) + tree(172, 228, 50, MINT)) + moon(138, 182, 15))
def i_scanner(): return p('M22 40Q22 26 38 22L200 6Q214 6 216 20L222 96L26 140Z', V) + rr(12, 128, 232, 92, 20, V2) + rr(34, 142, 188, 36, 8, MINT) + rr(34, 142, 188, 12, 6, CREAM, 0) + c(210, 200, 9, GOLD, 0) + rr(40, 194, 80, 10, 5, INK, 0)
def i_camera(): return rr(86, 34, 84, 48, 14, V) + rr(12, 62, 232, 158, 28, V2) + p('M12 160Q80 130 128 158T244 146V192Q244 220 216 220H40Q12 220 12 192Z', V, 0) + c(128, 140, 64, CREAM) + c(128, 140, 50, NIGHT) + moon(128, 140, 32, MINT) + c(212, 90, 11, PINK, 0)
def i_webcam(): return p('M104 190H152L176 236H80Z', V) + c(128, 110, 98, V2) + c(128, 110, 66, CREAM) + c(128, 110, 50, NIGHT) + moon(128, 110, 30, MINT) + c(128, 26, 7, PINK, 0)
def i_speaker(off=0):
    o = p('M20 96H70L132 40Q146 30 146 48V208Q146 226 132 216L70 160H20Q10 160 10 148V108Q10 96 20 96Z', V2) + p('M70 96L132 40Q146 30 146 48V208Q146 226 132 216L70 160Z', TEAL)
    return o if off else o + ln('M174 92Q196 128 174 164', PINK, 17, 1) + ln('M206 62Q250 128 206 194', GOLD, 17, 1)
def i_box(): return rr(54, 10, 148, 236, 24, BARK) + c(128, 72, 34, INK) + c(128, 72, 20, TEAL) + c(128, 166, 56, INK) + c(128, 166, 42, CREAM) + moon(128, 166, 26, V)
def i_mic(): return ln('M62 116Q62 186 128 186T194 116M128 188V232M84 236H172', GOLD, 14, 1) + rr(84, 14, 88, 148, 44, PINK) + big(ln('M104 60H152M104 84H152M104 108H152', ROSE, 7)) + moon(128, 84, 24) if _small else ln('M62 116Q62 186 128 186T194 116M128 188V232M84 236H172', GOLD, 14, 1) + rr(84, 14, 88, 148, 44, PINK) + clip('<rect x="84" y="14" width="88" height="148" rx="44"/>', rr(80, 100, 96, 70, 0, RED)) + ln('M106 48H150M106 70H150', ROSE, 8)
def i_phones(): return ln('M40 150V130Q40 32 128 32T216 130V150', V2, 22, 1) + rr(14, 132, 60, 98, 26, TEAL) + rr(182, 132, 60, 98, 26, TEAL) + rr(58, 144, 24, 74, 12, CREAM) + rr(174, 144, 24, 74, 12, CREAM)
def i_games(): return p('M70 66H186Q224 66 236 128Q250 206 214 212Q190 214 168 174H88Q66 214 42 212Q6 206 20 128Q32 66 70 66Z', V2) + paw(82, 118, .52, CREAM) + c(178, 94, 13, GOLD) + c(178, 142, 13, MINT) + c(154, 118, 13, PINK) + c(202, 118, 13, CREAM)
def i_battery(n=5, col=None):  # fireflies in a jar
    f = col or (RED, RED, GOLD, GREEN, GREEN, GREEN)[n]
    y = 226 - n * 33
    o = rr(84, 10, 88, 34, 10, GOLD) + rr(46, 36, 164, 208, 34, V)
    o += clip('<rect x="62" y="52" width="132" height="176" rx="22"/>', rr(60, 50, 140, 182, 0, NIGHT, 0) + (p(f'M60 {y}Q95 {y-12} 128 {y}T200 {y}V232H60Z', f) if n else ''))
    return o + (big(star(96, 84, 11, GOLD) + star(156, 108, 14, CREAM) + star(108, 150, 14, CREAM) + star(160, 180, 11, CREAM)) if n else ln('M104 116L152 164M152 116L104 164', RED, 14))
def i_mine(): return ''.join(g(p('M-16 0L0 -56L16 0Z', GREY), 128 + 70 * math.sin(a * .785), 128 - 70 * math.cos(a * .785), 1, a * 45) for a in range(8)) + c(128, 128, 84, NIGHT) + c(128, 128, 70, V) + moon(128, 128, 40, PINK)

# ---- pages, letters, programs
def sheet(f=CREAM, fold=TEAL): return p('M44 28Q44 12 60 12H156L212 68V228Q212 244 196 244H60Q44 244 44 228Z', f) + p('M156 12L212 68H168Q156 68 156 56Z', fold)
def i_blank(): return sheet() + moon(126, 150, 42, LILAC)
def i_page(): return sheet() + (ln('M74 108H180M74 152H180M74 196H140', V2, 15) if _small else ln('M72 60H126M72 94H184M72 124H184M72 154H184M72 184H140', LILAC, 10) + leaf(174, 226, .62, 20))
def i_notes(): return rr(34, 24, 188, 216, 18, V) + rr(46, 34, 172, 200, 12, CREAM) + ln('M74 96H190M74 134H190M74 172H140', LILAC, 11) + ''.join(rr(66 + i * 34, 10, 14, 46, 7, PINK) for i in range(4)) + leaf(168, 236, .95, 32, TEAL)
def i_app(): return rr(14, 28, 228, 200, 22, V2) + clip('<rect x="28" y="74" width="200" height="140" rx="10"/>', hills(28, 74, 200, 140)) + c(42, 51, 9, PINK, 0) + c(70, 51, 9, GOLD, 0) + c(98, 51, 9, MINT, 0)
def i_cmd(): return rr(14, 28, 228, 200, 22, GREY) + rr(26, 40, 204, 176, 14, INK) + ln('M62 92L104 128L62 164', MINT, 20) + rr(122, 154, 70, 19, 8, CREAM, 0) + big(moon(192, 78, 17, GOLD))
def i_programs(): return p('M30 108H226V214Q226 234 206 234H50Q30 234 30 214Z', BARK) + big(p('M30 170Q80 150 128 172T226 160V214Q226 234 206 234H50Q30 234 30 214Z', BARK2, 0)) + rr(66, 22, 64, 78, 10, TEAL, 1, -10) + rr(126, 14, 68, 86, 10, PINK, 1, 8) + star(98, 58, 20) + moon(160, 56, 20) + p('M30 108L8 82L108 74L128 100L148 74L248 82L226 108Z', WOOD) + paw(128, 174, .66, CREAM)
def i_backup(): # an acorn: put away for the winter
    return p('M46 104H210Q214 180 128 244Q42 180 46 104Z', ORANGE) + big(p('M70 112Q72 170 112 212', 'none', 0, f'stroke="{GOLD}" stroke-width="12" stroke-linecap="round"')) + ln('M128 40Q126 20 146 10', BARK2, 15, 1) + p('M26 104Q26 32 128 32T230 104Q230 120 212 120H44Q26 120 26 104Z', BARK) + big(ln('M60 92Q78 60 96 92T132 92T168 92T204 92', BARK2, 7)) + moon(130, 166, 27)
def i_archive(): return rr(40, 28, 176, 206, 26, BARK) + p('M40 92Q128 130 216 92V54Q216 28 190 28H66Q40 28 40 54Z', WOOD) + ln('M128 34V104', GOLD, 14, 1) + rr(108, 96, 40, 52, 12, GOLD) + c(128, 128, 9, BARK2, 0) + rr(66, 160, 124, 50, 14, BARK2)
def i_mail(): return rr(12, 46, 232, 168, 20, CREAM) + ln('M22 204L98 132M234 204L158 132', SAND, 8) + p('M14 60Q20 46 34 46H222Q236 46 242 60L146 146Q128 160 110 146Z', LILAC) + c(128, 146, 31, PINK) + moon(128, 146, 18)
def i_calc(): return rr(42, 10, 172, 236, 24, V) + rr(60, 30, 136, 54, 10, MINT) + big(moon(176, 57, 16, DTEAL, -28, 0)) + ''.join(rr(60 + i * 49, 102 + j * 44, 38, 34, 9, PINK if i == 2 and j == 2 else GOLD if i == 2 else CREAM) for i in range(3) for j in range(3))
def i_font(): return p('M22 224L104 34Q110 22 120 22H136Q146 22 152 34L234 224H180L166 184H90L76 224Z', V2) + p('M106 142L128 82L150 142Z', NIGHT, 0) + big(leaf(200, 96, .8, 24)) + big(star(56, 66, 20, GOLD, 1))
def i_chart(): return rr(12, 208, 232, 26, 13, BARK) + tree(54, 212, 90, PINK, .62) + tree(118, 212, 140, GOLD, .46) + tree(192, 212, 196, TEAL, .4)
def i_tasks(): return rr(12, 30, 232, 172, 22, V2) + rr(28, 46, 200, 140, 10, NIGHT) + p('M28 150Q60 120 84 138T128 92T176 122T228 74V176Q228 186 218 186H38Q28 186 28 176Z', TEAL) + ln('M28 116Q56 86 84 104T128 66T176 88T228 50' if not _small else 'M40 112Q60 86 84 104T128 66T176 88T216 60', PINK, 10) + rr(74, 216, 108, 20, 10, BARK)
def i_defrag():  # little blocks lining up, the last one drops into its place
    k = [(x, y) for y in range(3) for x in range(3)][:8]
    return rr(14, 14, 228, 228, 26, V2) + rr(32, 32, 192, 192, 12, NIGHT) + ''.join(rr(42 + 60 * x, 162 - 60 * y, 52, 52, 9, (TEAL, GOLD, PINK)[y], 0 if _small else 1) for x, y in k) + rr(168, 34, 52, 52, 9, CREAM, 1, 16)
def i_clock(): return c(128, 128, 114, V2) + c(128, 128, 94, CREAM) + ''.join(c(128 + 76 * math.sin(a * 1.5708), 128 - 76 * math.cos(a * 1.5708), 7, V, 0) for a in range(4)) + ln('M128 128V72', NIGHT, 14) + ln('M128 128L166 148', PINK, 14) + c(128, 128, 11, GOLD, 0) + big(moon(98, 158, 20, LILAC))
def i_cards(): return rr(30, 40, 124, 180, 16, V, 1, -14) + big(g(moon(0, 0, 32, GOLD), 88, 128, 1, -14)) + rr(94, 34, 132, 192, 16, CREAM, 1, 9) + g(p('M0 34C-46 -4 -40 -46 -14 -46C-4 -46 0 -36 0 -30C0 -36 4 -46 14 -46C40 -46 46 -4 0 34Z', RED), 160, 136, 1.05, 9) + big(c(122, 66, 9, RED, 0))
def i_find(): return ln('M170 172L226 228', BARK, 32, 1) + c(108, 108, 98, GOLD) + clip('<circle cx="108" cy="108" r="78"/>', hills(28, 28, 160, 160, NIGHT, 1)) + big(ln('M54 92Q62 66 86 56', CREAM, 10))
def i_book(): return p('M128 62Q70 26 14 48V210Q70 190 128 226Q186 190 242 210V48Q186 26 128 62Z', V) + p('M128 58Q76 22 30 36V192Q80 178 128 210Z', CREAM) + p('M128 58Q180 22 226 36V192Q176 178 128 210Z', CREAM) + (ln('M52 72Q84 68 106 84M52 108Q84 104 106 120M52 144Q84 140 106 156', LILAC, 9)) + tree(178, 156, 86, TEAL) + big(moon(202, 66, 16, GOLD))
def i_readaloud(): return g(i_book(), 0, 60, .74) + ln('M204 122Q220 146 204 170', PINK, 14, 1) + ln('M228 98Q256 146 228 194', GOLD, 14, 1)
def i_play(): return rr(12, 40, 232, 176, 34, NIGHT) + clip('<rect x="12" y="40" width="232" height="176" rx="34"/>', hills(12, 40, 232, 176)) + c(128, 128, 60, CREAM) + p('M108 94Q108 86 116 90L166 122Q172 128 166 134L116 166Q108 170 108 162Z', PINK)
def i_music(): return p('M84 48L220 18V74L84 104Z', PINK) + ln('M90 60V186M213 34V160', PINK, 15, 1) + e(64, 192, 42, 32, V2, -18) + e(188, 166, 42, 32, V2, -18) + big(moon(62, 192, 18, CREAM, -28, 0) + leaf(214, 30, .5, 50))
def i_film(): return rr(18, 74, 220, 150, 18, NIGHT) + clip('<rect x="34" y="106" width="188" height="104" rx="8"/>', hills(34, 106, 188, 104)) + p('M18 66L226 14L238 54L30 108Z', CREAM) + ''.join(p(f'M{50+i*58} {58-i*14.5:.0f}L{78+i*58} {51-i*14.5:.0f}L{70+i*58} {95-i*14.5:.0f}L{42+i*58} {102-i*14.5:.0f}Z', V, 0) for i in range(3))
def i_pics(): return rr(54, 22, 180, 160, 12, LILAC, 1, 8) + rr(14, 46, 208, 180, 14, CREAM, 1, -4) + g(clip('<rect x="-86" y="-74" width="172" height="136" rx="6"/>', hills(-86, -74, 172, 136)), 118, 138, 1, -4)
def i_brush(): return p('M20 222Q16 150 78 140Q124 158 116 200Q86 240 20 222Z', PINK) + big(p('M20 222Q26 176 74 172Q92 190 84 214Q56 230 20 222Z', GOLD, 0)) + p('M82 132L126 178L144 160L98 114Z', GREY) + p('M98 114L212 14Q230 2 242 16Q254 30 242 46L144 160Z', TEAL) + big(ln('M128 112L214 34', MINT, 8))
# ---- signs
def i_info(): return c(128, 128, 114, SKY) + c(128, 74, 19, CREAM) + rr(110, 108, 36, 92, 16, CREAM) + big(moon(196, 176, 0.1))
def i_ask(): return p('M128 16C196 16 244 58 244 112S196 208 128 208Q112 208 98 205L50 240Q42 244 44 234L52 188Q12 160 12 112C12 58 60 16 128 16Z', TEAL) + ln('M94 86Q96 56 128 56T162 88Q162 112 128 122V136', CREAM, 24, 1) + c(128, 172, 16, CREAM)
def i_help():  # a lantern in the dark
    return ln('M96 40Q96 10 128 10T160 40', GREY, 12, 1) + p('M128 24L204 78H52Z', BARK) + rr(48, 70, 160, 148, 30, GOLD) + big(e(128, 144, 58, 56, '#ffe3a0', 0, 0)) + rr(34, 206, 188, 34, 14, BARK) + ln('M102 122Q102 96 128 96T156 124Q156 142 128 152V158', V, 20) + c(128, 185, 12, V, 0)
def i_warn(): return p('M108 28Q128 -2 148 28L244 204Q256 236 222 238H34Q0 236 12 204Z', GOLD) + big(p('M108 28Q128 -2 148 28L170 68L148 60L128 76L108 60L86 68Z', CREAM)) + rr(113, 92 if not _small else 78, 30, 76 if not _small else 88, 14, NIGHT) + c(128, 200, 17, NIGHT)
def i_stop(): return c(128, 128, 114, RED) + ln('M86 86L170 170M170 86L86 170', CREAM, 32, 1)
def i_ok(): return c(128, 128, 114, GREEN) + ln('M74 132L112 172L184 88', CREAM, 32, 1)
def i_plus(): return c(128, 128, 114, GREEN) + ln('M128 70V186M70 128H186', CREAM, 32, 1)
def i_minus(): return c(128, 128, 114, RED) + ln('M70 128H186', CREAM, 32, 1)
def i_heart(): return p('M128 232C10 152 -2 86 34 46C68 12 114 28 128 68C142 28 188 12 222 46C258 86 246 152 128 232Z', PINK) + moon(128, 122, 44)
def i_key(): return g(p('M-14 0H14V136H-14ZM14 84H50V108H14ZM14 116H40V138H14Z', GOLD), 104, 104, 1, -45) + c(84, 84, 72, GOLD) + c(84, 84, 48, V) + moon(84, 84, 30)
def i_lock(): return ln('M78 122V80Q78 26 128 26T178 80V122', GREY, 24, 1) + rr(34, 106, 188, 134, 26, GOLD) + c(128, 160, 27, NIGHT) + p('M116 172H140L148 212H108Z', NIGHT, 0) + big(moon(128, 159, 14, GOLD, -28, 0))
def i_power(): return c(128, 128, 114, RED) + ln('M88 84A60 60 0 1 0 168 84', CREAM, 22, 1) + ln('M128 58V126', CREAM, 22, 1)
def i_moon(): return c(128, 128, 114, NIGHT) + moon(122, 136, 74, GOLD) + star(168, 82, 26) + big(star(196, 138, 14) + star(120, 46, 10))
def i_gear():
    o = ''.join(g(p('M-24 0L-17 -44Q0 -54 17 -44L24 0Z', V2), 128 + 72 * math.sin(a * .785), 128 - 72 * math.cos(a * .785), 1, a * 45) for a in range(8))
    return o + c(128, 128, 84, V2) + c(128, 128, 54, NIGHT) + moon(128, 128, 34, GOLD)
def i_control():
    o = rr(14, 20, 228, 212, 30, V) + p('M14 172Q80 140 140 168T242 156V202Q242 232 212 232H44Q14 232 14 202Z', NIGHT)
    for x, y, f in ((66, 150, PINK), (128, 82, CREAM), (190, 122, MINT)): o += rr(x-8, 48, 16, 156, 8, INK, 0) + rr(x-8, y, 16, 204-y, 8, LILAC, 0) + c(x, y, 29, f)
    return o + big(c(66, 150, 10, ROSE, 0) + c(118, 76, 5, SAND, 0) + c(136, 90, 8, SAND, 0) + moon(190, 122, 15, NIGHT, -28, 0))
def i_access(): return c(128, 128, 114, SKY) + c(128, 66, 21, CREAM) + ln('M66 102L128 114L190 102M128 114V150L96 206M128 150L160 206', CREAM, 21, 1)
def cloak(x, y, f, d, k=1):  # somebody in a cloak with ears on the hood, everybody's picture
    return g(p('M-60 -44L-62 -118L-14 -98ZM60 -44L62 -118L14 -98Z', d) + p('M-50 -72L-52 -102L-30 -92ZM50 -72L52 -102L30 -92Z', ROSE, 0) + p('M-92 116Q-98 34 -36 14H36Q98 34 92 116Z', f) + p('M0 -112Q-62 -100 -60 -34Q-54 34 0 40Q54 34 60 -34Q62 -100 0 -112Z', d) + p('M0 -78Q-40 -70 -38 -28Q-34 14 0 20Q34 14 38 -28Q40 -70 0 -78Z', CREAM) + big(c(-14, -28, 5, NIGHT, 0) + c(14, -28, 5, NIGHT, 0) + ln('M-9 -11Q0 -2 9 -11', NIGHT, 4) + c(-25, -15, 6, ROSE, 0) + c(25, -15, 6, ROSE, 0)) + moon(0, 66, 19, GOLD), x, y, k)
def i_user(): return cloak(128, 124, V2, V)
def i_users(): return cloak(178, 104, PINK, '#c92f7c', .78) + cloak(92, 136, V2, V, .88)
# ---- our own programs
SH = 'M128 100C104 100 84 108 66 108C62 172 86 218 128 242C170 218 194 172 190 108C172 108 152 100 128 100Z'
def i_guard():
    o = ''.join(e(x, y, a, b, V2, r) + big(e(x, y+2, a*.66, b*.66, LILAC, r)) for x, y, a, b, r in ((44, 92, 21, 30, -24), (96, 50, 23, 33, -8), (160, 50, 23, 33, 8), (212, 92, 21, 30, 24)))
    t = 'transform="translate(128 168) scale(.83) translate(-128 -168)"'
    o += p(SH, TEAL) + p(SH, NIGHT, 1, t)
    if _small: return o + moon(128, 160, 36)
    return o + clip(f'<path d="{SH}" {t}/>', p('M60 206Q100 176 136 196T200 186V256H60Z', V) + tree(96, 214, 44, TEAL) + tree(158, 212, 52, TEAL) + tree(128, 226, 38, MINT)) + moon(126, 152, 27)
def dog(wag=0, bob=0, tall=0, step=0):
    """wag turns the tail, bob nods the head down, tall is 1 while it still stands, step lifts a front paw."""
    f, d = '#ffb25e', '#a4501f'
    o = g(p('M0 0Q32 -8 22 -34Q16 -20 -4 -20Z', f), 88, 112 - 14 * tall, 1, wag)
    o += p(f'M30 150Q{22 + 8 * tall:.1f} 104 40 {78 - 12 * tall:.1f}H78Q{98 - 8 * tall:.1f} 104 90 150Z', f) + p(f'M46 {104 - 12 * tall:.1f}Q60 {92 - 12 * tall:.1f} 74 {104 - 12 * tall:.1f}L68 140H52Z', CREAM)
    o += e(42, 148 - max(step, 0) * 9, 15, 9, CREAM) + e(78, 148 + min(step, 0) * 9, 15, 9, CREAM)
    h = e(60, 50, 34, 31, f) + p('M34 26Q12 28 12 62Q22 76 32 60Q32 42 42 30Z', d) + p('M86 26Q108 28 108 62Q98 76 88 60Q88 42 78 30Z', d) + e(60, 62, 17, 13, CREAM) + c(47, 46, 5.5, INK, 0) + c(73, 46, 5.5, INK, 0) + e(60, 56, 7.5, 5.5, INK, 0, 0) + p('M38 80Q60 92 82 80V88Q60 101 38 88Z', PINK) + c(60, 95, 6, GOLD)
    return o + g(h, 0, bob - 12 * tall)
def i_guarddog(): return g(i_guard(), -16, -6, .86) + g(dog(), 128, 96, 1.02)
def i_update():
    R, a0, a1 = 86, -32, -306
    q = lambda r, a: (128 + r * math.cos(math.radians(a)), 128 + r * math.sin(math.radians(a)))
    (x0, y0), (x1, y1), (x2, y2), (x3, y3) = q(R+30, a0-22), q(R+30, a1), q(R-26, a1), q(R-26, a0-22)
    o = p(f'M{x0:.1f} {y0:.1f}A{R+30} {R+30} 0 1 0 {x1:.1f} {y1:.1f}L{x2:.1f} {y2:.1f}A{R-26} {R-26} 0 1 1 {x3:.1f} {y3:.1f}Z', V)
    o += p('M%.1f %.1fL%.1f %.1fL%.1f %.1fZ' % (*q(R-44, a0-24), *q(R+46, a0-24), *q(R+14, a0+34)), TEAL)
    n = 4 if _small else 6
    for i in range(n):
        x, y = q(R+2, 70 + i * (200 / (n-1))); r = 21 if _small else 18; k = 2 * i / (n-1) - 1
        o += c(x, y, r, NIGHT, 0) + f'<path d="M{x:.1f} {y-r:.1f}A{r} {r} 0 0 1 {x:.1f} {y+r:.1f}A{max(abs(k)*r, .1):.1f} {r} 0 0 {int(k > 0)} {x:.1f} {y-r:.1f}Z" fill="{CREAM}"/>'
    return o + star(128, 128, 34, GOLD)
def i_overpaw():
    o = ''
    for i, f in enumerate((PINK, GOLD, MINT, SKY)):
        x, y = 30 + i * 46, (112, 70, 70, 112)[i]
        o += p(f'M{x} {y}C{x-6} 150 {x+44} 176 {x+6} 236H{x+48}C{x+80} 180 {x+36} 150 {x+44} {y}Z', f)
    o += ''.join(e(x, y, a, b, V2, r) + big(e(x, y+2, a*.62, b*.62, LILAC, r)) for x, y, a, b, r in ((44, 86, 21, 29, -24), (98, 46, 23, 32, -8), (158, 46, 23, 32, 8), (212, 86, 21, 29, 24)))
    return o + p('M128 92C100 92 92 116 74 130C54 146 62 174 88 174C104 174 112 168 128 168C144 168 152 174 168 174C194 174 202 146 182 130C164 116 156 92 128 92Z', V2) + moon(127, 136, 27)
def i_paws(): # PawKit: a little backpack
    return ln('M92 48Q92 14 128 14T164 48', BARK2, 15, 1) + rr(18, 126, 40, 90, 18, DTEAL) + rr(198, 126, 40, 90, 18, DTEAL) + p('M42 116Q42 38 128 38T214 116V206Q214 238 182 238H74Q42 238 42 206Z', TEAL) + p('M42 110Q42 38 128 38T214 110Q128 146 42 110Z', DTEAL) + rr(68, 148, 120, 74, 20, DTEAL) + paw(128, 184, .5, CREAM) + rr(116, 106, 24, 40, 10, GOLD)
def i_shield(): # safety in general, without the paw
    q = 'transform="translate(128 128) scale(1.52) translate(-128 -171)"'
    k = 'transform="translate(128 128) scale(1.24) translate(-128 -170)"'
    o = p(SH, TEAL, 1, q) + p(SH, NIGHT, 1, k)
    return o + (moon(128, 116, 52) if _small else clip(f'<path d="{SH}" {k}/>', p('M20 176Q90 140 140 166T250 150V256H20Z', V) + tree(84, 192, 66, TEAL) + tree(172, 192, 78, TEAL) + tree(128, 214, 56, MINT)) + moon(126, 98, 38))
def i_docs(): return g(sheet(ROSE, PINK), 58, 0, .8, 6) + g(i_page(), 0, 46, .82)
def i_copy(): return rr(82, 12, 150, 180, 16, LILAC) + rr(24, 62, 150, 182, 16, CREAM) + ln('M52 106H146M52 142H146M52 178H112', V2, 13)
def i_rename(): return rr(10, 74, 236, 108, 18, CREAM) + ln('M46 154L74 102L102 154M56 138H92', V2, 14) + ln('M120 154H164', LILAC, 12) + ln('M178 44Q196 44 196 62V194Q196 212 178 212M214 44Q196 44 196 62M196 194Q196 212 214 212', PINK, 14, 1)
def i_next(): return c(128, 128, 114, TEAL) + ln('M66 128H184M134 78L186 128L134 178', CREAM, 30, 1)
def i_data(): return ''.join(p(f'M34 {y}V{y+44}Q34 {y+72} 128 {y+72}T222 {y+44}V{y}Z', BARK) + e(128, y, 94, 28, WOOD) for y in (166, 106, 46)) + e(128, 46, 60, 16, BARK) + e(128, 46, 34, 8, WOOD, 0, 0)
def i_house(): return rr(166, 34, 32, 70, 4, BARK2) + p('M44 112H212V232H44Z', CREAM) + p('M128 16L248 126L222 146L128 62L34 146L8 126Z', PINK) + p('M104 232V176Q104 152 128 152T152 176V232Z', BARK) + rr(168, 146, 30, 34, 5, GOLD) + big(rr(58, 146, 30, 34, 5, GOLD) + moon(128, 110, 17, V))
def i_radar(): return c(128, 128, 114, V2) + c(128, 128, 96, NIGHT) + big(c(128, 128, 64, V) + c(128, 128, 32, V2)) + p('M128 128L128 34A94 94 0 0 1 209 81Z', MINT) + c(84, 160, 13, GOLD) + c(128, 128, 9, CREAM, 0)
def i_forest(): return tree(70, 220, 160, TEAL) + tree(188, 220, 176, TEAL) + tree(126, 236, 208, MINT) + rr(116, 232, 20, 16, 3, BARK2)
def i_pointer(): return p('M52 14L206 146L136 152L176 226L142 242L104 166L52 212Z', V2) + big(p('M70 54L160 132L114 136L146 212L144 214L110 142L70 176Z', LILAC, 0))
# marks that lie on the lower left corner of another icon
def i_linkmark(): return g(rr(6, 134, 116, 116, 24, CREAM) + ln('M36 220Q38 176 88 176M66 152L92 176L66 200', V2, 19), 1, 49, .8)
def i_sharemark(): return g(paw(128, 128, 1.7, PINK), 0, 122, .5)
def i_waitmark(): return g(i_clock(), 2, 126, .5)


NAMES = [k[2:] for k in list(globals()) if k.startswith('i_')]
ease = lambda t: t * t * (3 - 2 * t)
FRAMES = 24  # one second and a bit at 20 pictures a second; the first and the last one are the still icon


def i_glint(n):
    """Paw Guard's shield catches the light, once."""
    t = n / (FRAMES - 1)
    x = 20 + 260 * ease(min(t / .7, 1))
    band = clip(f'<path d="{SH}"/>', f'<path d="M{x - 40:.0f} 90H{x - 8:.0f}L{x - 58:.0f} 250H{x - 90:.0f}ZM{x + 2:.0f} 90H{x + 12:.0f}L{x - 38:.0f} 250H{x - 48:.0f}Z" fill="#fff" opacity=".62"/>') if 0 < t < .7 else ''
    k = math.sin(math.pi * min(max((t - .4) / .56, 0), 1))
    return i_guard() + band + (g(star(0, 0, 36 * k, '#fff'), 178, 116, 1, 50 * (t - .4)) if k > .02 else '')


def i_glintdog(n): return g(i_glint(n), -16, -6, .86) + g(dog(), 128, 96, 1.02)
def i_dogsits(n):
    """The guard dog trots in, sits down beside the shield and wags its tail, once."""
    t = n / (FRAMES - 1)
    a, b, w = ease(min(t / .45, 1)), ease(min(max((t - .45) / .2, 0), 1)), max((t - .6) / .4, 0)
    walk = math.sin(min(t / .45, 1) * math.pi * 5) if t < .45 else 0
    hop = -abs(walk) * 7
    nod = 7 * math.sin(math.pi * min(max((t - .45) / .3, 0), 1))
    o = g(i_guard(), -16 * a, -6 * a, 1 - .14 * a)
    return o + (g(dog(26 * math.sin(w * math.pi * 6) * (1 - w), nod, 1 - b, walk), 128 + 150 * (1 - a), 96 + hop, 1.02) if t else '')


NAMES = [n for n in NAMES if n not in ('glint', 'glintdog', 'dogsits')]
LEVELS = {'glint': i_glint, 'glintdog': i_glintdog, 'dogsits': i_dogsits, 'mouse': i_mouse, 'speaker': i_speaker, 'battery': i_battery, 'wifi': i_wifi}


def picture(name):
    n, _, a = name.partition('~')
    if a: return LEVELS[n](int(a))
    return globals()['i_' + n]()


def svg(spec, size, sm=None):
    """One icon as SVG. "folder+music" puts a small music picture on the corner of the folder."""
    global _small, _n
    _small, _n = size <= 24 if sm is None else sm, 0
    base, _, badge = spec.partition('+')
    # the cream edge is about one pixel at small sizes
    edge = 5 if size >= 48 else 6.5 if size >= 32 else 9 if size >= 20 else 11
    rim = 2 if size >= 48 else 3 if size >= 32 else 4 if size >= 20 else 5
    m = edge + rim
    soft = '' if _small else '<feTurbulence type="fractalNoise" baseFrequency=".9" numOctaves="2" seed="4"/><feColorMatrix values="0 0 0 0 1  0 0 0 0 1  0 0 0 0 1  0 0 0 .10 -.03" result="g"/><feComposite in="g" in2="SourceAlpha" operator="in" result="gr"/>'
    defs = ('<filter id="s" x="-20%" y="-20%" width="140%" height="150%"><feDropShadow dx="0" dy="3.5" stdDeviation="3" flood-color="#0a0424" flood-opacity=".5"/></filter>'
            '<filter id="l" filterUnits="userSpaceOnUse" x="-60" y="-60" width="380" height="380"><feDropShadow dx="0" dy="3.5" stdDeviation="3" flood-color="#0a0424" flood-opacity=".5"/></filter>'
            f'<filter id="o" x="-15%" y="-15%" width="130%" height="130%" color-interpolation-filters="sRGB"><feMorphology in="SourceAlpha" operator="dilate" radius="{edge}"/><feGaussianBlur stdDeviation="1.2"/>'
            '<feComponentTransfer><feFuncA type="linear" slope="4" intercept="-1.5"/></feComponentTransfer><feComposite in2="SourceAlpha" operator="over" result="q"/><feFlood flood-color="#fff3dc"/><feComposite in2="q" operator="in" result="edge"/>'
            f'<feMorphology in="q" operator="dilate" radius="{rim}"/><feGaussianBlur stdDeviation="{rim * .6:.1f}"/><feColorMatrix values="0 0 0 0 .10  0 0 0 0 .05  0 0 0 0 .28  0 0 0 .55 0" result="rim"/>'
            + soft + '<feMerge><feMergeNode in="rim"/><feMergeNode in="edge"/><feMergeNode in="SourceGraphic"/>' + ('' if _small else '<feMergeNode in="gr"/>') + '</feMerge></filter>')
    body = f'<g filter="url(#o)">{picture(base)}</g>'
    if badge:
        k = .54 if size > 24 else .62
        body += f'<g transform="translate({256 + m - (256 + m) * k:.1f} {256 + m - (256 + m) * k:.1f}) scale({k})"><g filter="url(#o)">{picture(badge)}</g></g>'
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{-m} {-m} {256 + 2 * m} {256 + 2 * m}" width="{size}" height="{size}"><defs>{defs}</defs>{body}</svg>'
