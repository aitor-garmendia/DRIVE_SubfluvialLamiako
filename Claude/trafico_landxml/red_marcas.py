"""Red de carriles a partir de las MARCAS VIALES de los IFC de trazado (Istram 2025) + ejes del LandXML (2022).

El LandXML es anterior al IFC: su eje solo sirve para ordenar por PK, cortar en perpendicular y dar el sentido de
circulacion. La posicion de cada carril es el punto medio entre dos lineas longitudinales reales del mismo eje, y la
cota la de las propias marcas.
- Carril = hueco de 2,4 a 7 m entre dos lineas consecutivas, fuera de cebreados y de la mediana.
- Cambio de carril permitido solo si la linea que los separa es discontinua (D_M) la mayor parte del tramo.
- Glorietas: circulos ajustados a sus lineas; un carril de anillo por hueco. Se organizan por RAMALES (carriles que
  llegan juntos al anillo): cada ramal entra y sale dentro de su tramo de anillo. Las entradas de varios carriles van:
  derecho al anillo exterior, el resto a los interiores; carriles del anillo sin entradas se quitan. Linea de ceda
  (T_M.4.2) = stopline. Planos de comprobacion: glorietas_plano.py.
- Ejes sin marcas (los tubos): carriles de las secciones del LandXML, como antes.
"""
import math, re, json, collections, sys, os
import numpy as np
from scipy.spatial import cKDTree
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lxgeo
import red_landxml as RL
from red_landxml import Red, Pieza, ang, PASO

AQUI = os.path.dirname(os.path.abspath(__file__))
NPZ = [os.path.join(AQUI, 'marcas_artaza.npz'), os.path.join(AQUI, 'marcas_ballonti.npz')]
EXCLUIR_EJES = {109}           # bidegorri
GAP_MIN, GAP_MAX = 2.4, 7.0
MEDIANA_MAX_M = 8.0
AVANCE_ANILLO_M = (3.0, 4.5, 6.0, 8.0, 10.0, 12.0, 15.0, 18.0, 21.0, 25.0, 30.0)   # desde donde el rumbo corta el anillo
RADIO_UNION_M = 12.0          # radio buscado en la curva de entrada/salida de glorieta (como mucho)...
RADIO_UNION_REL = 0.3         # ...o 0,3 veces el radio del anillo en las pequenas...
RADIO_UNION_MIN_M = 6.0       # ...pero no menos de esto
RETRO_CARRIL_M = (0.0, 4.0, 8.0, 12.0)   # la curva de union puede empezar (o acabar) esto antes en el carril
RAMAL_ANG_DEG = 20.0          # carriles del mismo tipo que llegan al anillo a menos de esto: el mismo ramal
DESDOBLE_S = 2.2             # s que dura el paso al carril que nace (43 m a 70 km/h)
DESDOBLE_RESTO_M = 42.0       # lo que le queda al carril que nace (LARGO_DESPL_CM de ajuste_firme)
INCORP_JUNTO_M = 40.0         # carril que se pierde: va al lado de su destino al menos esto
INCORP_HUECO_M = 20.0         # y al destino le queda esto por delante donde se acaba el carril
VECINO_TARDE_M = 15.0         # vecino que empieza mas tarde que esto: hasta ahi no hay cambio de carril hacia el


def tipo(code):
    if code.startswith('C_M'): return 'C'
    if code.startswith('D_M'): return 'D'
    if code.startswith('T_M'): return 'T'
    if code.startswith(('Diver', 'Conver')): return 'X'
    return None


def cargar_marcas():
    M = []
    for fn in NPZ:
        z = np.load(fn)
        for row in z['meta']:
            code, desc, pr = row[1], row[4], json.loads(row[5])
            m = re.search(r'\(E(\d+)\)', desc)
            eje = int(m.group(1)) if m else pr.get('Eje')
            T = z[row[0]]
            if not len(T):
                continue
            M.append({'code': code, 'tipo': tipo(code), 'eje': eje, 'lado': pr.get('Lado'), 'T': T,
                      'P': T.mean(1)})
    return M


def ajusta_circulo(P):
    x, y = P[:, 0], P[:, 1]
    A = np.c_[2 * x, 2 * y, np.ones(len(x))]; b = x * x + y * y
    cx, cy, c = np.linalg.lstsq(A, b, rcond=None)[0]
    return np.array([cx, cy]), math.sqrt(c + cx * cx + cy * cy)


