"""Red de carriles a partir del LandXML de Istram (ejes + secciones de la rasante).

- Calzadas por seccion: codigo 2 = borde exterior, 1 = borde junto a la mediana (doble calzada; la izquierda va en
  sentido contrario al eje), C-1000 = eje. Sin codigo 1: calzada unica en el sentido del eje, salvo accesos/calles de
  doble sentido (se parte por el eje).
- Cada calzada se trocea en tramos con el mismo numero de carriles; los tramos seguidos se enlazan por el lado fijo.
- Extremos sueltos: (B) con el comienzo de otro carril, (C/D) con el interior de otro (se corta ese carril y se mete
  una curva de enlace), (E) carril que se pierde = incorporacion obligatoria, carril que nace = desdoble, (F) cerca de
  un anillo = entrada/salida de glorieta con curva hasta el anillo. Lo que queda: fuentes y sumideros del borde.
Salida en UTM (E, N, Z en m). a_ue() la pasa al formato de TrafficCircuitMapCommandlet (version 2).
"""
import math, sys, os, collections, json
import numpy as np
sys.path.insert(0, __file__.replace('\\', '/').rsplit('/', 1)[0])
import lxgeo

LANE_W = 3.5
PASO = 2.0
MIN_TRAMO = 12.0
DOBLE_SENTIDO = ('acceso nervacero', 'calle', 'acceso bomberos')

def n_carriles(w):
    if w < 2.6:
        return 0
    return max(1, int(round(w / LANE_W - 0.2)))

def es_viario(al):
    d = (al.get('desc') or '').upper(); n = int(al.get('name')[3:])
    # 136-147 y 163-230: galerias y pasos entre tubos (rectas de 13-28 m); BIDEGORRI: carril bici
    return not d.startswith('ACUERDO') and not (136 <= n <= 147) and not (163 <= n <= 230) and 'BIDEGORRI' not in d

def es_anillo(al):
    cg = list(al.find(lxgeo.NS + 'CoordGeom'))
    if len(cg) != 1 or not cg[0].tag.endswith('Curve'):
        return False
    S = lxgeo._pt(cg[0].find(lxgeo.NS + 'Start')); E = lxgeo._pt(cg[0].find(lxgeo.NS + 'End'))
    R = float(cg[0].get('radius')); L = float(cg[0].get('length'))
    return math.hypot(S[0] - E[0], S[1] - E[1]) < 1.0 and abs(L - 2 * math.pi * R) < 2.0

def velocidad(al):
    nm = al.get('name'); d = (al.get('desc') or '').lower()
    if nm in ('Eje30', 'Eje31'):
        return 80
    if es_anillo(al):
        return 30
    if any(k in d for k in ('calle', 'carril directo', 'conexi', 'acceso', 'auxliar', 'auxiliar', 'salida')):
        return 40
    if any(k in d for k in ('a8', 'uk - avanzada', 'tronco', 'vsm')):
        return 70
    return 50

def ang(a, b):
    return abs((a - b + math.pi) % (2 * math.pi) - math.pi)

