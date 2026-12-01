"""Plano de cada glorieta de una red JSON (formato TrafficCircuitMap): anillos, entradas (verde) y salidas (rojo),
y la lista de uniones por angulo para comprobar que cada ramal entra y sale en su sitio.
Uso: python glorietas_plano.py red.json carpeta_salida"""
import json, math, sys
import numpy as np
import matplotlib; matplotlib.use('Agg')
import matplotlib.pyplot as plt
RED = sys.argv[1]; OUT = sys.argv[2]
d = json.load(open(RED, encoding='utf-8'))
P = {p['id']: p for p in d['piezas']}
G = {g['id']: g for g in d['glorietas']}
def xy(p): return np.array(p['pts'])[:, :2] / 100.0
def ang(C, q): return math.degrees(math.atan2(q[1] - C[1], q[0] - C[0])) % 360
# UE: X este, Y = -norte. Se dibuja en UE (Y hacia abajo) -> invertir eje y para ver en planta
for g in d['glorietas']:
    if g.get('outer'):
        continue
    inner = [x for x in d['glorietas'] if x.get('outer') == g['id']]
    rings = [g] + inner
    R = xy(P[g['ring']]); C = R.mean(0); rad = np.hypot(*(R - C).T).mean()
    fig, ax = plt.subplots(figsize=(11, 11))
    cols = ['k', 'gray', 'silver']
    print('====', g['id'], 'radio %.1f' % rad, 'carriles', len(rings))
    filas = []
    for k, r in enumerate(rings):
        A = xy(P[r['ring']]); ax.plot(A[:, 0], A[:, 1], color=cols[k % 3], lw=1)
        for e in r['entries']:
            p = P[e['lane']]; L = xy(p)
            ax.plot(L[:, 0], L[:, 1], color='g', lw=1.3)
            ax.annotate('', xy=L[-1], xytext=L[-4], arrowprops=dict(arrowstyle='->', color='g'))
            a = ang(C, L[-1]); filas.append((a, 'E%d' % k, e['lane'], p.get('next')))
            ax.text(*L[max(0, len(L) - 12)], e['lane'] + '>%d' % k, color='g', fontsize=7)
        for x in r['exits']:
            p = P[x]; L = xy(p)
            ax.plot(L[:, 0], L[:, 1], color='r', lw=1.3)
            ax.annotate('', xy=L[3], xytext=L[0], arrowprops=dict(arrowstyle='->', color='r'))
            a = ang(C, L[0]); filas.append((a, 'S%d' % k, x, None))
            ax.text(*L[min(len(L) - 1, 12)], x, color='r', fontsize=7)
    # otras piezas que tocan el anillo (prev/next) sin estar listadas
    ids = {r['ring'] for r in rings}
    for p in d['piezas']:
        if p['id'] in ids:
            continue
        if any(n in ids for n in p.get('next', [])):
            if not any(e['lane'] == p['id'] for r in rings for e in r['entries']):
                print('   NO LISTADA entra a anillo:', p['id'], '->', [n for n in p['next'] if n in ids])
    for q in d['piezas']:
        if q['id'] in ids:
            for n in q.get('next', []):
                if n not in ids and not any(n in r['exits'] for r in rings):
                    print('   NO LISTADA sale de', q['id'], '->', n)
    filas.sort()
    for a, t, i, nx in filas:
        print('   %6.1f  %-3s %-16s %s' % (a, t, i, nx or ''))
    ax.set_aspect('equal'); ax.invert_yaxis(); ax.set_title(g['id'])
    ax.set_xlim(C[0] - rad - 70, C[0] + rad + 70); ax.set_ylim(C[1] + rad + 70, C[1] - rad - 70)
    fig.savefig(OUT + '/' + g['id'] + '.png', dpi=110); plt.close(fig)
