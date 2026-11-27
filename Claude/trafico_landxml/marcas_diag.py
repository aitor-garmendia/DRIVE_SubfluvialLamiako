import sys, json, math, collections, numpy as np
from scipy.spatial import cKDTree
sys.path.insert(0, '.'); import lxgeo
root = lxgeo.load(r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/TSL.xml')
ejes = {int(a.get('name')[3:]): a for a in root.iter(lxgeo.NS + 'Alignment')}
geo = {}
def eje(n):
    if n not in geo:
        G = np.array(lxgeo.sample_plan(ejes[n], 0.5)); geo[n] = (G, cKDTree(G[:, 1:3]))
    return geo[n]
M = []
for fn in ('marcas_artaza.npz', 'marcas_ballonti.npz'):
    z = np.load(fn)
    for row in z['meta']:
        M.append((row[1], json.loads(row[5]), z[row[0]], row[4]))
por_eje = collections.defaultdict(list)
for code, pr, T, desc in M:
    if code.startswith(('C_M', 'D_M', 'T_M')):
        por_eje[pr.get('Eje')].append((code, pr, T, desc))
print('ejes con marcas:', sorted(k for k in por_eje if k is not None))
print('sin eje en LandXML:', sorted(k for k in por_eje if k not in ejes))
for n in sorted(k for k in por_eje if k in ejes):
    G, kd = eje(n); filas = []
    for code, pr, T, desc in por_eje[n]:
        C = T.mean(1)[:, :2]
        d, i = kd.query(C)
        h = G[i, 3]; v = C - G[i, 1:3]
        off = v[:, 0] * np.sin(h) - v[:, 1] * np.cos(h)     # + derecha
        lon = v[:, 0] * np.cos(h) + v[:, 1] * np.sin(h)
        s = G[i, 0] + lon
        pk0, pk1 = pr['PK inicial'], pr['PK final']
        filas.append((code, pr['Lado'], np.median(off), off.min(), off.max(), s.min(), s.max(), pk0, pk1, np.abs(lon).max()))
    filas.sort(key=lambda r: r[2])
    print(f"Eje{n} {ejes[n].get('desc')}  ({len(filas)} lineas)")
    for code, lado, med, mn, mx, s0, s1, pk0, pk1, lmax in filas:
        print(f"   {code:9s} {str(lado)[:4]:4s} off med {med:6.2f} [{mn:6.2f},{mx:6.2f}]  s {s0:7.1f}-{s1:7.1f}  PK {pk0:7.1f}-{pk1:7.1f}  dPK {s0-pk0:+6.1f}/{s1-pk1:+6.1f}")
