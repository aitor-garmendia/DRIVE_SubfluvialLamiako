"""Extrae las marcas viales (y senales R) de un IFC de corredor de Civil 3D: triangulos de la cara superior en UTM.

uso: python ifc_marcas.py entrada.ifc salida.npz
Codigos (nombre del elemento): C_M.2.x continua, D_M.1.x discontinua, T_M.4.2 ceda el paso, M-5.x flechas,
M-6.5 simbolo ceda, STOP, Diver/Conver cebreados; SE_Rxxx senales verticales (se guarda su posicion).
"""
import sys, re, time, json, numpy as np, ifcopenshell, ifcopenshell.geom, ifcopenshell.util.element as ue
RX = re.compile(r'^(C_M|D_M|T_M|M-\d|STOP|Diver|Conver|SE_R)')
t0 = time.time()
f = ifcopenshell.open(sys.argv[1]); print('abierto en %.0f s' % (time.time() - t0), flush=True)
st = ifcopenshell.geom.settings(); st.set(st.USE_WORLD_COORDS, True)
out = {}; meta = []
for p in f.by_type('IfcBuildingElementProxy'):
    nm = p.Name or ''
    if not RX.match(nm):
        continue
    try:
        sh = ifcopenshell.geom.create_shape(st, p)
    except Exception as e:
        print('sin geometria', nm, e); continue
    V = np.array(sh.geometry.verts).reshape(-1, 3); F = np.array(sh.geometry.faces).reshape(-1, 3)
    T = V[F]
    if not nm.startswith('SE_R'):
        n = np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0]); nz = n[:, 2] / (np.linalg.norm(n, axis=1) + 1e-12)
        T = T[nz > 0.5]
    code = re.sub(r'\s*\(.*$', '', nm)
    key = f'{len(meta)}'
    ps = ue.get_psets(p).get('ISTRAM', {})
    props = {k: ps.get(k) for k in ('Eje', 'PK inicial', 'PK final', 'Dimensión ancho', 'Longitud 3D', 'Longitud 3D trazos')}
    props['Lado'] = next((v for k, v in ps.items() if k.startswith('Lado')), None)
    out[key] = T.astype(np.float64); meta.append((key, code, nm, p.GlobalId, p.Description or "", json.dumps(props, ensure_ascii=False)))
np.savez_compressed(sys.argv[2], meta=np.array(meta), **out)
allv = np.vstack([v.reshape(-1, 3) for v in out.values() if len(v)])
print('elementos', len(meta), 'triangulos', sum(len(v) for v in out.values()), 'min', allv.min(0).round(1), 'max', allv.max(0).round(1),
      'en %.0f s' % (time.time() - t0))