# Trazado actual (Istram, proyecto Subfluvial_20241115_Comp_Art_Ba, exportado 27-11-2026): solo planta y rasante, sin
# secciones ni Eje30. Es el trazado de los IFC de marcas viales (PK de las marcas: error 0-1 m frente a 9-34 m del TSL.xml
# en los ejes rediseñados 36, 72, 101-106, 111, 113 y 118).
TRAZADO = os.environ.get('TRAZADO_XML', r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/Para_Drive.xml') or None   # TRAZADO_XML= -> solo TSL.xml
DESVIO_MAX_SECCION_M = 15.0

def recolocar_secciones(S, al, nuevo, Pn):
    """Secciones del eje viejo pasadas al eje nuevo: cada seccion se situa por su punto en planta (no por su PK, que
    cambia si el eje cambia de longitud), los offsets se corrigen con la separacion entre ejes y la cota con la diferencia
    de rasantes. Las que caen a mas de DESVIO_MAX_SECCION_M del eje nuevo o fuera de el se descartan (alli mandan las marcas)."""
    from scipy.spatial import cKDTree
    Po = np.array(lxgeo.sample_plan(al, 0.5))
    zo = lxgeo.profile(al); zn = lxgeo.profile(nuevo)
    kd = cKDTree(Pn[:, 1:3])
    out = []
    for sta, pts in S:
        e = float(np.interp(sta, Po[:, 0], Po[:, 1])); n = float(np.interp(sta, Po[:, 0], Po[:, 2]))
        _, i = kd.query((e, n))
        h = Pn[i, 3]; vx, vy = e - Pn[i, 1], n - Pn[i, 2]
        lon = vx * math.cos(h) + vy * math.sin(h); off = vx * math.sin(h) - vy * math.cos(h)
        s_new = Pn[i, 0] + lon
        if abs(off) > DESVIO_MAX_SECCION_M or s_new < Pn[0, 0] - 1.0 or s_new > Pn[-1, 0] + 1.0:
            continue
        try:
            dz = zn(s_new) - zo(sta)
        except ZeroDivisionError:
            dz = 0.0
        out.append((float(s_new), [(o + off, z + dz, c) for o, z, c in pts]))
    out.sort(key=lambda x: x[0])
    return out

HUECO_SIN_BORDE_M = 25.0
PENDIENTE_LATERAL_MAX = 0.1   # m de desplazamiento lateral del carril por m de avance
HUECO_MISMO_EJE_M = 60.0      # final -> comienzo del mismo eje y sentido: se empalman hasta esta distancia
HUECO_RELEVO_EJE_M = 25.0     # final -> comienzo de OTRO eje alineado (las marcas pasan de un eje al siguiente)
GIRO_CORTO_M = 15.0           # final -> comienzo de otro eje girando 20-110 grados: carril de giro (Eje96 -> Eje133)

def cadena_principal(pts):
    """Puntos de la seccion desde el eje hacia cada lado mientras el offset no retrocede (quita pliegues de talud)."""
    if len(pts) < 2:
        return pts
    o = [p[0] for p in pts]
    if o[-1] < o[0]:
        pts = pts[::-1]; o = o[::-1]
    i0 = min(range(len(o)), key=lambda i: abs(o[i]))
    a = i0
    while a > 0 and o[a - 1] <= o[a]:
        a -= 1
    b = i0
    while b < len(o) - 1 and o[b + 1] >= o[b]:
        b += 1
    return pts[a:b + 1]

def quitar_huecos_sin_borde(S, max_m):
    """Quita las secciones sin L2 ni R2 que forman un hueco de <= max_m entre secciones con bordes."""
    tiene = [any(c in ('L2', 'R2') for _, _, c in p) for _, p in S]
    quitar = set(); i = 0
    while i < len(S):
        if tiene[i]:
            i += 1; continue
        j = i
        while j < len(S) and not tiene[j]:
            j += 1
        if i > 0 and j < len(S) and S[j][0] - S[i - 1][0] <= max_m:
            quitar.update(range(i, j))
        i = j
    return [s for k, s in enumerate(S) if k not in quitar]


class Eje:
    def __init__(self, al, nuevo=None):
        """al: eje del LandXML con secciones (TSL.xml, 2022). nuevo: el mismo eje en el LandXML de trazado actual
        (Para_Drive.xml, sin secciones): si esta, manda en planta y rasante y las secciones viejas se recolocan sobre el."""
        geo = nuevo if nuevo is not None else al
        self.al = al; self.nuevo = nuevo; self.name = al.get('name')
        self.desc = al.get('desc') or (nuevo.get('desc') if nuevo is not None else '') or ''
        self.anillo = es_anillo(geo); self.speed = velocidad(al)
        self.doble = any(k in self.desc.lower() for k in DOBLE_SENTIDO)
        P = np.array(lxgeo.sample_plan(geo, 0.5))
        self.ps, self.pe, self.pn = P[:, 0], P[:, 1], P[:, 2]
        self.ph = np.unwrap(P[:, 3])
        S = sorted(lxgeo.sections(al), key=lambda x: x[0])
        if nuevo is not None and S:
            S = recolocar_secciones(S, al, nuevo, P)
        # Solo la cadena principal de cada seccion: en algunas (p.ej. Eje30 PK 3744-3749) Istram anade puntos de talud
        # y excavacion (R100.x, R601) que vuelven hacia el eje por debajo de la calzada; ordenados por offset se
        # mezclaban con el firme y la cota del carril caia hasta 4 m.
        S = [(sta, cadena_principal(pts)) for sta, pts in S]
        # Secciones sin bordes de calzada (ni L2 ni R2) en huecos cortos entre secciones con bordes: faltan datos, no
        # se estrecha la calzada. Se ignoran y se interpola entre las vecinas (si no, los carriles se juntaban en el eje).
        S = quitar_huecos_sin_borde(S, HUECO_SIN_BORDE_M)
        self.secs = []
        for sta, pts in S:
            cd = {}
            for o, z, c in pts:
                cd.setdefault(c, o)
            o = np.array([p[0] for p in pts]); z = np.array([p[1] for p in pts]); k = np.argsort(o, kind='stable')
            self.secs.append((sta, self.calzadas(cd), o[k], z[k]))
        self.sec_sta = np.array([s[0] for s in self.secs]) if self.secs else np.zeros(0)

    def calzadas(self, cd):
        """{'D': (l, r), 'I': (l, r)} en offsets (+ derecha). D va en el sentido del eje, I al reves."""
        L2, R2, L1, R1 = cd.get('L2'), cd.get('R2'), cd.get('L1'), cd.get('R1')
        out = {}
        if L1 is not None or R1 is not None:
            if R2 is not None:
                out['D'] = (R1 if R1 is not None else 0.0, R2)
            if L2 is not None:
                out['I'] = (L2, L1 if L1 is not None else 0.0)
            return out
        l = L2 if L2 is not None else 0.0; r = R2 if R2 is not None else 0.0
        if self.doble and l < -2.6 and r > 2.6:
            return {'D': (0.0, r), 'I': (l, 0.0)}
        return {'D': (l, r)}

    def plano(self, s):
        return np.interp(s, self.ps, self.pe), np.interp(s, self.ps, self.pn), np.interp(s, self.ps, self.ph)

    def seccion(self, s, key):
        i = int(np.searchsorted(self.sec_sta, s))
        i0 = max(0, min(len(self.secs) - 1, i - 1)); i1 = max(0, min(len(self.secs) - 1, i))
        a, b = self.secs[i0], self.secs[i1]
        t = 0.0 if b[0] == a[0] else min(1.0, max(0.0, (s - a[0]) / (b[0] - a[0])))
        ca, cb = a[1].get(key), b[1].get(key)
        wa = (ca[1] - ca[0]) if ca else 0.0; wb = (cb[1] - cb[0]) if cb else 0.0
        if (wa < 0.5) != (wb < 0.5):
            near = ca if t < 0.5 else cb
            l, r = near if near else (0.0, 0.0)
        elif ca and cb:
            l = ca[0] + t * (cb[0] - ca[0]); r = ca[1] + t * (cb[1] - ca[1])
        else:
            l = r = 0.0
        def z(o):
            za = np.interp(o, a[2], a[3]); zb = np.interp(o, b[2], b[3])
            return float(za + t * (zb - za))
        return l, r, z

    def muestras(self):
        if not self.secs:
            return []
        s0 = max(self.sec_sta[0], self.ps[0]); s1 = min(self.sec_sta[-1], self.ps[-1])
        if s1 - s0 < PASO:
            return []
        return list(np.linspace(s0, s1, int(math.floor((s1 - s0) / PASO)) + 1))


class Pieza:
    def __init__(self, pid, eje, pts, heads, speed):
        self.id = pid; self.eje = eje
        self.pts = [tuple(map(float, p)) for p in pts]; self.heads = list(map(float, heads))
        self.next = []; self.next_w = []; self.prev = []
        self.left = None; self.right = None
        self.merge_target = None; self.open_end = False
        self.role = 'mid'; self.closed = False; self.source = False; self.speed = speed
        self.kind = 'carril'       # carril | enlace
        self.k = 0; self.n = 1; self.carr = 'D'; self.tramo = 0

    @property
    def p0(self): return np.array(self.pts[0])
    @property
    def p1(self): return np.array(self.pts[-1])
    def length(self):
        P = np.array(self.pts); return float(np.sum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1]))))