class RedMarcas(Red):
    def __init__(self, path):
        super().__init__(path)
        self.marcas = cargar_marcas()
        X = np.vstack([m['P'] for m in self.marcas if m['tipo'] == 'X']) if any(m['tipo'] == 'X' for m in self.marcas) else np.zeros((0, 3))
        self.kd_cebreado = cKDTree(X[:, :2]) if len(X) else None
        Y = np.vstack([m['P'] for m in self.marcas if m['tipo'] == 'T'])
        self.kd_ceda = cKDTree(Y[:, :2]); self.ceda_pts = Y
        self.anillos_extra = {}     # ring exterior -> [anillos interiores]

    # ------------------------------------------------------------------ construccion
    def construir(self):
        por_eje = collections.defaultdict(list)
        for m in self.marcas:
            if m['tipo'] in ('C', 'D') and m['eje'] not in EXCLUIR_EJES:
                por_eje[m['eje']].append(m)
        self.con_marcas = set()
        for eje in self.ejes:
            n = int(eje.name[3:])
            if n not in por_eje:
                continue
            if eje.anillo:
                self._anillo_marcas(eje, por_eje[n])
            else:
                self._eje_marcas(eje, por_eje[n])
            self.con_marcas.add(eje.name)
        # ejes sin marcas: carriles de las secciones (tubos)
        resto = [e for e in self.ejes if e.name not in self.con_marcas]
        guard = self.ejes; self.ejes = resto
        super().construir()
        self.ejes = guard

    def _proyecta(self, eje, P):
        G = getattr(eje, '_G', None)
        if G is None:
            G = np.c_[eje.ps, eje.pe, eje.pn, eje.ph]; eje._G = G; eje._kd = cKDTree(G[:, 1:3])
        d, i = eje._kd.query(P[:, :2])
        h = G[i, 3]; v = P[:, :2] - G[i, 1:3]
        off = v[:, 0] * np.sin(h) - v[:, 1] * np.cos(h)
        lon = v[:, 0] * np.cos(h) + v[:, 1] * np.sin(h)
        return G[i, 0] + lon, off

    def _lineas(self, eje, marcas):
        """Cada linea -> tramos (s, o, z) interpolables."""
        L = []
        for m in marcas:
            s, o = self._proyecta(eje, m['P'])
            z = m['P'][:, 2]
            k = np.argsort(s); s, o, z = s[k], o[k], z[k]
            b = np.floor(s).astype(int)
            ub, idx = np.unique(b, return_index=True)
            sb = np.array([np.median(s[i:j]) for i, j in zip(idx, list(idx[1:]) + [len(s)])])
            ob = np.array([np.median(o[i:j]) for i, j in zip(idx, list(idx[1:]) + [len(s)])])
            zb = np.array([np.median(z[i:j]) for i, j in zip(idx, list(idx[1:]) + [len(s)])])
            hueco = 3.5 if m['tipo'] == 'C' else 14.0
            cortes = np.nonzero(np.diff(sb) > hueco)[0] + 1
            for a, bb in zip([0] + list(cortes), list(cortes) + [len(sb)]):
                if bb - a >= 2:
                    L.append({'tipo': m['tipo'], 's': sb[a:bb], 'o': ob[a:bb], 'z': zb[a:bb], 'lado': m['lado'], 'code': m['code']})
        # encadenar trozos de la misma linea (elementos seguidos, huecos de discontinua, bocas de acceso < 20 m)
        L.sort(key=lambda l: l['s'][0])
        usado = [False] * len(L); out = []
        for i, l in enumerate(L):
            if usado[i]:
                continue
            cur = {k: (v.copy() if isinstance(v, np.ndarray) else v) for k, v in l.items()}; usado[i] = True
            while True:
                mejor = None
                for j in range(len(L)):
                    if usado[j]:
                        continue
                    m = L[j]; ds = m['s'][0] - cur['s'][-1]
                    if -1.0 <= ds <= 20.0 and abs(m['o'][0] - cur['o'][-1]) < 0.4 and m['lado'] == cur['lado']:
                        if mejor is None or ds < mejor[0]:
                            mejor = (ds, j)
                if mejor is None:
                    break
                m = L[mejor[1]]; usado[mejor[1]] = True
                k = m['s'] > cur['s'][-1]
                if cur['tipo'] != m['tipo'] and 'C' in (cur['tipo'], m['tipo']):
                    # tipo por estacion: se guarda el de cada tramo
                    cur.setdefault('tipos', np.array([cur['tipo']] * len(cur['s'])))
                cur['s'] = np.r_[cur['s'], m['s'][k]]; cur['o'] = np.r_[cur['o'], m['o'][k]]; cur['z'] = np.r_[cur['z'], m['z'][k]]
                if 'tipos' in cur:
                    cur['tipos'] = np.r_[cur['tipos'], np.array([m['tipo']] * int(k.sum()))]
            out.append(cur)
        return out

    def _eje_marcas(self, eje, marcas):
        L = self._lineas(eje, marcas)
        if not L:
            return
        s0 = min(l['s'][0] for l in L); s1 = max(l['s'][-1] for l in L)
        s0 = max(s0, eje.ps[0]); s1 = min(s1, eje.ps[-1])
        if s1 - s0 < RL.MIN_TRAMO:
            return
        S = np.arange(math.floor(s0), s1 + 0.01, PASO)
        doble = eje.doble or any('I' in sec[1] for sec in eje.secs)
        filas = []
        for s in S:
            cortes = []
            for l in L:
                if l['s'][0] <= s <= l['s'][-1]:
                    tp = l['tipos'][min(len(l['s']) - 1, int(np.searchsorted(l['s'], s)))] if 'tipos' in l else l['tipo']
                    cortes.append((float(np.interp(s, l['s'], l['o'])), tp, float(np.interp(s, l['s'], l['z'])), l['lado'], l['code']))
            cortes.sort()
            ded = []
            for c in cortes:
                if ded and c[0] - ded[-1][0] < 0.35:
                    if c[1] == 'C':
                        ded[-1] = (ded[-1][0], 'C', *ded[-1][2:])
                    continue
                ded.append(c)
            corte_mediana = None; mediana = None
            if doble:
                # separacion de sentidos segun el lado del eje NUEVO (propiedad de cada linea)
                for a, b in zip(ded, ded[1:]):
                    if str(a[3]).startswith('Izq') and str(b[3]).startswith('Der'):
                        borde = lambda c: c[4].startswith(('C_M.2.5', 'C_M.2.6'))
                        if borde(a) and borde(b) and b[0] - a[0] <= MEDIANA_MAX_M:
                            mediana = (a[0], b[0]); corte_mediana = (a[0] + b[0]) / 2
                        elif borde(a) and borde(b):
                            # dos bordes a mas de 8 m sin nada entre medias: faltan lineas (Eje104 PK 52), no es mediana
                            corte_mediana = None
                        else:
                            corte_mediana = a[0] if not borde(a) else b[0]
                        break
            filas.append([s, ded, mediana, corte_mediana])
        # Estaciones sin mediana de verdad (dos bordes continuos): junto a una glorieta el "Lado eje" de las marcas no es
        # fiable (Eje104 PK 34-55: la calzada de salida viene como "Izq") y el eje nuevo va por el centro del anillo.
        # Si a <= 40 m hay una estacion con mediana de dos bordes y el corte difiere en mas de 1,5 m, manda esa mediana.
        con = [(f[0], f[3]) for f in filas if f[2] is not None]
        for f in filas:
            if f[2] is not None:
                continue
            cerca = min(con, key=lambda c: abs(c[0] - f[0])) if con else None
            if cerca and abs(cerca[0] - f[0]) <= 40.0 and (f[3] is None or abs(f[3] - cerca[1]) > 1.5):
                f[3] = cerca[1]
            elif f[3] is None:
                f[3] = 0.0
        estaciones = []
        for s, ded, mediana, corte_mediana in filas:
            e, nn, h = eje.plano(s)
            nx, ny = math.sin(h), -math.cos(h)
            lanes = []
            for a, b in zip(ded, ded[1:]):
                g = b[0] - a[0]
                if mediana is not None and a[0] == mediana[0]:
                    continue
                if (doble and a[0] < corte_mediana < b[0] and a[4].startswith(('C_M.2.5', 'C_M.2.6'))
                        and b[4].startswith(('C_M.2.5', 'C_M.2.6'))):
                    continue    # hueco entre dos bordes que contiene el corte de sentidos: la mediana, no un carril
                if not (GAP_MIN <= g <= GAP_MAX):
                    continue
                om = (a[0] + b[0]) / 2
                if self.kd_cebreado is not None and self.kd_cebreado.query_ball_point([e + om * nx, nn + om * ny], 1.5):
                    continue
                lanes.append([a[0], b[0], a[2], b[2], a[1], b[1]])
            for ln in lanes:
                ln.append('I' if doble and (ln[0] + ln[1]) / 2 < corte_mediana else 'D')
            estaciones.append((s, lanes))
        self._pistas(eje, estaciones)

    def _pistas(self, eje, estaciones):
        """Sigue los huecos de estacion en estacion -> pistas (carriles) con sus enlaces."""
        pistas = []; activas = []     # activas: [(pista, intervalo)]
        prev_s = None
        for s, lanes in estaciones:
            if prev_s is None or s - prev_s > PASO * 1.5:
                activas = []
            nuevas = []
            ov = {}
            for i, (t, iv) in enumerate(activas):
                for j, ln in enumerate(lanes):
                    if ln[6] != t['dir']:
                        continue
                    o = min(iv[1], ln[1]) - max(iv[0], ln[0])
                    if o > 0.4 * min(iv[1] - iv[0], ln[1] - ln[0]):
                        ov.setdefault(('a', i), []).append(j); ov.setdefault(('l', j), []).append(i)
            for j, ln in enumerate(lanes):
                ants = ov.get(('l', j), [])
                if len(ants) == 1 and len(ov.get(('a', ants[0]), [])) == 1:
                    t = activas[ants[0]][0]
                else:
                    t = {'id': len(pistas), 'dir': ln[6], 'st': [], 'prev': [activas[i][0]['id'] for i in ants]}
                    pistas.append(t)
                t['st'].append((s, *ln[:6]))
                nuevas.append((t, (ln[0], ln[1])))
            activas = nuevas; prev_s = s
        # vecinos por estacion (en el sentido de las o crecientes)
        vec = collections.defaultdict(collections.Counter)
        for s, lanes in estaciones:
            pass
        # indice rapido: por estacion, pistas presentes ordenadas
        por_s = collections.defaultdict(list)
        for t in pistas:
            for st in t['st']:
                por_s[round(st[0], 3)].append((st[1], st[2], st[5], st[6], t))
        for s, L in por_s.items():
            L.sort(key=lambda x: x[0])
            for (a0, b0, ka0, kb0, t0), (a1, b1, ka1, kb1, t1) in zip(L, L[1:]):
                if abs(b0 - a1) < 0.4 and t0['dir'] == t1['dir']:
                    vec[(t0['id'], '+')][(t1['id'], kb0)] += 1
                    vec[(t1['id'], '-')][(t0['id'], kb0)] += 1
        # pistas cortas fuera (puenteando enlaces)
        largo = {t['id']: (t['st'][-1][0] - t['st'][0][0] + PASO) for t in pistas}
        vivo = {t['id']: largo[t['id']] >= RL.MIN_TRAMO for t in pistas}
        sig = collections.defaultdict(list)
        for t in pistas:
            for p in t['prev']:
                sig[p].append(t['id'])
        def prevs_vivos(tid, seen=()):
            out = []
            for p in pistas[tid]['prev']:
                if vivo[p]: out.append(p)
                elif p not in seen: out += prevs_vivos(p, seen + (p,))
            return out
        piezas = {}
        for t in pistas:
            if not vivo[t['id']]:
                continue
            st = t['st']
            om = np.array([(x[1] + x[2]) / 2 for x in st]); zm = np.array([(x[3] + x[4]) / 2 for x in st])
            if len(om) >= 5:
                # mediana de 5: quita picos de una o dos estaciones (zigzag de 3-8 m al nacer Eje65D_M4)
                om = np.array([np.median(om[max(0, i - 2):i + 3]) for i in range(len(om))])
            if len(om) >= 3:
                om[1:-1] = (om[:-2] + om[1:-1] + om[2:]) / 3
            pts = []; hs = []
            for (s, *_), o, z in zip(st, om, zm):
                e, nn, h = eje.plano(s)
                pts.append((e + o * math.sin(h), nn - o * math.cos(h), float(z))); hs.append(h)
            if t['dir'] == 'I':
                pts = pts[::-1]; hs = [h + math.pi for h in hs[::-1]]
            p = self.nueva(f"{eje.name}{t['dir']}_M{t['id']}", eje, pts, hs, eje.speed)
            p.carr = t['dir']; p.tramo = 1000 + t['id']; p.marcas = True
            p.ancho = float(np.median([x[2] - x[1] for x in st]))
            piezas[t['id']] = p
        # enlaces entre pistas (en sentido de circulacion)
        for t in pistas:
            if t['id'] not in piezas:
                continue
            for pid in prevs_vivos(t['id']):
                a, b = piezas[pid], piezas[t['id']]
                if t['dir'] == 'I':
                    a, b = b, a
                self.link(a, b)
        # varios que confluyen en uno: el de mas solape sigue, el resto se incorpora (si es contiguo)
        for p in list(piezas.values()):
            if len(p.prev) >= 2:
                prevs = sorted(p.prev, key=lambda q: np.hypot(*(q.p1[:2] - p.p0[:2])))
                for q in prevs[1:]:
                    if np.hypot(*(q.p1[:2] - prevs[0].p1[:2])) < 5.0:
                        self.unlink(q, p); self.pend_drop.append((q, prevs[0]))
        # vecinos y permiso de cambio de carril
        for t in pistas:
            if t['id'] not in piezas:
                continue
            p = piezas[t['id']]
            for lado in '+-':
                c = vec.get((t['id'], lado))
                if not c:
                    continue
                (nid, kind), n = max(c.items(), key=lambda kv: kv[1])
                tot = sum(v for (i2, _), v in c.items() if i2 == nid)
                disc = sum(v for (i2, k2), v in c.items() if i2 == nid and k2 == 'D')
                q = piezas.get(nid)
                if q is None or disc < 0.5 * tot:
                    continue
                derecha = (lado == '+') == (t['dir'] == 'D')
                if derecha: p.right = q
                else: p.left = q
        # carriles que acaban/nacen junto a otro que sigue: incorporacion / desdoble
        for t in pistas:
            if t['id'] not in piezas:
                continue
            p = piezas[t['id']]
            ini, fin = (t['st'][0], t['st'][-1]) if t['dir'] == 'D' else (t['st'][-1], t['st'][0])
            for (key, est, es_fin) in ((t['id'], fin, True), (t['id'], ini, False)):
                c = vec.get((t['id'], '+')) or collections.Counter(); c2 = vec.get((t['id'], '-')) or collections.Counter()
                vecinos = [piezas[i] for (i, _), _ in (c + c2).most_common() if i in piezas]
                if not vecinos:
                    continue
                v = vecinos[0]
                V = np.array(v.pts); seg = np.r_[0, np.cumsum(np.hypot(np.diff(V[:, 0]), np.diff(V[:, 1])))]
                if es_fin and not p.next:
                    i = int(np.hypot(V[:, 0] - p.p1[0], V[:, 1] - p.p1[1]).argmin())
                    if seg[-1] - seg[i] >= 20.0:
                        self.pend_drop.append((p, v))
                if not es_fin and not p.prev:
                    i = int(np.hypot(V[:, 0] - p.p0[0], V[:, 1] - p.p0[1]).argmin())
                    if seg[i] >= 20.0:
                        self.pend_new.append((p, v, v))

    def _anillo_marcas(self, eje, marcas):
        lin = [m for m in marcas if m['tipo'] in ('C', 'D')]
        fits = []
        for m in lin:
            c, r = ajusta_circulo(m['P'])
            ang_span = np.ptp(np.unwrap(np.sort(np.arctan2(m['P'][:, 1] - c[1], m['P'][:, 0] - c[0]))))
            fits.append((m, c, r, len(m['P'])))
        # centro: el de las lineas largas (las que dan casi toda la vuelta)
        largas = [f for f in fits if f[3] > 200] or fits
        C = np.median(np.array([f[1] for f in largas]), axis=0)
        radios = []
        for m, c, r, n in fits:
            rr = np.hypot(m['P'][:, 0] - C[0], m['P'][:, 1] - C[1])
            radios.append((float(np.median(rr)), m['tipo'], m))
        radios.sort(key=lambda x: x[0])
        ded = []
        for r, k, m in radios:
            if ded and r - ded[-1][0] < 0.5:
                continue
            ded.append((r, k, m))
        if len(ded) >= 2 and ded[0][1] == 'D':
            w = ded[1][0] - ded[0][0]
            if GAP_MIN <= w <= GAP_MAX and ded[0][0] - w > 8.0:
                ded.insert(0, (ded[0][0] - w, 'isleta', ded[0][2]))
                self.notas.append(f"anillo {eje.name}: la linea mas interior es discontinua -> carril junto a la isleta sin linea pintada")
        zs = np.vstack([m['P'] for _, _, m in ded])
        ang_z = np.arctan2(zs[:, 1] - C[1], zs[:, 0] - C[0])
        anillos = []
        for (r0, k0, _), (r1, k1, _) in zip(ded, ded[1:]):
            g = r1 - r0
            if not (GAP_MIN <= g <= GAP_MAX):
                continue
            rm = (r0 + r1) / 2
            n = max(36, int(2 * math.pi * rm / 3.0))
            pts = []; hs = []
            for i in range(n):
                a = 2 * math.pi * i / n            # antihorario
                d = np.abs(((ang_z - a + math.pi) % (2 * math.pi)) - math.pi)
                z = float(np.median(zs[np.argsort(d)[:8], 2]))
                pts.append((C[0] + rm * math.cos(a), C[1] + rm * math.sin(a), z)); hs.append(a + math.pi / 2)
            pts.append(pts[0]); hs.append(hs[0] + 2 * math.pi)
            anillos.append((rm, pts, hs))
        anillos.sort(key=lambda x: -x[0])          # exterior primero
        self.notas.append(f"anillo {eje.name}: centro ({C[0]:.1f}, {C[1]:.1f}), radios de lineas {[round(r, 1) for r, _, _ in ded]}, {len(anillos)} carriles")
        piezas = []
        for i, (rm, pts, hs) in enumerate(anillos):
            p = self.nueva(f"{eje.name}_anillo{i}", eje, pts, hs, eje.speed)
            p.role = 'ring'; p.closed = True; p.radio = rm; p.nivel = i
            piezas.append(p)
        if piezas:
            self.anillos_extra[piezas[0].id] = piezas[1:]

    def mas_cercano(self, P, h, excl, max_d, max_dz=1.5, max_ang=35, ventana=None):
        x = next(iter(excl))
        if x in getattr(self, '_proteger', ()):
            return None
        if getattr(x, 'marcas', False):
            otros = {L for L in self.piezas if getattr(L, 'marcas', False) and L.eje is x.eje and L.carr == x.carr}
            excl = set(excl) | otros
        return super().mas_cercano(P, h, excl, max_d, max_dz, max_ang, ventana)

    # ------------------------------------------------------------------ enlaces
    def enlazar(self):
        # carriles que nacen a mitad de otro del mismo eje (desdoble): se resuelven al final, no como en las secciones
        nuevos = [(p, v) for (p, v, _) in self.pend_new if getattr(p, 'marcas', False)]
        self.pend_new = [e for e in self.pend_new if not getattr(e[0], 'marcas', False)]
        self._proteger = {p for p, _ in nuevos}
        self.nuevos_marcas = nuevos     # Red.enlazar (paso B2) los empalma con un final alineado justo detras
        # los anillos interiores no reciben enlaces de Red.enlazar (solo el exterior)
        interiores = [q for v in self.anillos_extra.values() for q in v]
        for q in interiores:
            q.closed = False; q._oculto = True; self.piezas.remove(q)
        super().enlazar()
        vivos = {q for v in self.anillos_extra.values() for q in v}     # _glorieta quita los que no usa nadie
        for q in interiores:
            if q in vivos:
                q.closed = True; self.piezas.append(q)
        self._desdobles(nuevos)
        self._carriles_que_se_pierden()
        self._lado_incorporaciones()
        self._dedup()
        self._vecinos_parciales()
        self._vecinos_que_acaban()
        self._reajustar_incorporaciones()
        self._vecinos_lejanos()
        self._validar_referencias()
        self._stoplines()       # despues de validar: la linea de ceda se busca en la pieza que de verdad llega al anillo

    def _vecinos_que_acaban(self):
        """El vecino (left/right) se acaba bastante antes que la pieza y sigue en otra: Eje81D_M1 (134 m) tenia a la
        izquierda a Eje81D_M0 (20 m), que sigue como Eje81D_M0b. El vecino vale para toda la pieza, asi que quien se
        cambiaba en el metro 15 caia en un carril a punto de acabarse y se quedaba atravesado. La pieza se parte donde
        acaba el vecino y el segundo trozo toma como vecino la continuacion que va a su lado (o ninguno)."""
        cambios = 0
        for p in list(self.piezas):
            for lado in ('left', 'right'):
                q = getattr(p, lado)
                if q is None or p.closed or p not in self.piezas or q not in self.piezas:
                    continue
                A = np.array(p.pts); acum = np.r_[0, np.cumsum(np.hypot(np.diff(A[:, 0]), np.diff(A[:, 1])))]
                d1 = np.hypot(A[:, 0] - q.p1[0], A[:, 1] - q.p1[1]); k = int(d1.argmin())
                if d1[k] > 6.0 or acum[k] < 5.0 or acum[-1] - acum[k] <= VECINO_TARDE_M or k >= len(A) - 2:
                    continue          # el vecino llega casi al final (o no esta al lado cuando acaba)
                if q.merge_target is p or q.role == 'merge' or not q.next:
                    continue          # el vecino se pierde aqui (Eje104D_M8 junto a M7): partir p dejaba su incorporacion
                                      # apuntando al trozo que empieza donde el acaba
                sig = None            # continuacion del vecino que sigue al lado de p
                for n in q.next:
                    if n.closed or n not in self.piezas or len(n.pts) < 2:
                        continue
                    B = np.array(n.pts); m = min(len(B) - 1, max(1, len(B) // 3))
                    dd = np.hypot(A[k:, 0] - B[m, 0], A[k:, 1] - B[m, 1]); i = int(dd.argmin())
                    if 2.0 <= dd[i] <= 5.0 and ang(n.heads[m], p.heads[k + i]) < math.radians(25):
                        sig = n
                        break
                if sig is None:
                    continue          # sin continuacion al lado no se gana nada partiendo
                pa, pb = self.cortar(p, k)
                setattr(pb, lado, sig)
                otro = 'right' if lado == 'left' else 'left'
                if sig is not None and getattr(sig, otro) in (pa, None):
                    setattr(sig, otro, pb)
                opp = {'left': 'right', 'right': 'left'}
                for r in list(self.piezas):     # quien tenia a p de vecino (salvo q, que solo va junto a pa)
                    if r is sig or r is q:
                        continue
                    for lr in ('left', 'right'):
                        if getattr(r, lr) is not pa:
                            continue
                        R = np.array(r.pts); racum = np.r_[0, np.cumsum(np.hypot(np.diff(R[:, 0]), np.diff(R[:, 1])))]
                        dj = np.hypot(R[:, 0] - pb.p0[0], R[:, 1] - pb.p0[1]); jr = int(dj.argmin())
                        if dj[jr] <= 6.0 and racum[jr] >= 5.0 and racum[-1] - racum[jr] >= 5.0 and 1 <= jr < len(R) - 1:
                            # r va al lado de las dos partes: se parte tambien, cada trozo con la suya
                            ra, rb = self.cortar(r, jr)
                            setattr(ra, lr, pa); setattr(rb, lr, pb)
                            if getattr(pb, opp[lr]) is ra:
                                setattr(pb, opp[lr], rb)
                        else:
                            setattr(r, lr, self._parte_cercana(R[len(R) // 2], pa, pb))
                cambios += 1
                self.notas.append(f"vecino {lado} de {p.id}: {q.id} acaba a los {acum[k]:.0f} m, se parte; luego "
                                  f"{sig.id if sig else 'ninguno'}")
        return cambios

    def _desdobles(self, nuevos):
        for p, v in nuevos:
            if p.prev or p not in self.piezas or v not in self.piezas:
                continue
            V = np.array(v.pts); d = np.hypot(V[:, 0] - p.p0[0], V[:, 1] - p.p0[1]); i = int(d.argmin())
            back = int(math.ceil(max(10.0, 5.0 * float(d[i])) / PASO)); j = i - back
            if j < 1:
                continue
            # El cambio de carril se reparte segun la velocidad: 5 m por metro de lado son 16 m a 70 km/h (R 35 m) y en
            # Eje70D_M3 los coches se pasaban y se caian por el borde, a 1,6 m del centro (10-20 por prueba). Se toma del
            # principio de p mientras siga siendo carril largo (por debajo, ajuste_firme lo trata como pieza corta y le
            # mete un vaiven) y el resto de mas atras, donde el carril ya se va ensanchando.
            largo = DESDOBLE_S * min(v.speed, p.speed) / 3.6
            delante = int(max(0.0, min(largo - back * PASO, p.length() - DESDOBLE_RESTO_M)) / PASO)
            back = max(back, min(int(math.ceil(largo / PASO)) - delante, i // 2)); j = i - back
            if delante > 0:
                self.notas.append(f"desdoble {p.id}: empieza {delante * PASO:.0f} m mas adelante")
                p.pts = p.pts[delante:]; p.heads = p.heads[delante:]
            Va, Vb = self.cortar(v, j)
            c = self.enlace(Va.pts[-1], Va.heads[-1], p.pts[0], p.heads[0], f"E_{Va.id}_{p.id}", min(Va.speed, p.speed))
            Va.next_w[Va.next.index(Vb)] = 0.7
            self.link(Va, c, 0.3); self.link(c, p)
            p.source = False; p.role = 'aux'

    def _reajustar_incorporaciones(self):
        """Carril que se pierde: rol 'merge' aunque haya nacido como desdoble ('aux' de _desdobles lo pisaba y el plugin
        lo trataba como final de carril: Eje70D_M3, 11 coches siguiendo recto en 5 min). Y el destino, en la pieza que
        de verdad tiene al lado al final (tras partir piezas podia quedar en un trozo que acaba justo ahi)."""
        # Carril que se aparta de su "destino" (doble linea continua entre los dos): no se incorpora, es una salida que
        # sigue fuera de lo dibujado (Eje70D_M6: 3,6 m de M5 al empezar y 5,9 al acabar).
        for p in self.piezas:
            t = p.merge_target
            if t is None or p.next or p.closed or not getattr(p, 'marcas', False):
                continue
            T = np.array(t.pts)[:, :2]
            d0, d1 = (float(np.hypot(*(T - q[:2]).T).min()) for q in (p.p0, p.p1))
            if d1 > 4.8 and d1 - d0 > 1.5:
                self.notas.append(f"{p.id}: se aparta de {t.id} ({d0:.1f} -> {d1:.1f} m), es una salida")
                p.merge_target = None; p.role = 'exit'; p.open_end = True
                for lr in ('left', 'right'):
                    if getattr(p, lr) is t:
                        setattr(p, lr, None)
                    if getattr(t, lr) is p:
                        setattr(t, lr, None)
        for p in self.piezas:
            t = p.merge_target
            if t is None and not p.next and not p.closed and p.role == 'aux':
                p.role = 'exit'; p.open_end = True          # auxiliar que no se incorpora a nada: sumidero
                continue
            if t is None or p.next:
                continue
            cand = [t] + [n for n in t.next if not n.closed] + [m for n in t.next if not n.closed for m in n.next if not m.closed]
            best = None
            for L in cand:
                if L not in self.piezas:
                    continue
                A = np.array(L.pts); d = np.hypot(A[:, 0] - p.p1[0], A[:, 1] - p.p1[1]); i = int(d.argmin())
                resto = float(np.sum(np.hypot(np.diff(A[i:, 0]), np.diff(A[i:, 1]))))
                clave = (resto < 10.0, float(d[i]))
                if best is None or clave < best[0]:
                    best = (clave, L)
            if best and best[1] is not t:
                # El destino nuevo tiene que ir al lado de p. Eje73D_M2b acaba a la vez que su vecino Eje73D_M6 y se le
                # daba Eje71D_M2, que empieza 10 m despues: los coches se pasaban a el a 150 m de su comienzo. Si t va al
                # lado y el nuevo no, se queda t y p se acorta para que al final quede sitio donde meterse.
                j_t = self._junto(p, t)
                if len(j_t) * PASO >= INCORP_JUNTO_M and len(self._junto(p, best[1])) * PASO < INCORP_HUECO_M:
                    A = np.array(t.pts); P = np.array(p.pts)
                    resto = np.r_[np.cumsum(np.hypot(np.diff(A[:, 0]), np.diff(A[:, 1]))[::-1])[::-1], 0.0]
                    cab = [k for k in j_t if resto[int(np.hypot(A[:, 0] - P[k, 0], A[:, 1] - P[k, 1]).argmin())] >= INCORP_HUECO_M]
                    if cab and cab[-1] >= 10:
                        k = cab[-1]
                        self.notas.append(f"{p.id}: se queda con {t.id} y se acorta {(len(P) - 1 - k) * PASO:.0f} m")
                        p.pts = p.pts[:k + 1]; p.heads = p.heads[:k + 1]
                        p.role = 'merge'; p.open_end = False
                        self._lado_de(p, t)
                        continue
                self.notas.append(f"{p.id}: se incorpora a {best[1].id} en vez de {t.id}")
                for lr in ('left', 'right'):
                    if getattr(p, lr) is t:
                        setattr(p, lr, best[1])
                p.merge_target = best[1]
            p.role = 'merge'; p.open_end = False

    def _junto(self, p, q):
        """Indices de los puntos de p con q al lado (menos de 5 m, misma cota), sin contar la proyeccion en las puntas."""
        A = np.array(q.pts); out = []
        for k, P in enumerate(p.pts):
            d = np.hypot(A[:, 0] - P[0], A[:, 1] - P[1]); i = int(d.argmin())
            if d[i] <= 5.0 and abs(A[i, 2] - P[2]) <= 1.5:
                out.append(k)
        return out

    def _lado_de(self, p, t):
        """Pone t como vecino de p en el lado que le toca."""
        T = np.array(t.pts); i = int(np.hypot(T[:, 0] - p.p1[0], T[:, 1] - p.p1[1]).argmin())
        h = p.heads[-1]; v = T[i, :2] - p.p1[:2]
        izq = (-math.sin(h) * v[0] + math.cos(h) * v[1]) > 0
        if izq:
            p.left = t; p.right = None if p.right is t else p.right
        else:
            p.right = t; p.left = None if p.left is t else p.left

    def _vecinos_lejanos(self):
        """Vecino que ya no toca la pieza en ningun punto (quedo asi al partir o acortar): se quita."""
        for p in self.piezas:
            for lado in ('left', 'right'):
                q = getattr(p, lado)
                if q is not None and not p.closed and not q.closed and q is not p.merge_target and not self._junto(p, q):
                    self.notas.append(f"vecino {lado} de {p.id}: {q.id} no llega a estar al lado, se quita")
                    setattr(p, lado, None)

    def _vecinos_parciales(self):
        """El vecino (left/right) vale para toda la pieza, pero puede empezar mucho despues: Eje34D_M0 tenia a la
        derecha el Eje34D_M1, que empieza 217 m mas adelante, y los coches se cambiaban a un carril que aun no existia
        (iban campo a traves hacia su comienzo). Si el vecino empieza > VECINO_TARDE_M despues, la pieza se parte ahi y
        el primer trozo queda sin vecino por ese lado; si no llega a estar al lado, se quita."""
        cambios = 0
        for p in list(self.piezas):
            for lado in ('left', 'right'):
                q = getattr(p, lado)
                if q is None or p.closed or p not in self.piezas:
                    continue
                if q not in self.piezas:
                    setattr(p, lado, None); continue
                A = np.array(p.pts); acum = np.r_[0, np.cumsum(np.hypot(np.diff(A[:, 0]), np.diff(A[:, 1])))]
                d0 = np.hypot(A[:, 0] - q.p0[0], A[:, 1] - q.p0[1]); j = int(d0.argmin())
                d1 = np.hypot(A[:, 0] - q.p1[0], A[:, 1] - q.p1[1]); k = int(d1.argmin())
                if j >= k and min(d0[j], d1[k]) > 8.0:
                    setattr(p, lado, None); cambios += 1          # no esta al lado en ningun momento
                    self.notas.append(f"vecino {lado} de {p.id}: {q.id} no esta a su lado, se quita")
                    continue
                if d0[j] > 6.0 or acum[j] <= VECINO_TARDE_M:
                    continue                                       # empieza antes o casi a la vez que p
                if acum[-1] - acum[j] <= 10.0:
                    setattr(p, lado, None); cambios += 1           # empieza cuando p ya se acaba
                    self.notas.append(f"vecino {lado} de {p.id}: {q.id} empieza al final, se quita")
                    continue
                pa, pb = self.cortar(p, j)
                setattr(pa, lado, None); cambios += 1
                for r in self.piezas:                              # quien tenia a p de vecino: el trozo que le toca
                    for lr in ('left', 'right'):
                        if getattr(r, lr) is pa:
                            R = np.array(r.pts); m = R[len(R) // 2]
                            setattr(r, lr, self._parte_cercana(m, pa, pb))
                self.notas.append(f"vecino {lado} de {p.id}: {q.id} empieza {acum[j]:.0f} m despues, se parte")
        return cambios

    def _carriles_que_se_pierden(self):
        """Final suelto de un carril de marcas con otro del mismo eje y sentido al lado que sigue: el carril se pierde y
        se incorpora a ese (Eje70D_M5 junto a Eje70D_M1). En la fase C no entran (mas_cercano excluye el mismo eje) y
        en _pistas solo se mira el vecino mas frecuente, que a veces es el otro lado."""
        for p in self.piezas:
            if p.next or p.merge_target or p.closed or not getattr(p, 'marcas', False) or p.eje is None:
                continue
            best = None
            for L in self.piezas:
                if L is p or L.closed or L.eje is not p.eje or L.carr != p.carr:
                    continue
                A = np.array(L.pts); d = np.hypot(A[:, 0] - p.p1[0], A[:, 1] - p.p1[1]); i = int(d.argmin())
                resto = float(np.sum(np.hypot(np.diff(A[i:, 0]), np.diff(A[i:, 1]))))
                sig = L      # el vecino puede seguir en su pieza siguiente (Eje70D_M3 junto al final de Eje70D_M2b_2)
                while resto < 20.0 and sig.next and not sig.next[0].closed:
                    sig = sig.next[0]; resto += sig.length()
                if 2.0 <= d[i] <= 4.5 and abs(A[i, 2] - p.p1[2]) < 1.0 and resto >= 20.0 \
                        and ang(L.heads[i], p.heads[-1]) < math.radians(20):
                    if best is None or d[i] < best[0]:
                        best = (float(d[i]), L)
            if best:
                p.merge_target = best[1]; p.open_end = False
                if p.role in ('exit', 'mid', 'approach'):
                    p.role = 'merge'
                self.notas.append(f"{p.id}: se pierde incorporandose a {best[1].id} ({best[0]:.1f} m al lado)")

    def _lado_incorporaciones(self):
        for p in self.piezas:
            t = p.merge_target
            if t is None or not getattr(p, 'marcas', False):
                continue
            T = np.array(t.pts); i = int(np.hypot(T[:, 0] - p.p1[0], T[:, 1] - p.p1[1]).argmin())
            h = p.heads[-1]; v = T[i, :2] - p.p1[:2]
            izq = (-math.sin(h) * v[0] + math.cos(h) * v[1]) > 0
            p.left, p.right = (t, p.right if p.right is not t else None) if izq else (p.left if p.left is not t else None, t)
            p.open_end = False
            if p.role in ('exit', 'mid'):
                p.role = 'merge'

    def _glorieta(self, ring):
        """Glorieta de 1 a 3 carriles, por RAMALES. Cada carril que acaba (entrada) o empieza (salida) junto al anillo
        se situa por el punto donde su rumbo corta el anillo; los consecutivos del mismo tipo a menos de RAMAL_ANG_DEG
        forman un haz (los carriles de un ramal). Cada haz tiene su tramo de anillo: una entrada puede avanzar como mucho
        hasta la mitad del hueco con el haz siguiente y una salida retroceder hasta la mitad del hueco con el anterior,
        asi nunca se pasan al ramal de al lado (antes cada carril iba por libre y en Sestao todo quedaba girado ~60 grados:
        entradas pasada la salida siguiente). Entradas: carril derecho al anillo exterior, los siguientes a los interiores.
        Salidas: desde el exterior; las de varios carriles nacen de la primera. Anillos interiores sin entradas: fuera."""
        anillos = [ring] + self.anillos_extra.get(ring.id, [])
        R0 = np.array(ring.pts); C = R0[:, :2].mean(0)
        rmax = float(np.max(np.hypot(R0[:, 0] - C[0], R0[:, 1] - C[1])))
        g = {'id': 'G_' + ring.eje.name, 'ring': ring, 'entries': [], 'exits': [], 'radius_m': getattr(ring, 'radio', 0.0),
             'ramales': []}
        radio_obj = min(RADIO_UNION_M, max(RADIO_UNION_MIN_M, RADIO_UNION_REL * rmax))
        DOS_PI = 2 * math.pi

        def theta(P):
            return math.atan2(P[1] - C[1], P[0] - C[0]) % DOS_PI

        def ccw(a, b):          # cuanto hay que girar en el sentido del anillo para ir de a a b
            return (b - a) % DOS_PI

        def cerca(P, h, entrando):
            r = math.hypot(P[0] - C[0], P[1] - C[1])
            if r - rmax > 60.0 or r < rmax - 6.0:
                return False
            i = int(np.hypot(R0[:, 0] - P[0], R0[:, 1] - P[1]).argmin())
            if abs(R0[i, 2] - P[2]) > 3.0:
                return False
            hacia = math.atan2(C[1] - P[1], C[0] - P[0]) if entrando else math.atan2(P[1] - C[1], P[0] - C[0])
            return ang(h, hacia) < math.radians(80)

        def corte(Ring, P, h, adelante):
            """Indice del anillo donde lo corta el rumbo del carril (hacia delante si entra, hacia atras si sale); si no
            lo corta en 70 m, el punto mas cercano."""
            A = np.array(Ring.pts); n = len(A) - 1
            seg = float(np.mean(np.hypot(np.diff(A[:, 0]), np.diff(A[:, 1]))))
            u = np.array([math.cos(h), math.sin(h)]) * (1.0 if adelante else -1.0)
            rel = A[:n, :2] - np.array(P[:2]); t = rel @ u; perp = np.abs(rel[:, 0] * u[1] - rel[:, 1] * u[0])
            c = np.nonzero((t > 0) & (t < 70.0) & (perp < seg))[0]
            if len(c):
                return int(c[np.argmin(t[c])])
            return None

        def radio_min(pts):
            Q = np.array(pts)[:, :2]
            if len(Q) < 3:
                return 1e9
            ds = np.hypot(*np.diff(Q, axis=0).T); hh = np.unwrap(np.arctan2(np.diff(Q[:, 1]), np.diff(Q[:, 0])))
            dh = np.abs(np.diff(hh)) + 1e-9
            return float(np.min((ds[:-1] + ds[1:]) / 2 / dh))

        def union(Ring, L, adelante, limite):
            """Curva de union del carril L con el anillo: punto del anillo q (desde el corte, avanzando si entra o
            retrocediendo si sale, sin pasar del angulo limite del haz) e indice j del carril donde empieza (entrada) o
            acaba (salida) la curva: puede empezar unos metros antes del final del carril (RETRO_CARRIL_M) para no
            tener que dar media vuelta por fuera del anillo. Se elige lo mas corto (avance + retroceso) con radio >=
            radio_obj; si nada llega, el de mayor radio."""
            A = np.array(Ring.pts); n = len(A) - 1
            seg = float(np.mean(np.hypot(np.diff(A[:, 0]), np.diff(A[:, 1]))))
            P, h = (L.p1, L.heads[-1]) if adelante else (L.p0, L.heads[0])
            i = corte(Ring, P, h, adelante)
            if i is None:      # contra un anillo interior puede no cortar: el punto mas cercano
                i = int(np.hypot(A[:n, 0] - P[0], A[:n, 1] - P[1]).argmin())
            ti = theta(A[i]); tope = ccw(ti, limite) if adelante else ccw(limite, ti)
            if tope > math.pi:
                tope = 0.0                    # el corte ya esta pasado el limite: lo minimo
            W = np.array(L.pts); acum = np.r_[0, np.cumsum(np.hypot(np.diff(W[:, 0]), np.diff(W[:, 1])))]
            largo = float(acum[-1])
            cands = []
            for m in AVANCE_ANILLO_M:
                k = max(1, int(math.ceil(m / seg))); q = (i + k) % n if adelante else (i - k) % n
                giro = ccw(ti, theta(A[q])) if adelante else ccw(theta(A[q]), ti)
                if cands and giro > tope:
                    break
                for rr in RETRO_CARRIL_M:
                    if rr > 0 and rr > 0.4 * largo:
                        break
                    j = (int(np.searchsorted(acum, largo - rr, side='right')) - 1) if adelante else int(np.searchsorted(acum, rr))
                    j = min(max(j, 0), len(W) - 1)
                    cands.append((m + rr, q, j))
            mejor = None
            for coste, q, j in sorted(cands, key=lambda c: c[0]):
                pts = (self.curva(L.pts[j], L.heads[j], Ring.pts[q], Ring.heads[q]) if adelante
                       else self.curva(Ring.pts[q], Ring.heads[q], L.pts[j], L.heads[j]))[0]
                r = radio_min(pts)
                if r >= radio_obj:
                    return q, r, j
                if mejor is None or r > mejor[0]:
                    mejor = (r, q, j)
            return mejor[1], mejor[0], mejor[2]

        def lateral(h, P):
            return -math.sin(h) * P[0] + math.cos(h) * P[1]      # > 0 a la izquierda del rumbo h

        # 1) lados sueltos junto al anillo cuyo rumbo corta el anillo exterior (si no lo corta no es un ramal de la
        #    glorieta: el Eje133 en Artaza es la continuacion del carril directo Eje96, no una salida)
        lados = []
        for p in self.piezas:
            if p.closed or p.kind != 'carril' or 'carril directo' in p.eje.desc.lower():
                continue
            if not p.next and not p.merge_target and cerca(p.p1, p.heads[-1], True):
                i = corte(ring, p.p1, p.heads[-1], True)
                if i is None:
                    self.notas.append(f"{g['id']}: {p.id} acaba cerca pero no apunta al anillo, no es entrada")
                else:
                    lados.append(('E', theta(R0[i]), p))
            if not p.prev and cerca(p.p0, p.heads[0], False):
                i = corte(ring, p.p0, p.heads[0], False)
                if i is None:
                    self.notas.append(f"{g['id']}: {p.id} empieza cerca pero no viene del anillo, no es salida")
                else:
                    lados.append(('S', theta(R0[i]), p))
        # 2) haces: consecutivos del mismo tipo a menos de RAMAL_ANG_DEG (se empieza en el mayor hueco: no se parte uno)
        crudos = []
        for t in ('E', 'S'):
            L = sorted([x for x in lados if x[0] == t], key=lambda x: x[1])
            if not L:
                continue
            huecos = [ccw(L[j - 1][1], L[j][1]) for j in range(len(L))]
            j0 = int(np.argmax(huecos)) if len(L) > 1 else 0
            L = L[j0:] + L[:j0]
            grp = [L[0]]
            for x in L[1:]:
                if ccw(grp[-1][1], x[1]) < math.radians(RAMAL_ANG_DEG):
                    grp.append(x)
                else:
                    crudos.append((t, grp)); grp = [x]
            crudos.append((t, grp))
        haces = [{'t': t, 'ini': grp[0][1], 'fin': grp[-1][1], 'lanes': [x[2] for x in grp]} for t, grp in crudos]
        haces.sort(key=lambda hz: hz['ini'])
        nh = len(haces)
        for j, hz in enumerate(haces):
            sig = haces[(j + 1) % nh]; ant = haces[j - 1]
            propio = ccw(hz['ini'], hz['fin'])
            hueco_sig = ccw(hz['fin'], sig['ini']) if nh > 1 else DOS_PI - propio
            hueco_ant = ccw(ant['fin'], hz['ini']) if nh > 1 else DOS_PI - propio
            hz['lim_e'] = (hz['fin'] + 0.5 * hueco_sig) % DOS_PI      # hasta donde puede avanzar una entrada
            hz['lim_s'] = (hz['ini'] - 0.5 * hueco_ant) % DOS_PI      # hasta donde puede retroceder una salida
            if nh > 1 and ccw(ant['ini'], hz['ini']) <= ccw(ant['ini'], ant['fin']):
                self.notas.append(f"{g['id']}: haces solapados {ant['lanes'][0].id} / {hz['lanes'][0].id}")
        # 3) entradas: de derecha a izquierda, al carril del anillo que les toca
        uniones = []
        usados = {0}
        for nr, hz in enumerate(haces):
            if hz['t'] != 'E':
                continue
            h0 = hz['lanes'][0].heads[-1]
            grp = sorted(hz['lanes'], key=lambda q: lateral(h0, q.p1))
            for k, p in enumerate(grp):
                kk = min(k, len(anillos) - 1); A = anillos[kk]; usados.add(kk)
                q, r, j = union(A, p, True, hz['lim_e'])
                pts, hs = self.curva(p.pts[j], p.heads[j], A.pts[q], A.heads[q])
                p.pts = p.pts[:j] + pts; p.heads = p.heads[:j] + hs
                p.role = 'rb_approach'; p.open_end = False; self.link(p, A)
                p._anillo_k = kk
                uniones.append(('E', theta(A.pts[q]), p.id, nr))
                if r < radio_obj:
                    self.notas.append(f"{g['id']}: entrada {p.id} con radio {r:.1f} m (< {radio_obj:.1f})")
            hz['lanes'] = grp
            g['ramales'].append({'tipo': 'entrada', 'angulo_deg': round(math.degrees(hz['ini']), 1),
                                 'carriles': [p.id for p in grp]})
        # 4) salidas desde el exterior; las de varios carriles nacen de la primera si hay sitio
        for nr, hz in enumerate(haces):
            if hz['t'] != 'S':
                continue
            h0 = hz['lanes'][0].heads[0]
            grp = sorted(hz['lanes'], key=lambda q: lateral(h0, q.p0))
            # carril de salida corto que no lleva a ninguna parte, habiendo otro en el ramal (Eje71D_M1 en Artaza: 28 m
            # y se vuelve a juntar con el M0): el coche que salia por el se quedaba parado al final sin poder
            # incorporarse y la cola llenaba el anillo. Fuera.
            for w in [x for x in grp if not x.next and x.length() < 40.0]:
                if len(grp) > 1:
                    self.notas.append(f"{g['id']}: carril de salida {w.id} ({w.length():.0f} m, sin continuacion) se quita")
                    self.quitar(w); grp.remove(w)

            def del_anillo(w):
                q, r, j = union(ring, w, False, hz['lim_s'])
                pts, hs = self.curva(ring.pts[q], ring.heads[q], w.pts[j], w.heads[j])
                w.pts = pts + w.pts[j + 1:]; w.heads = hs + w.heads[j + 1:]
                w.role = 'rb_exit'; w.prev.append(ring); w.source = False
                g['exits'].append(w)
                uniones.append(('S', theta(ring.pts[q]), w.id, nr))
                if r < radio_obj:
                    self.notas.append(f"{g['id']}: salida {w.id} con radio {r:.1f} m (< {radio_obj:.1f})")
            v = grp[0]; del_anillo(v)
            for w in grp[1:]:
                W = np.array(w.pts); acum = np.r_[0, np.cumsum(np.hypot(np.diff(W[:, 0]), np.diff(W[:, 1])))]
                j = int(np.searchsorted(acum, 18.0))
                if j >= len(w.pts) - 3:
                    del_anillo(w); continue          # demasiado corto para nacer del primero (Eje104 en Portu: 16 m)
                w.pts = w.pts[j:]; w.heads = w.heads[j:]
                self._desdobles([(w, v)])
                if not w.prev:
                    del_anillo(w)                    # el desdoble no tiene sitio (Eje71 en Artaza)
            g['ramales'].append({'tipo': 'salida', 'angulo_deg': round(math.degrees(hz['ini']), 1),
                                 'carriles': [p.id for p in grp]})
        # 5) comprobacion: al dar la vuelta, las uniones de cada ramal van seguidas (ningun ramal se mete en otro)
        uniones.sort(key=lambda u: u[1])
        seq = [u[3] for u in uniones]
        cambios = sum(1 for a, b in zip(seq, seq[1:] + seq[:1]) if a != b)
        g['orden_ok'] = len(set(seq)) <= 1 or cambios == len(set(seq))
        if not g['orden_ok']:
            self.notas.append(f"{g['id']}: ORDEN DE RAMALES INCOHERENTE " +
                              ' '.join(f"{u[0]}:{u[2]}@{math.degrees(u[1]):.0f}" for u in uniones))
        # 6) anillos interiores: solo los que reciben alguna entrada (el resto no lo usaria nadie: Portu)
        vivos = [a for k, a in enumerate(anillos) if k in usados]
        for k in range(len(anillos)):
            if k not in usados:
                self.notas.append(f"{g['id']}: carril {k} del anillo sin entradas, se quita")
        self.anillos_extra[ring.id] = vivos[1:]
        gi = [{'id': f"{g['id']}_i{k}", 'ring': a, 'entries': [], 'exits': [], 'radius_m': a.radio, 'outer': g['id'],
               'yield_to': [g['id']] + [f"{g['id']}_i{j}" for j in range(1, k)]} for k, a in enumerate(vivos[1:], start=1)]
        for hz in haces:
            if hz['t'] != 'E':
                continue
            for p in hz['lanes']:
                kk = vivos.index(anillos[p._anillo_k])
                (g if kk == 0 else gi[kk - 1])['entries'].append((p, 600))
        self.glorietas.append(g)
        self.glorietas += gi

    def _multicarril(self):
        for g in self.glorietas:
            ring = g['ring']; inter = self.anillos_extra.get(ring.id, [])
            g['inner'] = []
            for lvl, inner in enumerate(inter, start=1):
                gi = {'id': f"{g['id']}_i{lvl}", 'ring': inner, 'entries': [], 'exits': [], 'radius_m': inner.radio,
                      'outer': g['id'], 'yield_to': [g['id']] + [f"{g['id']}_i{k}" for k in range(1, lvl)]}
                g['inner'].append(gi)
            if not inter:
                continue
            # entradas de varios carriles: agrupar por eje y repartir de derecha (exterior) a izquierda (interior)
            grupos = collections.defaultdict(list)
            for p, sl in g['entries']:
                grupos[(p.eje.name if p.eje else p.id, p.carr)].append((p, sl))
            nuevas = []
            for key, L in grupos.items():
                if len(L) < 2:
                    nuevas += L; continue
                # ordenar de izquierda a derecha segun el rumbo de llegada
                h = L[0][0].heads[-1]
                def lado(item):
                    P = item[0].pts[-1]; return -(-math.sin(h) * P[0] + math.cos(h) * P[1])
                L.sort(key=lado, reverse=True)          # el mas a la derecha primero
                nuevas.append(L[0])
                for k, (p, sl) in enumerate(L[1:], start=1):
                    gi = g['inner'][min(k, len(g['inner'])) - 1]
                    self.unlink(p, ring); self.link(p, gi['ring'])
                    gi['entries'].append((p, sl))
            g['entries'] = nuevas
        # los interiores pasan a ser glorietas propias para la salida JSON
        extra = []
        for g in self.glorietas:
            extra += g.get('inner', [])
        self.glorietas += extra

    def _stoplines(self):
        for g in self.glorietas:
            out = []
            for p, sl in g['entries']:
                P = np.array(p.pts)
                seg = np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])); acum = np.r_[0, np.cumsum(seg)]
                d, _ = self.kd_ceda.query(P[:, :2])
                cerca = np.nonzero((d < 1.2) & (acum[-1] - acum <= 45.0))[0]
                if len(cerca):
                    i = cerca[-1]          # la linea de ceda mas proxima al anillo
                    sl = int(round((acum[-1] - acum[i]) * 100))
                out.append((p, sl))
            g['entries'] = out

    def _dedup(self):
        """Carriles del mismo firme dibujados desde dos ejes (marcas asignadas a cada uno): se queda el mas largo."""
        M = [p for p in self.piezas if getattr(p, 'marcas', False) and not p.closed]
        quitar = set()
        for i, a in enumerate(M):
            if a in quitar:
                continue
            A = np.array(a.pts)[:, :2]; ka = cKDTree(A)
            for b in M[i + 1:]:
                if b in quitar or b.eje is a.eje:
                    continue
                B = np.array(b.pts)[:, :2]
                d, j = ka.query(B)
                cerca = (d < 1.0) & (np.array([ang(b.heads[k], a.heads[j[k]]) for k in range(len(B))]) < math.radians(20))
                if cerca.mean() > 0.6:
                    corto = b if b.length() <= a.length() else a
                    quitar.add(corto)
                    self.notas.append(f"duplicado: {corto.id} sobre {(a if corto is b else b).id}")
        for p in quitar:
            for q in list(p.prev):
                for r in list(p.next):
                    self.link(q, r)
            self.quitar(p)


def generar(path=r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/TSL.xml'):
    red = RedMarcas(path); red.construir(); red.enlazar(); return red


def a_ue(red, firme=True):
    """firme=True: carriles ajustados al firme del mapa (ajuste_firme.py, con firme_muestras.json.gz). Para volver a
    muestrear hay que exportar SIN ajustar (firme=False): las muestras son relativas a los carriles sin mover."""
    doc = RL.a_ue(red)
    G = {g['id']: g for g in doc['glorietas']}
    for g in red.glorietas:
        if 'outer' in g:
            G[g['id']]['outer'] = g['outer']; G[g['id']]['yield_to'] = g['yield_to']
        if 'ramales' in g:
            G[g['id']]['ramales'] = g['ramales']
            # peso de cada salida del anillo: carriles del ramal repartidos entre sus salidas desde el anillo (un ramal
            # de 3 carriles atrae mas trafico que uno de 1)
            salen = set(G[g['id']]['exits']); pesos = {}
            for r in g['ramales']:
                if r['tipo'] != 'salida':
                    continue
                desde = [c for c in r['carriles'] if c in salen]
                for c in desde:
                    pesos[c] = round(len(r['carriles']) / len(desde), 3)
            G[g['id']]['exit_weights'] = pesos
    for g in doc['glorietas']:
        n = 1 + len([x for x in red.glorietas if x.get('outer') == g['id']])
        g['ring_lanes_real'] = n
    doc['origen'] = 'Marcas viales de TSL-CA-GE TrazadoArtaza/TrazadoBallonti (IFC Istram) + ejes de Para_Drive.xml (trazado 2024) y secciones de TSL.xml (LandXML 2022)'
    if firme:
        import ajuste_firme
        r = ajuste_firme.ajustar(doc, notas=doc['notas'])
        doc['firme_ajustado'] = {k: v for k, v in r.items() if k != 'detalle'}
    return doc


if __name__ == '__main__':
    red = generar()
    print(json.dumps(red.resumen(), ensure_ascii=False, indent=1))
    for n in red.notas[:80]:
        print('NOTA', n)
