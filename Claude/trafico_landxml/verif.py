import json, math, sys, numpy as np
sys.path.insert(0, '.'); import lxgeo
OX, OY, OZ = -49570891.2, 479653858.3, -6937.6
def ue(e, n, z): return np.array([e * 100 + OX, -n * 100 + OY, z * 100 + OZ])
r = lxgeo.load(r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/TSL.xml')
als = {a.get('name'): a for a in r.iter(lxgeo.NS + 'Alignment')}
d = json.load(open('ue_ifc.json', encoding='utf-8')); A = d['actors']
def axis_pts(nm, off):
    al = als[nm]; z = lxgeo.profile(al); out = []
    for s, e, n, h in lxgeo.sample_plan(al, 1.0):
        out.append(ue(e + off * math.sin(h), n - off * math.cos(h), z(s)))
    return np.array(out)
T = np.vstack([axis_pts('Eje30', 3.5), axis_pts('Eje31', 3.5)])
def report(name, sel):
    C = np.array([a['center'] for a in sel])
    D = np.sqrt(((C[:, None, :2] - T[None, :, :2]) ** 2).sum(-1)); i = D.argmin(1); dd = D[np.arange(len(C)), i]
    dz = C[:, 2] - T[i, 2]
    print(f"{name}: n={len(C)} dist planta al centro de calzada: media {dd.mean()/100:.2f} m, max {dd.max()/100:.2f} m | dz media {dz.mean()/100:.2f} m (min {dz.min()/100:.2f}, max {dz.max()/100:.2f})")
report('ventiladores', [a for a in A if 'Jet_Fan' in a['label']])
report('rociadores', [a for a in A if 'Rociadores' in a['label']])
fir = [a for a in A if 'FIRME' in a['label'] and a['extent'][2] < 200]
# firme: el centro de la caja vs eje; z de la cara superior
C = np.array([a['center'] for a in fir]); E = np.array([a['extent'] for a in fir])
D = np.sqrt(((C[:, None, :2] - T[None, :, :2]) ** 2).sum(-1)); i = D.argmin(1); dd = D[np.arange(len(C)), i]
near = dd < 1500
print('firmes cerca de los tubos', near.sum(), 'de', len(fir), '| z techo firme - rasante (m):', np.round(((C[near, 2] + E[near, 2]) - T[i[near], 2]) / 100, 2)[:20])