class Red:
    def __init__(self, path, path_trazado=TRAZADO):
        root = lxgeo.load(path)
        nuevos = {}
        if path_trazado:
            nuevos = {a.get('name'): a for a in lxgeo.load(path_trazado).iter(lxgeo.NS + 'Alignment')}
        self.ejes = [Eje(a, nuevos.get(a.get('name'))) for a in root.iter(lxgeo.NS + 'Alignment') if es_viario(a)]
        self.ejes_trazado = sorted(e.name for e in self.ejes if e.nuevo is not None)
        # ejes que solo estan en el trazado actual (sin secciones): solo tendran carriles si tienen marcas viales
        viejos = {e.name for e in self.ejes}
        self.ejes += [Eje(a) for n, a in nuevos.items() if n not in viejos and es_viario(a)]
        self.piezas = []; self.cruces = []; self.glorietas = []; self.notas = []
        self.pend_drop = []; self.pend_new = []
        self._ids = collections.Counter()

    def nueva(self, base, eje, pts, heads, speed):
        self._ids[base] += 1
        pid = base if self._ids[base] == 1 else f"{base}_{self._ids[base]}"
        p = Pieza(pid, eje, pts, heads, speed); self.piezas.append(p); return p

    def link(self, a, b, w=1.0):
        if b not in a.next:
            a.next.append(b); a.next_w.append(w)
        if a not in b.prev:
            b.prev.append(a)

    def unlink(self, a, b):
        if b in a.next:
            i = a.next.index(b); a.next.pop(i); a.next_w.pop(i)
        if a in b.prev:
            b.prev.remove(a)

    # ------------------------------------------------------------ carriles por tramos
    def construir(self):
        for eje in self.ejes:
            S = eje.muestras()
            if not S:
                continue
            keys = sorted({k for s in eje.secs for k in s[1]})
            for key in keys:
                datos = []
                for s in S:
                    l, r, zf = eje.seccion(s, key)
                    n = (1 if r - l > 2.6 else 0) if eje.anillo else n_carriles(r - l)
                    datos.append([s, l, r, zf, n])
                runs = self._runs(datos)
                prev_lanes = None; prev_info = None
                for ti, (a, b, n) in enumerate(runs):
                    if n <= 0:
                        prev_lanes = None; continue
                    D = datos[a:b + 1]
                    lanes, info = self._tramo(eje, key, ti, D, n)
                    if prev_lanes is not None:
                        self._enlaza_tramos(prev_lanes, prev_info, lanes, info)
                    prev_lanes, prev_info = lanes, info

    def _runs(self, datos):
        def runs():
            out = []
            for i, d in enumerate(datos):
                if out and out[-1][2] == d[4]:
                    out[-1][1] = i
                else:
                    out.append([i, i, d[4]])
            return out
        for _ in range(5):
            R = runs(); cambio = False
            for j, (a, b, n) in enumerate(R):
                if (b - a + 1) * PASO < MIN_TRAMO and len(R) > 1:
                    vec = R[j - 1][2] if j > 0 else R[j + 1][2]
                    for i in range(a, b + 1):
                        datos[i][4] = vec
                    cambio = True
            if not cambio:
                break
        return runs()

    def _tramo(self, eje, key, ti, D, n):
        L = np.array([d[1] for d in D]); R = np.array([d[2] for d in D])
        anc_izq = np.std(L) <= np.std(R) + 1e-6
        if key == 'I':
            anc_izq = not anc_izq if False else (np.std(R) <= np.std(L) + 1e-6)  # en la calzada contraria el lado fijo es la mediana
        lanes = []
        for k in range(n):
            pts = []; hs = []
            offs = []
            for (s, l, r, zf, _) in D:
                w = r - l
                lw = LANE_W if w / n >= LANE_W else w / n
                if eje.anillo:
                    o = l + 2.5 if key == 'I' else r - 2.5
                elif key == 'D':
                    if anc_izq:
                        o = l + (k + 0.5) * lw if k < n - 1 else (l + (n - 1) * lw + r) / 2
                    else:
                        kk = n - 1 - k
                        o = r - (kk + 0.5) * lw if kk < n - 1 else (r - (n - 1) * lw + l) / 2
                else:
                    # sentido contrario: k=0 es el carril junto a la mediana (borde r de la calzada izquierda)
                    if anc_izq:   # fijo en la mediana (r)
                        o = r - (k + 0.5) * lw if k < n - 1 else (r - (n - 1) * lw + l) / 2
                    else:
                        kk = n - 1 - k
                        o = l + (kk + 0.5) * lw if kk < n - 1 else (l + (n - 1) * lw + r) / 2
                offs.append(o)
            # Un salto brusco del borde (R2 de 7 a 8,7 m en una seccion) movia de golpe el carril que va centrado en el
            # ancho sobrante: quiebros de hasta 70 grados. Variacion lateral limitada a 1:10, como una transicion.
            for i in range(1, len(offs)):
                ds = max(D[i][0] - D[i - 1][0], 1e-3) * PENDIENTE_LATERAL_MAX
                offs[i] = min(max(offs[i], offs[i - 1] - ds), offs[i - 1] + ds)
            for (s, l, r, zf, _), o in zip(D, offs):
                e, nn, h = eje.plano(s)
                pts.append((e + o * math.sin(h), nn - o * math.cos(h), zf(o))); hs.append(h)
            if key == 'I':
                pts = pts[::-1]; hs = [h + math.pi for h in hs[::-1]]
            p = self.nueva(f"{eje.name}{key}_T{ti}_C{k}", eje, pts, hs, eje.speed)
            p.k, p.n, p.carr, p.tramo = k, n, key, ti
            lanes.append(p)
        for k, p in enumerate(lanes):
            p.left = lanes[k - 1] if k > 0 else None
            p.right = lanes[k + 1] if k + 1 < n else None
        if eje.anillo:
            for p in lanes:
                p.role = 'ring'; p.closed = True; p.left = p.right = None
        info = (L, R, anc_izq, key)
        return lanes, info

    def _enlaza_tramos(self, A, fa, B, fb):
        """A -> B: tramos seguidos de la misma calzada (en el sentido de circulacion)."""
        key = fa[3]
        if key == 'I':
            A, B = B, A; fa, fb = fb, fa     # en la contraria se circula de B (pk mayor) a A
        na, nb = len(A), len(B)
        if na == nb:
            for k in range(na):
                self.link(A[k], B[k])
            return
        # lado del cambio en sentido de circulacion: k crece hacia la derecha del conductor
        La, Ra, Lb, Rb = fa[0], fa[1], fb[0], fb[1]
        if key == 'D':
            dl = abs(np.mean(Lb[:10]) - np.mean(La[-10:])); dr = abs(np.mean(Rb[:10]) - np.mean(Ra[-10:]))
            derecha = dr >= dl
        else:
            dl = abs(np.mean(Lb[-10:]) - np.mean(La[:10])); dr = abs(np.mean(Rb[-10:]) - np.mean(Ra[:10]))
            derecha = dl >= dr          # para el conductor de la contraria, su derecha es el borde l
        m = min(na, nb)
        if derecha:
            for k in range(m):
                self.link(A[k], B[k])
            extra_a, extra_b, va = A[m:], B[m:], A[m - 1]
        else:
            for k in range(m):
                self.link(A[na - m + k], B[nb - m + k])
            extra_a, extra_b, va = A[:na - m], B[:nb - m], A[na - m]
        for p in extra_a:
            self.pend_drop.append((p, va))
        vb = B[m - 1] if derecha else B[nb - m]
        for p in extra_b:
            self.pend_new.append((p, va, vb))

    # ------------------------------------------------------------ utilidades geometricas
    def curva(self, P0, h0, P1, h1, paso=1.5):
        d = math.hypot(P1[0] - P0[0], P1[1] - P0[1]); t = d / 3.0
        c0 = (P0[0] + t * math.cos(h0), P0[1] + t * math.sin(h0)); c1 = (P1[0] - t * math.cos(h1), P1[1] - t * math.sin(h1))
        n = max(3, int(d / paso) + 1); pts = []; hs = []
        for i in range(n):
            u = i / (n - 1); v = 1 - u
            x = v ** 3 * P0[0] + 3 * v * v * u * c0[0] + 3 * v * u * u * c1[0] + u ** 3 * P1[0]
            y = v ** 3 * P0[1] + 3 * v * v * u * c0[1] + 3 * v * u * u * c1[1] + u ** 3 * P1[1]
            dx = 3 * v * v * (c0[0] - P0[0]) + 6 * v * u * (c1[0] - c0[0]) + 3 * u * u * (P1[0] - c1[0])
            dy = 3 * v * v * (c0[1] - P0[1]) + 6 * v * u * (c1[1] - c0[1]) + 3 * u * u * (P1[1] - c1[1])
            pts.append((x, y, P0[2] + u * (P1[2] - P0[2]))); hs.append(math.atan2(dy, dx))
        return pts, hs

    def enlace(self, a_pt, a_h, b_pt, b_h, base, speed):
        pts, hs = self.curva(a_pt, a_h, b_pt, b_h)
        p = self.nueva(base, None, pts, hs, speed); p.kind = 'enlace'; return p

    def cortar(self, L, j):
        """Parte L en L[:j+1] (se queda con el id) y L[j:] (nueva). Devuelve (La, Lb)."""
        Lb = self.nueva(L.id + 'b', L.eje, L.pts[j:], L.heads[j:], L.speed)
        Lb.k, Lb.n, Lb.carr, Lb.tramo, Lb.kind = L.k, L.n, L.carr, L.tramo, L.kind
        Lb.role = L.role if L.role not in ('approach', 'rb_exit') else 'mid'
        L.pts = L.pts[:j + 1]; L.heads = L.heads[:j + 1]
        for q, w in list(zip(L.next, L.next_w)):
            self.unlink(L, q); self.link(Lb, q, w)
        Lb.merge_target = L.merge_target; L.merge_target = None
        Lb.left, Lb.right = L.left, L.right
        self.link(L, Lb)
        for q in self.piezas:      # incorporaciones que apuntaban a L: a la parte que las tiene al lado
            if q.merge_target is L:
                q.merge_target = self._parte_cercana(q.p1, L, Lb)
        # cruces y glorietas a los que L entraba por su final: ahora entra Lb (L se queda con el principio)
        for c in self.cruces:
            c['entries'] = [(Lb if q is L else q, r) for q, r in c['entries']]
        for g in self.glorietas:
            g['entries'] = [(Lb if q is L else q, sl) for q, sl in g['entries']]
        return L, Lb

    def _validar_referencias(self):
        """Cada entrada de cruce/glorieta debe acabar en su salida/anillo. Si no (pieza partida o quitada despues de
        crearlos), se busca hacia delante la pieza que si llega; si no hay, la entrada se quita y se anota."""
        def llega(q, destinos, prof=4):
            if any(d in q.next for d in destinos):
                return q
            if prof == 0 or len(q.next) == 0:
                return None
            for r in q.next:
                if r.closed or r.role == 'ring':
                    continue
                x = llega(r, destinos, prof - 1)
                if x is not None:
                    return x
            return None
        for c in self.cruces:
            nuevas = []
            for q, r in c['entries']:
                x = llega(q, c['exits']) if q in self.piezas else None
                if x is not q:
                    self.notas.append(f"cruce {c['id']}: entrada {q.id} -> {x.id if x else 'QUITADA'}")
                if x is not None and all(x is not y for y, _ in nuevas):
                    nuevas.append((x, r))
            c['entries'] = nuevas
        for g in self.glorietas:
            nuevas = []
            for q, sl in g['entries']:
                x = llega(q, [g['ring']]) if q in self.piezas else None
                if x is not q:
                    self.notas.append(f"glorieta {g['id']}: entrada {q.id} -> {x.id if x else 'QUITADA'}")
                if x is not None and all(x is not y for y, _ in nuevas):
                    nuevas.append((x, sl))
            g['entries'] = nuevas
        self.cruces = [c for c in self.cruces if len(c['entries']) >= 2 or
                       self.notas.append(f"cruce {c['id']}: menos de 2 entradas, fuera")]

    def _parte_cercana(self, P, La, Lb):
        da = np.min(np.hypot(*(np.array(La.pts)[:, :2] - P[:2]).T)); db = np.min(np.hypot(*(np.array(Lb.pts)[:, :2] - P[:2]).T))
        return La if da <= db else Lb

    def mas_cercano(self, P, h, excl, max_d, max_dz=1.5, max_ang=35, ventana=None):
        best = None
        x = next(iter(excl))
        for L in self.piezas:
            if L in excl or L.closed:
                continue
            if L.eje is not None and L.eje is x.eje and L.carr == x.carr and L.tramo == x.tramo:
                continue    # paralelos del mismo tramo
            A = np.array(L.pts)
            d = np.hypot(A[:, 0] - P[0], A[:, 1] - P[1]); i = int(d.argmin())
            if d[i] > max_d or abs(A[i, 2] - P[2]) > max_dz or ang(L.heads[i], h) > math.radians(max_ang):
                continue
            if best is None or d[i] < best[1]:
                best = (L, float(d[i]), i)
        return best

    # ------------------------------------------------------------ enlaces entre ejes
    def enlazar(self):
        drop = {p for p, _ in self.pend_drop}; new = {p for p, _, _ in self.pend_new}
        # B) final -> comienzo. Los que acaban/empiezan juntos (cambio de eje: tubo -> ramales) se emparejan por orden
        # de izquierda a derecha, no cada uno con el mas cercano (si no, dos carriles van al mismo y otro queda suelto).
        ends = [p for p in self.piezas if not p.next and not p.closed]
        starts = [p for p in self.piezas if not p.prev and not p.closed]
        pares = collections.defaultdict(list)
        for a in ends:
            for b in starts:
                if b is a:
                    continue
                v = b.p0 - a.p1; d = math.hypot(v[0], v[1])
                mismo = a.eje is not None and a.eje is b.eje and a.carr == b.carr
                # mismo eje: hasta 60 m (cortes de las marcas bajo estructuras, p.ej. Eje33 bajo Artaza: 26-42 m), con
                # desnivel segun la pendiente (rampas del 6-8 %) y poco desplazamiento lateral
                if d > (HUECO_MISMO_EJE_M if mismo else 8.0) or abs(v[2]) > max(1.5, 0.08 * d) \
                        or ang(a.heads[-1], b.heads[0]) > math.radians(40):
                    continue
                lon = v[0] * math.cos(a.heads[-1]) + v[1] * math.sin(a.heads[-1])
                if lon < -3.0:
                    continue
                if mismo and d > 30.0 and abs(-v[0] * math.sin(a.heads[-1]) + v[1] * math.cos(a.heads[-1])) > 6.0:
                    continue
                pares[a].append((d, b))
        # componentes conexas finales<->comienzos
        visto = set(); comps = []
        for a in pares:
            if a in visto:
                continue
            E, S, cola = set(), set(), [a]
            while cola:
                x = cola.pop()
                if x in E:
                    continue
                E.add(x); visto.add(x)
                for _, b in pares[x]:
                    if b not in S:
                        S.add(b)
                        cola += [y for y in pares if any(bb is b for _, bb in pares[y]) and y not in E]
            comps.append((list(E), list(S)))
        for E, S in comps:
            h = float(np.angle(np.mean([np.exp(1j * a.heads[-1]) for a in E])))
            lat = lambda P: -math.sin(h) * P[0] + math.cos(h) * P[1]      # + izquierda
            E.sort(key=lambda a: -lat(a.p1)); S.sort(key=lambda b: -lat(b.p0))
            if len(E) == len(S):
                emp = list(zip(E, S))
            else:
                emp = []
                for a in E:                      # cada final con el comienzo mas cercano
                    emp.append((a, min(S, key=lambda b: math.hypot(*(b.p0[:2] - a.p1[:2])))))
                for b in S:                      # comienzos sin pareja: del final mas cercano (desdoble)
                    if not any(bb is b for _, bb in emp):
                        a = min(E, key=lambda a: math.hypot(*(b.p0[:2] - a.p1[:2])))
                        v = b.p0 - a.p1
                        lt = abs(-v[0] * math.sin(a.heads[-1]) + v[1] * math.cos(a.heads[-1]))
                        lon = v[0] * math.cos(a.heads[-1]) + v[1] * math.sin(a.heads[-1])
                        if lt > 0.8 and lon < 5.0 * lt:
                            # desdoble demasiado brusco (Eje120D_M2 -> Eje31D_T0_C0: 3,3 m de lado en 3,9 m; 12
                            # accidentes en 5 min): ese comienzo lo resuelven las fases C/D (p.ej. el Eje122 entra en el)
                            continue
                        emp.append((a, b))
            for a, b in emp:
                v = b.p0 - a.p1; d = math.hypot(v[0], v[1])
                lt = abs(-v[0] * math.sin(a.heads[-1]) + v[1] * math.cos(a.heads[-1]))
                lon = v[0] * math.cos(a.heads[-1]) + v[1] * math.sin(a.heads[-1])
                if d <= 0.6:
                    self.link(a, b); continue
                if lt > 0.8 and lon < 5.0 * lt and len(a.next) == 0:
                    # poco sitio para el cambio lateral: se acorta el final para que la curva sea suave
                    P = np.array(a.pts); acum = np.r_[0, np.cumsum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])))]
                    quitar = min(acum[-1] - 4.0, max(8.0, 5.0 * lt) - max(lon, 0.0))
                    if quitar > 0:
                        j = max(1, int(np.searchsorted(acum, acum[-1] - quitar)))
                        a.pts = a.pts[:j + 1]; a.heads = a.heads[:j + 1]
                c = self.enlace(a.pts[-1], a.heads[-1], b.pts[0], b.heads[0], f"E_{a.id}_{b.id}", min(a.speed, b.speed))
                self.link(a, c); self.link(c, b)
        # B2) carril que nace dentro de un eje (desdoble) con otro que acaba justo antes y alineado: es su continuacion
        # (Eje107 -> carril interior del lazo del Eje106; si no, el 107 se metia en el exterior y el exterior se
        # desdoblaba al interior: dos curvas cruzadas en X y choques)
        for p in [x[0] for x in self.pend_new] + [x[0] for x in getattr(self, 'nuevos_marcas', [])]:
            if p not in self.piezas or p.prev:
                continue
            best = None
            for a in self.piezas:
                if a is p or a.next or a.closed or a in drop or a.kind != 'carril':
                    continue
                v = p.p0 - a.p1; h = a.heads[-1]
                lon = v[0] * math.cos(h) + v[1] * math.sin(h); lat = -v[0] * math.sin(h) + v[1] * math.cos(h)
                if 0.0 < lon <= 20.0 and abs(lat) <= 2.5 and abs(v[2]) <= 1.0 and ang(h, p.heads[0]) < math.radians(30):
                    if best is None or lon < best[0]:
                        best = (lon, a)
            if best:
                a = best[1]
                c = self.enlace(a.pts[-1], a.heads[-1], p.pts[0], p.heads[0], f"E_{a.id}_{p.id}", min(a.speed, p.speed))
                self.link(a, c); self.link(c, p)
        # B3) relevo de eje: las marcas de un eje acaban y un poco mas alla, en la misma direccion, empiezan las de otro
        # (Eje111 -> Eje118 antes de Sestao: 21 m de hueco, 1,2 m de lado, 10 grados). Sin esto el Eje111 entraba en la
        # glorieta con una curva propia de 70 m por fuera del firme. Solo finales y comienzos que siguen sueltos, y solo
        # si la pareja es mutua (cada uno es el mas cercano del otro).
        # (tambien los que se iban a perder: Eje70D_M3, carril de deceleracion, sigue 18 m despues como Eje72D_M0)
        fins = [a for a in self.piezas if not a.next and not a.closed and a.kind == 'carril']
        inis = [b for b in self.piezas if not b.prev and not b.closed and b not in new and b.kind == 'carril']
        mejor_a, mejor_b = {}, {}
        for a in fins:
            h = a.heads[-1]
            for b in inis:
                if b is a or (a.eje is not None and a.eje is b.eje):
                    continue
                v = b.p0 - a.p1; d = math.hypot(v[0], v[1])
                lon = v[0] * math.cos(h) + v[1] * math.sin(h); lat = -v[0] * math.sin(h) + v[1] * math.cos(h)
                if d <= HUECO_RELEVO_EJE_M and lon > 0 and abs(lat) <= 2.5 and abs(v[2]) <= max(1.0, 0.08 * d) \
                        and ang(h, b.heads[0]) <= math.radians(20):
                    if a not in mejor_a or d < mejor_a[a][0]:
                        mejor_a[a] = (d, b)
                    if b not in mejor_b or d < mejor_b[b][0]:
                        mejor_b[b] = (d, a)
        for a, (d, b) in mejor_a.items():
            if mejor_b[b][1] is a:
                c = self.enlace(a.pts[-1], a.heads[-1], b.pts[0], b.heads[0], f"E_{a.id}_{b.id}", min(a.speed, b.speed))
                self.link(a, c); self.link(c, b)
                self.notas.append(f"relevo de eje: {a.id} -> {b.id} ({d:.0f} m)")
        # B4) giro corto: un final y un comienzo sueltos de ejes distintos, muy cerca y girando 20-110 grados, son un
        # carril de giro (Eje96, directo de Artaza, gira a la derecha al Eje133 hacia el norte). Antes de F: si no, el
        # comienzo se tomaba por una salida de la glorieta. Solo parejas mutuas.
        fins = [a for a in self.piezas if not a.next and not a.closed and a.kind == 'carril']
        inis = [b for b in self.piezas if not b.prev and not b.closed and b not in new and b.kind == 'carril']
        mejor_a, mejor_b = {}, {}
        for a in fins:
            h = a.heads[-1]
            for b in inis:
                if b is a or (a.eje is not None and a.eje is b.eje):
                    continue
                v = b.p0 - a.p1; d = math.hypot(v[0], v[1])
                lon = v[0] * math.cos(h) + v[1] * math.sin(h)
                if d <= GIRO_CORTO_M and lon > 0 and abs(v[2]) <= max(1.0, 0.08 * d) \
                        and math.radians(20) <= ang(h, b.heads[0]) <= math.radians(110):
                    if a not in mejor_a or d < mejor_a[a][0]:
                        mejor_a[a] = (d, b)
                    if b not in mejor_b or d < mejor_b[b][0]:
                        mejor_b[b] = (d, a)
        for a, (d, b) in mejor_a.items():
            if mejor_b[b][1] is a:
                c = self.enlace(a.pts[-1], a.heads[-1], b.pts[0], b.heads[0], f"E_{a.id}_{b.id}", min(a.speed, b.speed))
                self.link(a, c); self.link(c, b)
                self.notas.append(f"giro corto: {a.id} -> {b.id} ({d:.0f} m)")
        # F) (antes que C/D: lo que acaba junto a un anillo entra en el) glorietas
        for ring in [p for p in self.piezas if p.closed]:
            self._glorieta(ring)
        # C) final suelto -> interior de otro carril (incorporacion lateral o continuacion sobre el mismo firme)
        for a in [p for p in self.piezas if not p.next and not p.closed and p not in drop and p.kind == 'carril']:
            hit = self.mas_cercano(a.p1, a.heads[-1], {a}, 8.0)
            if not hit:
                continue
            L, d, i = hit
            adv = int(math.ceil(max(10.0, 5.0 * d) / PASO))
            j = i + adv
            if j >= len(L.pts) - 2:
                self.notas.append(f"{a.id}: se incorpora al final de {L.id}, sin sitio para la curva")
                continue
            La, Lb = self.cortar(L, j)
            c = self.enlace(a.pts[-1], a.heads[-1], Lb.pts[0], Lb.heads[0], f"E_{a.id}_{Lb.id}", min(a.speed, Lb.speed))
            self.link(a, c); self.link(c, Lb)
            if not La.prev and (La in new or La.kind == 'carril') and i * PASO < 80 and d < 2.0:
                # el trozo de antes era el mismo carril dibujado dos veces: fuera
                self.quitar(La)
            else:
                self.cruces.append({'id': f"X_{Lb.id}", 'entries': [(La, 'Priority'), (c, 'Yield')], 'exits': [Lb]})
        # D) comienzo suelto <- interior de otro carril (salida lateral)
        for b in [p for p in self.piezas if not p.prev and not p.closed and p not in new and p.kind == 'carril']:
            hit = self.mas_cercano(b.p0, b.heads[0], {b}, 8.0)
            if not hit:
                continue
            L, d, i = hit
            back = int(math.ceil(max(10.0, 5.0 * d) / PASO))
            j = i - back
            if j < 1:
                self.notas.append(f"{b.id}: sale del principio de {L.id}, sin sitio para la curva")
                continue
            La, Lb = self.cortar(L, j)
            c = self.enlace(La.pts[-1], La.heads[-1], b.pts[0], b.heads[0], f"E_{La.id}_{b.id}", min(La.speed, b.speed))
            i0 = La.next.index(Lb); La.next_w[i0] = 0.7
            self.link(La, c, 0.3); self.link(c, b)
        # E) carriles que se pierden / nacen dentro del mismo eje
        for p, vec in self.pend_drop:
            if not p.next:
                p.merge_target = vec; p.role = 'merge'
                if p.k > vec.k:
                    p.left = vec
                else:
                    p.right = vec
        for p, va, vb in self.pend_new:
            if p not in self.piezas or va not in self.piezas or p.prev or len(p.pts) < 6:
                continue
            j = min(10, len(p.pts) - 3)
            Pa, Pb = self.cortar(p, j)
            self.quitar(Pa)
            c = self.enlace(va.pts[-1], va.heads[-1], Pb.pts[0], Pb.heads[0], f"E_{va.id}_{Pb.id}", va.speed)
            for q in list(va.next):
                if q in va.next:
                    va.next_w[va.next.index(q)] = 0.7
            self.link(va, c, 0.3); self.link(c, Pb); Pb.role = 'aux'
        # G) cruces donde confluyen varios sin control
        ya = {id(x[0]) for c in self.cruces for x in c['entries']}
        for p in self.piezas:
            if p.closed or len(p.prev) < 2 or p.role == 'ring':
                continue
            entr = [q for q in p.prev if id(q) not in ya and not q.closed and q.role != 'rb_approach']
            if len(entr) < 2:
                continue
            entr.sort(key=lambda q: ang(q.heads[-1], p.heads[0]))
            self.cruces.append({'id': f"X_{p.id}", 'entries': [(entr[0], 'Priority')] + [(q, 'Yield') for q in entr[1:]], 'exits': [p]})
        # H) fuentes y sumideros
        for p in self.piezas:
            if p.closed:
                continue
            if not p.next and not p.merge_target:
                p.open_end = True
                if p.role == 'mid':
                    p.role = 'exit'
            if not p.prev:
                p.source = True
                if p.role == 'mid':
                    p.role = 'approach'
        self._validar_referencias()

    def quitar(self, p):
        for q in list(p.next):
            self.unlink(p, q)
        for q in list(p.prev):
            self.unlink(q, p)
        for q in self.piezas:
            if q.left is p: q.left = None
            if q.right is p: q.right = None
            if q.merge_target is p: q.merge_target = None
        self.piezas.remove(p)

    def _glorieta(self, ring):
        R = np.array(ring.pts)
        area = 0.5 * np.sum(R[:-1, 0] * R[1:, 1] - R[1:, 0] * R[:-1, 1])
        if area < 0:
            self.notas.append(f"anillo {ring.id} en sentido horario: se invierte")
            ring.pts = ring.pts[::-1]; ring.heads = [h + math.pi for h in ring.heads[::-1]]; R = np.array(ring.pts)
        c = R[:, :2].mean(0); rad = float(np.mean(np.hypot(R[:, 0] - c[0], R[:, 1] - c[1])))
        g = {'id': 'G_' + ring.eje.name, 'ring': ring, 'entries': [], 'exits': [], 'radius_m': rad}
        n = len(R); seg = np.mean(np.hypot(np.diff(R[:, 0]), np.diff(R[:, 1])))
        for p in list(self.piezas):
            if p.closed or p.kind != 'carril' or 'carril directo' in p.eje.desc.lower():
                continue
            if not p.next and not p.merge_target:
                d = np.hypot(R[:, 0] - p.p1[0], R[:, 1] - p.p1[1]); i = int(d.argmin())
                hacia = math.atan2(c[1] - p.p1[1], c[0] - p.p1[0])
                if d[i] < 50.0 and abs(R[i, 2] - p.p1[2]) < 2.5 and ang(p.heads[-1], hacia) < math.radians(75):
                    adv = int(math.ceil(max(10.0, 0.8 * d[i]) / seg)); q = (i + adv) % n
                    pts, hs = self.curva(p.pts[-1], p.heads[-1], ring.pts[q], ring.heads[q])
                    p.pts += pts[1:]; p.heads += hs[1:]
                    p.role = 'rb_approach'; self.link(p, ring)
                    g['entries'].append((p, int(round((len(pts) - 1) * 1.5 * 100 * 0.25 + 300))))
            if not p.prev:
                d = np.hypot(R[:, 0] - p.p0[0], R[:, 1] - p.p0[1]); i = int(d.argmin())
                desde = math.atan2(p.p0[1] - c[1], p.p0[0] - c[0])
                if d[i] < 50.0 and abs(R[i, 2] - p.p0[2]) < 2.5 and ang(p.heads[0], desde) < math.radians(75):
                    back = int(math.ceil(max(10.0, 0.8 * d[i]) / seg)); q = (i - back) % n
                    pts, hs = self.curva(ring.pts[q], ring.heads[q], p.pts[0], p.heads[0])
                    p.pts = pts[:-1] + p.pts; p.heads = hs[:-1] + p.heads
                    p.role = 'rb_exit'; p.prev.append(ring)
                    g['exits'].append(p)
        self.glorietas.append(g)

    # ------------------------------------------------------------ resumen y salida
    def resumen(self):
        c = collections.Counter(p.role for p in self.piezas)
        return {'piezas': len(self.piezas), 'enlaces': sum(p.kind == 'enlace' for p in self.piezas),
                'km_carril': round(sum(p.length() for p in self.piezas) / 1000, 1), 'roles': dict(c),
                'fuentes': sum(p.source for p in self.piezas), 'finales_abiertos': sum(p.open_end for p in self.piezas),
                'incorporaciones': sum(1 for p in self.piezas if p.merge_target), 'cruces': len(self.cruces),
                'glorietas': [(g['id'], round(g['radius_m'], 1), len(g['entries']), len(g['exits'])) for g in self.glorietas]}


