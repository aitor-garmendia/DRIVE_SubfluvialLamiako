"""Dibujo en planta (UTM) de la red de carriles, los ejes del LandXML y las marcas viales de los IFC de trazado.

uso: python dibujar.py X Y semilado nombre [sin_marcas]   -> capturas/nombre.png
"""
import sys, os, math, numpy as np
import matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
from matplotlib.collections import PolyCollection
sys.path.insert(0, '.'); import red_landxml as R
import lxgeo
import red_marcas as RM
import red_tunel as RT
_modo = os.environ.get("RED", "marcas")
red = RT.generar() if _modo == "tunel" else (RM.generar() if _modo == "marcas" else R.generar()); piezas = red.piezas; ejes = red.ejes

CARRIL = '#c89600'
col = {'enlace': '#1060ff', 'mid': CARRIL, 'merge': '#e08000', 'aux': '#00a0a0', 'exit': CARRIL, 'approach': CARRIL,
       'ring': '#8000c0', 'rb_exit': '#c000c0', 'rb_approach': '#c000c0'}

def color_marca(code):
    if code.startswith('C_M'): return 'k'
    if code.startswith('D_M'): return '#707070'
    if code.startswith(('T_M', 'M-6', 'STOP')): return '#d00000'
    if code.startswith('M-5'): return '#ff3cc8'
    if code.startswith(('Diver', 'Conver')): return '#b07040'
    return None

MARCAS = []
for fn in ('marcas_artaza.npz', 'marcas_ballonti.npz'):
    if os.path.exists(fn):
        z = np.load(fn, allow_pickle=False)
        for row in z['meta']:
            MARCAS.append((row[1], z[row[0]]))

def fig(nombre, box, marcas=True):
    f, ax = plt.subplots(figsize=(16, 16), dpi=80)
    def dentro(T):
        return len(T) and T[:, :, 0].max() > box[0] and T[:, :, 0].min() < box[2] and T[:, :, 1].max() > box[1] and T[:, :, 1].min() < box[3]
    if marcas:
        polys = {}; senales = []
        for code, T in MARCAS:
            if not dentro(T):
                continue
            if code.startswith('SE_R'):
                c = T.reshape(-1, 3).mean(0); senales.append((code, c)); continue
            cc = color_marca(code)
            if cc:
                polys.setdefault(cc, []).extend(T[:, :, :2])
        for cc, P in polys.items():
            ax.add_collection(PolyCollection(P, facecolors=cc, edgecolors=cc, linewidths=0.7, zorder=1))
        for code, c in senales:
            if code in ('SE_R001', 'SE_R002'):
                ax.plot(c[0], c[1], 'v', mfc='w', mec='#d00000', ms=8, mew=2, zorder=5)
            elif code.startswith('SE_R3'):
                ax.plot(c[0], c[1], 'o', mfc='w', mec='#d00000', ms=8, mew=2, zorder=5)
                ax.text(c[0] + 2, c[1] + 2, code[3:], fontsize=7, color='#d00000', zorder=5)
    for p in piezas:
        P = np.array(p.pts)
        cc = col['enlace'] if p.kind == 'enlace' else col.get(p.role, 'k')
        ax.plot(P[:, 0], P[:, 1], '-', color=cc, lw=1.2, alpha=0.9, zorder=3)
        m = len(P) // 2
        if m + 1 < len(P):
            ax.annotate('', xy=P[m + 1, :2], xytext=P[m, :2], arrowprops=dict(arrowstyle='->', color=cc, lw=1), zorder=3)
        if p.open_end and not p.closed:
            ax.plot(P[-1, 0], P[-1, 1], 'rx', ms=9, mew=2, zorder=4)
        if p.source and not p.closed:
            ax.plot(P[0, 0], P[0, 1], 'o', mfc='none', mec='g', ms=8, mew=2, zorder=4)
        if p.merge_target is not None:
            ax.plot(P[-1, 0], P[-1, 1], 's', mfc='none', mec='#e08000', ms=7, zorder=4)
    # ejes en planta: verde = trazado actual (Para_Drive.xml), oliva = solo en TSL.xml (2022, p.ej. Eje30);
    # gris punteado = el mismo eje en TSL.xml cuando ha cambiado
    for e in ejes:
        ax.plot(e.pe, e.pn, '-.', color='#00a020' if e.nuevo is not None else '#a0a000', lw=1.3, zorder=2)
        if e.nuevo is not None:
            Gv = np.array(lxgeo.sample_plan(e.al, 1.0))
            ax.plot(Gv[:, 1], Gv[:, 2], ':', color='#909090', lw=1.0, zorder=2)
    for c in red.cruces:
        P = c['exits'][0].pts[0]; ax.plot(P[0], P[1], 'D', mfc='none', mec='k', ms=7, zorder=4)
    for e in ejes:
        i = len(e.pe) // 2
        if box[0] < e.pe[i] < box[2] and box[1] < e.pn[i] < box[3]:
            ax.text(e.pe[i], e.pn[i], e.name, fontsize=8, color='navy', zorder=6)
    ax.set_xlim(box[0], box[2]); ax.set_ylim(box[1], box[3]); ax.set_aspect('equal'); ax.grid(alpha=.3)
    ax.set_title(nombre + '\nverde raya-punto: eje actual (Para_Drive.xml), oliva: solo TSL.xml, gris punteado: eje viejo | amarillo: carril deducido | azul: curva de enlace | morado: glorieta | '
                 'naranja: incorporacion | cian: carril auxiliar\nmarcas IFC: negro continua, gris discontinua, rojo ceda/stop, '
                 'rosa flechas, marron cebreado | o roja R-301 velocidad, v roja R-1 ceda | x roja: final abierto, o verde: fuente', fontsize=10)
    f.tight_layout(); f.savefig('capturas/' + nombre + '.png'); plt.close(f)

if len(sys.argv) > 1:
    x, y, h = map(float, sys.argv[1:4]); fig(sys.argv[4], (x - h, y - h, x + h, y + h), marcas=len(sys.argv) < 6)
else:
    fig('norte_artaza', (499450, 4797350, 500450, 4798150))
    fig('sur_portu', (498000, 4794150, 499100, 4795100))
print('ok')