def generar(path=r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/TSL.xml'):
    red = Red(path); red.construir(); red.enlazar(); return red


if __name__ == '__main__':
    red = generar()
    print(json.dumps(red.resumen(), ensure_ascii=False, indent=1))
    for n in red.notas:
        print('NOTA', n)


# ---------------------------------------------------------------- salida para Unreal (mundo del Subfluvial)
# Los IFC del Subfluvial se importaron con Datasmith y su escena lleva esta traslacion (cm), sin giro ni escala:
# UE = (E*100 + OX, -N*100 + OY, Z*100 + OZ). Comprobado con los 50 ventiladores de los tubos (+-3 cm) y el firme.
OX, OY, OZ = -49570891.2, 479653858.3, -6937.6

def a_ue_pt(p):
    return [round(p[0] * 100 + OX, 1), round(-p[1] * 100 + OY, 1), round(p[2] * 100 + OZ, 1)]

def simplificar(pts, tol=0.03, max_seg=25.0):
    P = np.array(pts)
    if len(P) <= 2:
        return pts
    keep = np.zeros(len(P), bool); keep[0] = keep[-1] = True
    stack = [(0, len(P) - 1)]
    while stack:
        a, b = stack.pop()
        if b <= a + 1:
            continue
        A, B = P[a], P[b]; AB = B - A; L2 = float(AB @ AB)
        S = P[a + 1:b]
        if L2 < 1e-9:
            d = np.linalg.norm(S - A, axis=1)
        else:
            t = np.clip(((S - A) @ AB) / L2, 0, 1); d = np.linalg.norm(S - (A + t[:, None] * AB), axis=1)
        i = int(d.argmax())
        if d[i] > tol or math.sqrt(L2) > max_seg:
            m = a + 1 + i; keep[m] = True; stack += [(a, m), (m, b)]
    return [pts[i] for i in np.nonzero(keep)[0]]

def a_ue(red):
    def side(p):
        if p.n <= 1 or p.kind == 'enlace':
            return 'RightMost'
        return 'LeftMost' if p.k == 0 else ('RightMost' if p.k == p.n - 1 else 'Middle')
    piezas = []
    for p in red.piezas:
        pts = p.pts[:-1] if p.closed and math.hypot(p.pts[0][0] - p.pts[-1][0], p.pts[0][1] - p.pts[-1][1]) < 0.5 else p.pts
        o = {'id': p.id, 'pts': [a_ue_pt(q) for q in simplificar(pts)], 'lane': p.eje.name if p.eje else None,
             'role': p.role, 'speed': p.speed, 'type': 'enlace' if p.kind == 'enlace' else 'landxml',
             'name': p.eje.desc if p.eje else '', 'width': 350.0, 'index': p.k, 'edge_lanes': p.n,
             'next': [q.id for q in p.next], 'next_w': list(p.next_w),
             'left': p.left.id if p.left else None, 'right': p.right.id if p.right else None, 'side': side(p)}
        if p.closed: o['closed'] = True
        if p.open_end: o['open_end'] = True
        if p.merge_target is not None: o['merge_target'] = p.merge_target.id
        piezas.append(o)
    cruces = []
    for c in red.cruces:
        X = c['exits'][0]
        cruces.append({'id': c['id'], 'center': a_ue_pt(X.pts[0]),
                       'entries': [{'lane': q.id, 'rule': r} for q, r in c['entries']],
                       'exits': [x.id for x in c['exits']],
                       'routes': [[q.id, x.id] for q, _ in c['entries'] for x in c['exits']]})
    glorietas = [{'id': g['id'], 'ring': g['ring'].id, 'entries': [{'lane': p.id, 'stopline_cm': sl} for p, sl in g['entries']],
                  'exits': [p.id for p in g['exits']], 'radius_m': round(g['radius_m'], 1), 'ring_lanes_real': 1,
                  'outer': None, 'yield_to': []} for g in red.glorietas]
    entradas = []
    for p in red.piezas:
        if p.source and not p.closed:
            vph = 500 if p.speed >= 70 else (250 if p.speed >= 50 else 80)
            entradas.append({'lane': p.id, 'vph': vph})
    allp = np.array([q for o in piezas for q in o['pts']])
    bbox = [float(allp[:, 0].min()), float(allp[:, 1].min()), float(allp[:, 0].max()), float(allp[:, 1].max())]
    return {'version': 2, 'origen': 'TSL.xml (Istram, ETRS89/UTM30) + traslacion Datasmith del Subfluvial',
            'traslacion_cm': [OX, OY, OZ], 'atribucion': '', 'piezas': piezas, 'cruces': cruces, 'glorietas': glorietas,
            'entradas': entradas, 'superficie': {'strips': [], 'fans': []}, 'bbox': bbox,
            'vista': [round((bbox[0] + bbox[2]) / 2, 1), round((bbox[1] + bbox[3]) / 2, 1), 0.0],
            'resumen': red.resumen(), 'notas': red.notas}
