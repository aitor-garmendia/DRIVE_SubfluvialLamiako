"""Ajuste de los carriles al firme real del mapa (perfiles de ue_muestrear_firme.py).

Bajo Artaza los carriles que salen de las secciones del LandXML (2022) no casan con el firme actual: el Eje32D_M1
llevaba un bordillo a 0,75 m de su eje y el Eje36D_M0 iba 15-40 cm por encima del suelo con un escalon a 1 m; los
coches encallaban una rueda y se quedaban acelerando sin moverse.

Para cada estacion de cada carril:
  - franja llana alrededor del eje: se extiende a cada lado mientras hay suelo y el salto entre dos muestras seguidas
    (25 cm) no pasa de SALTO_BORDE_CM (bordillo, escalon o hueco);
  - si un borde queda a menos de HOLGURA_CM del eje, el carril se desplaza hacia dentro sin acercarse al otro borde
    a menos de HOLGURA_CM (si no caben los dos, se centra en la franja); como mucho DESPL_MAX_CM;
  - la cota del carril pasa a la del suelo en su nueva posicion si difieren mas de COTA_MIN_CM.
Pero donde el mapa tiene una linea pintada a cada lado (marcas_mapa.json.gz, de ue_exportar_marcas_mapa.py), MANDAN
LAS MARCAS: el carril se centra entre ellas y el firme solo corrige la cota. Las marcas del mapa no son exactamente las
de los IFC de 2025 de los que sale la red (Eje82D_M2 iba sobre la linea de borde, Eje73D_M0 a 40 cm), y la holgura
por el firme sacaba carriles de su carril pintado (Eje36D_M0 a 1 m): el usuario veia que no casaban con la geometria.
Los desplazamientos se suavizan a lo largo del carril. Los puntos de union entre piezas (nudos) tambien se mueven: cada
nudo con la mediana de lo que miden los carriles que llegan o salen de el (solo carriles, con varias medidas cerca y con
su ancho habitual: las cunas de los carriles que nacen o mueren no cuentan); los nudos del anillo de las glorietas y su
union con accesos y salidas no se mueven. Los enlaces (E_) y las piezas cortas se rehacen entre sus nudos siguiendo el
centro entre las lineas pintadas sin cerrar el radio (_suave). Solo cuentan las lineas longitudinales del mapa
(continuas C_M y discontinuas D_M), no las flechas ni las marcas transversales.
Las muestras deben tomarse sobre la red SIN ajustar (a_ue(red, firme=False)).
"""
import gzip, json, math, os
import numpy as np

AQUI = os.path.dirname(os.path.abspath(__file__))
MUESTRAS = os.path.join(AQUI, 'firme_muestras.json.gz')
MARCAS_MAPA = os.path.join(AQUI, 'marcas_mapa.json.gz')
MARCA_ANCHO_MIN_CM, MARCA_ANCHO_MAX_CM = 260.0, 430.0   # entre las dos lineas que delimitan UN carril (mas ancho: se ha saltado un hueco de discontinua y cogido la linea de otro carril)
MARCA_ANCHO_TOL_CM = 35.0   # cada carril tiene su ancho (mediana de lo medido); mas ancho o mas estrecho es una cuna
                            # de un carril que nace o muere (Eje70D_M2: 4,3 m con el auxiliar abriendose, centro 1,3 m
                            # a la derecha) o una linea de otro carril
MARCA_ANCHO_MIN_EST = 8     # estaciones medidas para fijar el ancho del carril
MARCA_BAJO_FIRME_CM = 6.0   # marcas mas hundidas en el firme no se ven
MARCA_SOBRE_FIRME_CM = 20.0  # ni las que flotan (otra capa u otro nivel)
MARCA_LON_CM = 80.0         # lineas que cuentan: a menos de esto hacia delante/atras de la estacion
MARCA_DESC_MAX_CM = 200.0
MARCA_SUAVIZADO_EST = 9     # mediana del descentrado (estaciones de 2 m)
GLORIETA_SIN_MARCAS_CM = 2500.0   # final de los accesos y principio de las salidas: la curva al anillo no se toca
SALTO_BORDE_CM = 4.0
HOLGURA_CM = 110.0          # medio coche (~90 cm) + margen
HOLGURA_CAIDA_CM = 150.0    # junto a una caida de mas de CAIDA_CM
CAIDA_CM = 15.0
EXTRA_CURVA_CM = 80.0       # holgura extra por el exterior de una curva de R_REF_M (proporcional a la curvatura)
R_REF_M = 120.0
R_CURVA_M = 600.0           # con radios mayores no se aplica...
R_CURVA_MIN_M = 80.0        # ...ni en curvas mas cerradas (van despacio y apartarse hacia dentro cierra aun mas el giro)
VECINO_MIN_CM = 270.0       # distancia minima al carril vecino tras desplazar
HUECO_JUNTA_CM = 75.0       # junta sin suelo que aun cuenta como escalon si detras hay suelo a otra altura
DESPL_MAX_CM = 150.0
COTA_MIN_CM = 5.0
LARGO_MIN_CM = 2000.0
LARGO_DESPL_CM = 4000.0     # mas cortas: solo cota (no hay sitio para rampas suaves)
EXTREMO_CM = 600.0
PENDIENTE_LAT = 0.02        # cm de desplazamiento (o de cota) por cm recorrido
REDONDEO_EST = 9            # media movil final (estaciones de 2 m)
# Nudos (puntos de union entre piezas): se mueven con lo que miden las marcas junto a ellos, igual para todas las
# piezas que llegan o salen de el (sin huecos). Antes no se movian y el carril llegaba a su centro con una rampa de
# hasta 75 m: a menos de 10 m de un extremo el 12 % de las estaciones iba a mas de 50 cm del centro pintado.
NUDO_VENTANA_CM = 800.0     # marcas medidas a menos de esto del extremo
NUDO_PIEZA_CORTA_CM = 1500.0   # piezas mas cortas: el mismo desplazamiento en las dos puntas
NUDO_MIN_MEDIDAS = 3        # estaciones con medida en esa ventana
NUDO_DESACUERDO_CM = 60.0   # si los carriles de un nudo piden cosas mas distintas, se usa la mediana
EXTREMO_NUDO_CM = 200.0     # tramo plano en cada punta con el valor del nudo (tangente continua)
# Enlaces y piezas cortas: ajuste suave entre los nudos siguiendo las lineas pintadas (mas pendiente que los carriles)
PASO_SUAVE_CM = 100.0
PLANO_SUAVE_CM = 100.0
LAMBDAS_SUAVE = (0.3, 1.0, 3.0, 10.0, 30.0, 100.0, 300.0, 1000.0, 1e4)
RADIO_SUAVE_REL = 0.8
RADIO_OK_M = 150.0
SUAVIZADO_SUAVE_EST = 5
AJUSTE_PUNTA_CM = 300.0     # la ultima correccion para que la punta caiga en su nudo se reparte en estos cm


def tipo_marca(lab):
    """'C' linea continua, 'D' discontinua, None el resto (flechas M-x, marcas transversales T_M, ...): solo las
    lineas longitudinales delimitan carriles; una punta de flecha a 30 cm del eje se tomaba por una linea (Eje67D_M2)."""
    import re
    m = re.search(r'(?:^|_)([CD])_?M[_\d]', lab)
    return m.group(1) if m else None


def compactar_marcas_mapa(src=os.path.join(AQUI, 'marcas_mapa.json'), dst=MARCAS_MAPA):
    """marcas_mapa.json (ue_exportar_marcas_mapa.py) -> marcas_mapa.json.gz: vertices unicos de las lineas en rejilla de
    10 cm, con su tipo (0 continua, 1 discontinua)."""
    d = json.load(open(src))
    filas = []
    for m in d['mallas']:
        t = tipo_marca(m['lab'])
        if t is None:
            continue
        for p in m['pts']:
            filas.append((round(p[0] / 10.0), round(p[1] / 10.0), round(p[2] / 10.0), 0 if t == 'C' else 1))
    P = np.unique(np.array(filas, np.int64), axis=0)
    P[:, :3] *= 10
    with gzip.open(dst, 'wt', encoding='utf-8') as f:
        json.dump({'mapa': d.get('mapa'), 'columnas': 'x y z tipo(0 continua, 1 discontinua)', 'pts': P.tolist()}, f,
                  separators=(',', ':'))
    return len(P)


_MARCAS = None
_MARCAS_TIPO = [None]


def _marcas():
    global _MARCAS
    if _MARCAS is None:
        if not os.path.exists(MARCAS_MAPA):
            _MARCAS = (None, None)
        else:
            from scipy.spatial import cKDTree
            with gzip.open(MARCAS_MAPA, 'rt', encoding='utf-8') as f:
                M = np.array(json.load(f)['pts'], float)
            _MARCAS = (M[:, :3], cKDTree(M[:, :2]))
            _MARCAS_TIPO[0] = M[:, 3].astype(int) if M.shape[1] > 3 else np.zeros(len(M), int)
    return _MARCAS


def _descentrados(p, P, acum, ss, anchos=None):
    """Por estacion: cuanto hay que mover el carril (cm, + derecha) para centrarlo entre las lineas pintadas del mapa,
    o NaN si no hay una linea a cada lado (o es la curva de union de una glorieta)."""
    M, kd = _marcas()
    out = np.full(len(ss), np.nan)
    if anchos is not None:
        anchos[:] = [np.nan] * len(ss)
    if M is None:
        return out
    L = acum[-1]
    for k, s_ in enumerate(ss):
        if (p.get('role') == 'rb_approach' and s_ > L - GLORIETA_SIN_MARCAS_CM) or                 (p.get('role') == 'rb_exit' and s_ < GLORIETA_SIN_MARCAS_CM):
            continue
        i = min(max(1, int(np.searchsorted(acum, s_))), len(P) - 1)
        x, y, z = (float(np.interp(s_, acum, P[:, c])) for c in range(3))
        dx, dy = P[i, 0] - P[i - 1, 0], P[i, 1] - P[i - 1, 1]; n = math.hypot(dx, dy) or 1.0; dx, dy = dx / n, dy / n
        idx = kd.query_ball_point((x, y), 450.0)
        if not idx:
            continue
        Q = M[idx]
        lon = (Q[:, 0] - x) * dx + (Q[:, 1] - y) * dy; lat = -(Q[:, 0] - x) * dy + (Q[:, 1] - y) * dx
        ok = (np.abs(lon) < MARCA_LON_CM) & (np.abs(Q[:, 2] - z) < 250)
        izq = lat[ok & (lat < -20)]; der = lat[ok & (lat > 20)]
        if len(izq) == 0 or len(der) == 0:
            continue
        di, dd = -izq.max(), der.min()
        if MARCA_ANCHO_MIN_CM <= di + dd <= MARCA_ANCHO_MAX_CM:
            out[k] = float(np.clip((dd - di) / 2.0, -MARCA_DESC_MAX_CM, MARCA_DESC_MAX_CM))
            if anchos is not None:
                anchos[k] = di + dd
    return out


def filtrar_ocultas(doc, m):
    """Quita de las marcas las que quedan tapadas por el firme del mapa (mas de MARCA_BAJO_FIRME_CM por debajo del
    suelo muestreado en ese punto) o flotando (mas de MARCA_SOBRE_FIRME_CM por encima): el mapa tiene varias capas de
    marcas y bajo el Eje73D_M0 hay una continua 20 cm por debajo del asfalto que no se ve. Las que no tienen suelo
    muestreado cerca se quedan. doc: red SIN ajustar (la de las muestras). Devuelve cuantas quita."""
    global _MARCAS
    M, kd = _marcas()
    if M is None or m is None:
        return 0
    paso, lat_max = m['paso_lat'], m['lat_max']
    mejor = np.full(len(M), np.inf); dif = np.full(len(M), np.nan)
    for p in doc['piezas']:
        mp = m['piezas'].get(p['id'])
        if mp is None or p.get('role') == 'ring' or len(p['pts']) < 2:
            continue
        P = np.array(p['pts'], float); ac = np.r_[0, np.cumsum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])))]
        if abs(ac[-1] - mp['largo']) > 200.0:
            continue
        for s_, fila in mp['est']:
            i = min(max(1, int(np.searchsorted(ac, s_))), len(P) - 1)
            x, y, z = (float(np.interp(s_, ac, P[:, c])) for c in range(3))
            dx, dy = P[i, 0] - P[i - 1, 0], P[i, 1] - P[i - 1, 1]; n = math.hypot(dx, dy) or 1.0; dx, dy = dx / n, dy / n
            idx = np.array(kd.query_ball_point((x, y), lat_max), int)
            if not len(idx):
                continue
            Q = M[idx]
            lon = (Q[:, 0] - x) * dx + (Q[:, 1] - y) * dy; lat = -(Q[:, 0] - x) * dy + (Q[:, 1] - y) * dx
            kk = np.round((lat + lat_max) / paso).astype(int)
            for j, k_, lo, q in zip(idx, kk, np.abs(lon), Q):
                if lo > 100.0 or lo >= mejor[j] or abs(q[2] - z) > 250.0 or not 0 <= k_ < len(fila) or fila[k_] is None:
                    continue
                mejor[j] = lo; dif[j] = q[2] - (z + fila[k_])
    oculta = (dif < -MARCA_BAJO_FIRME_CM) | (dif > MARCA_SOBRE_FIRME_CM)
    if oculta.any():
        from scipy.spatial import cKDTree
        _MARCAS = (M[~oculta], cKDTree(M[~oculta][:, :2]))
        _MARCAS_TIPO[0] = _MARCAS_TIPO[0][~oculta]
    return int(oculta.sum())


def cargar(path=MUESTRAS):
    if not os.path.exists(path):
        return None
    with gzip.open(path, 'rt', encoding='utf-8') as f:
        return json.load(f)


def _estacion(fila, paso, lat_max, curv=0.0):
    """(desplazamiento cm (+ derecha), cota del suelo en la nueva posicion respecto al carril o None, sin_suelo)."""
    n = len(fila); c = n // 2
    if fila[c] is None:
        return 0.0, None, True                          # eje sobre un hueco: no se mueve (ver abajo)
    kl = c
    while kl - 1 >= 0 and fila[kl - 1] is not None and abs(fila[kl - 1] - fila[kl]) <= SALTO_BORDE_CM:
        kl -= 1
    kr = c
    while kr + 1 < n and fila[kr + 1] is not None and abs(fila[kr + 1] - fila[kr]) <= SALTO_BORDE_CM:
        kr += 1
    lat = lambda k: -lat_max + k * paso

    def borde(k, paso_k):
        """Salto (cm) del borde de la franja en k hacia fuera, o None si es un hueco ancho / el final del perfil.
        Solo cuentan los ESCALONES (bordillo, cambio de nivel), tambien con una junta sin suelo de hasta
        HUECO_JUNTA_CM en medio (Eje36D_M0: junta de 25 cm y 45 cm mas abajo). Los huecos anchos no mueven el carril:
        en SinRenderDoc faltan trozos de firme que en el mapa principal cubre la fotogrametria (Eje35 bajo la
        estructura, Eje122, Eje81) y alli el carril quedaria descolocado."""
        for j in range(1, int(HUECO_JUNTA_CM / paso) + 2):
            q = k + paso_k * j
            if not 0 <= q < n:
                return None
            if fila[q] is not None:
                d = abs(fila[q] - fila[k])
                return d if d > SALTO_BORDE_CM else None
        return None

    si, sd = borde(kl, -1), borde(kr, +1)
    izq = lat(kl) - paso / 2 if si is not None else -1e9
    der = lat(kr) + paso / 2 if sd is not None else 1e9
    hi = HOLGURA_CAIDA_CM if (si or 0) > CAIDA_CM else HOLGURA_CM
    hd = HOLGURA_CAIDA_CM if (sd or 0) > CAIDA_CM else HOLGURA_CM
    # en curva los coches se abren (el controlador va 0,6-0,8 m hacia fuera a 45 km/h con R 120 m: Eje36D_M0 se
    # estrellaba contra la isleta de la bifurcacion bajo Artaza): mas holgura por el exterior
    if 1.0 / (R_CURVA_M * 100.0) < abs(curv) <= 1.0 / (R_CURVA_MIN_M * 100.0):
        extra = min(EXTRA_CURVA_CM, EXTRA_CURVA_CM * R_REF_M * 100.0 * abs(curv))
        if curv > 0:
            hi += extra        # giro a la derecha (rumbo creciente en UE): el exterior es la izquierda
        else:
            hd += extra
    shift = 0.0
    if der - izq < hi + hd:
        shift = (izq + der) / 2 if abs(izq) < 1e8 and abs(der) < 1e8 else 0.0
    elif der < hd:
        shift = der - hd                                # hacia la izquierda (negativo)
    elif izq > -hi:
        shift = izq + hi
    # los huecos no empujan, pero tampoco hay que acercarse a ellos al apartarse de un escalon (Eje82D_M2, Eje35D_M0)
    izq_any = lat(kl) - paso / 2 if kl > 0 else -1e9
    der_any = lat(kr) + paso / 2 if kr < n - 1 else 1e9
    if shift > 0:
        shift = min(shift, max(0.0, der_any - HOLGURA_CM))
    elif shift < 0:
        shift = max(shift, min(0.0, izq_any + HOLGURA_CM))
    shift = float(np.clip(shift, -DESPL_MAX_CM, DESPL_MAX_CM))
    k = int(round((shift + lat_max) / paso)); k = min(max(k, kl), kr)
    return shift, fila[k], False


def _curvaturas(P, acum, ss, base=600.0):
    """Curvatura (1/cm) en cada estacion, con signo: + = giro a la derecha (rumbo creciente en UE, Y hacia abajo)."""
    def pt(s_):
        return np.array([np.interp(s_, acum, P[:, 0]), np.interp(s_, acum, P[:, 1])])
    out = []
    for s_ in ss:
        a, b, c = pt(max(0.0, s_ - base)), pt(s_), pt(min(acum[-1], s_ + base))
        if np.hypot(*(b - a)) < 1 or np.hypot(*(c - b)) < 1:
            out.append(0.0); continue
        d = (math.atan2(c[1] - b[1], c[0] - b[0]) - math.atan2(b[1] - a[1], b[0] - a[0]) + math.pi) % (2 * math.pi) - math.pi
        out.append(d / max(1.0, 0.5 * (np.hypot(*(b - a)) + np.hypot(*(c - b)))))
    return out


RADIO_BASE_CM = 300.0


def _radio_min(P, base=RADIO_BASE_CM):
    """Radio minimo (cm) por la circunferencia que pasa por los puntos a -base, 0 y +base cm a lo largo de la curva (lo
    que nota un coche; el cambio de rumbo entre segmentos de 1 m convierte 1 cm de ruido en un radio de 100 m)."""
    Q = np.asarray(P, float)[:, :2]
    if len(Q) < 2:
        return 1e12
    ac = np.r_[0, np.cumsum(np.hypot(*np.diff(Q, axis=0).T))]
    if ac[-1] < 2 * base:
        base = ac[-1] / 2
    if base < 50.0:
        return 1e12
    ss = np.arange(base, ac[-1] - base + 1e-6, max(50.0, base / 3))
    A = np.column_stack([np.interp(ss - base, ac, Q[:, c]) for c in range(2)])
    B = np.column_stack([np.interp(ss, ac, Q[:, c]) for c in range(2)])
    C = np.column_stack([np.interp(ss + base, ac, Q[:, c]) for c in range(2)])
    a = np.hypot(*(B - C).T); b = np.hypot(*(A - C).T); c = np.hypot(*(A - B).T)
    cruz = np.abs((B[:, 0] - A[:, 0]) * (C[:, 1] - A[:, 1]) - (B[:, 1] - A[:, 1]) * (C[:, 0] - A[:, 0]))
    k = 2.0 * cruz / np.maximum(a * b * c, 1e-9)
    return 1.0 / max(float(k.max()), 1e-12)


def _suavizar(v, w=5):
    v = np.asarray(v, float)
    if len(v) < 3:
        return v
    r = w // 2
    med = np.array([np.median(v[max(0, i - r):i + r + 1]) for i in range(len(v))])
    return np.array([med[max(0, i - r):i + r + 1].mean() for i in range(len(v))])


def _rampa(v, ss, L, envolvente=True, n0=0.0, n1=0.0, extremo=EXTREMO_CM, pend=PENDIENTE_LAT):
    """Cambios suaves a lo largo del carril: como mucho pend cm por cm recorrido, y en los extremo cm de cada punta el
    valor de su nudo (n0 al principio, n1 al final: lo que se mueve el punto de union con las piezas vecinas; 0 = no se
    mueve). Con envolvente, el valor necesario se alcanza entero donde hace falta y se empieza a mover antes (en la
    curva del Eje36D_M0 un desplazamiento de 0 a 62 cm en 25 m dejo el radio en 53 m y los coches se salian)."""
    v = np.asarray(v, float)
    d = np.abs(ss[:, None] - ss[None, :]) * pend
    if envolvente:
        pos = np.max(np.maximum(v, 0.0)[None, :] - d, axis=1).clip(min=0.0)
        neg = np.min(np.minimum(v, 0.0)[None, :] + d, axis=1).clip(max=0.0)
        v = pos + neg
    a0 = pend * np.maximum(0.0, ss - extremo); a1 = pend * np.maximum(0.0, L - ss - extremo)
    lo = np.maximum(n0 - a0, n1 - a1); hi = np.minimum(n0 + a0, n1 + a1)
    malo = lo > hi                                       # pieza corta con nudos muy distintos: transicion directa
    if malo.any():
        u = np.clip(ss / max(L, 1.0), 0.0, 1.0); m_ = n0 + (n1 - n0) * u * u * (3 - 2 * u)
        lo[malo] = m_[malo]; hi[malo] = m_[malo]
    v = np.clip(v, lo, hi)
    # redondear las esquinas de las rampas (cada cambio brusco de pendiente es una curva cerrada)
    r = REDONDEO_EST // 2
    v = np.array([v[max(0, i - r):i + r + 1].mean() for i in range(len(v))])
    return np.clip(v, lo, hi)


def _desplazar(P, sh, dz=None):
    """Mueve cada punto de P sh cm hacia su derecha (normal (-dy, dx) en UE) y dz cm en vertical."""
    Q = P.copy()
    for i in range(len(P)):
        a_, b_ = P[max(0, i - 1)], P[min(len(P) - 1, i + 1)]
        dx, dy = b_[0] - a_[0], b_[1] - a_[1]; n = math.hypot(dx, dy) or 1.0; dx, dy = dx / n, dy / n
        Q[i, 0] = P[i, 0] - dy * sh[i]; Q[i, 1] = P[i, 1] + dx * sh[i]
        if dz is not None:
            Q[i, 2] = P[i, 2] + dz[i]
    return Q


def _normal(P, fin):
    """Normal derecha (UE) en el principio (fin=False) o el final de la polilinea."""
    a_, b_ = (P[-2], P[-1]) if fin else (P[0], P[1])
    dx, dy = b_[0] - a_[0], b_[1] - a_[1]; n = math.hypot(dx, dy) or 1.0
    return np.array([-dy / n, dx / n])


def _suave(P, acum, ss, c, n0, n1, medir=None):
    """Perfil lateral (cm, + derecha) de una pieza corta o un enlace: n0 y n1 en las puntas (planas
    PLANO_SUAVE_CM, tangente continua con las vecinas) y en medio lo mas cerca posible de c (centro entre las lineas
    pintadas, NaN = sin medida) sin cerrar el radio: se prueba con suavizados crecientes hasta que el radio minimo no
    baja de RADIO_SUAVE_REL del original (o queda por encima de RADIO_OK_M). medir(Q) vuelve a medir c sobre la
    curva ya movida (el carril pintado se sigue desde la posicion corregida, no desde la recta original)."""
    L = acum[-1]; N = len(ss)
    fijo = (ss <= PLANO_SUAVE_CM) | (ss >= L - PLANO_SUAVE_CM)
    fijo[:2] = True; fijo[-2:] = True
    val = np.where(ss < L / 2, n0, n1) / 100.0
    libre = ~fijo
    h = max(0.5, float(np.mean(np.diff(ss))) / 100.0)
    D2 = np.zeros((max(0, N - 2), N))
    for i in range(N - 2):
        D2[i, i:i + 3] = (1.0, -2.0, 1.0)
    D2 /= h * h
    r0 = _radio_min(P)

    def resolver(c_, lam):
        w = (~np.isnan(c_)).astype(float); cc = np.nan_to_num(c_) / 100.0
        A = np.vstack([np.diag(w), math.sqrt(lam) * D2]); b = np.r_[w * cc, np.zeros(len(D2))]
        t = val.copy()
        if libre.any():
            x = np.linalg.lstsq(A[:, libre], b - A[:, fijo] @ val[fijo], rcond=None)[0]
            t[libre] = x
        return t * 100.0

    def acotar(t):
        v = c[~np.isnan(c)]
        lo = min(n0, n1, float(v.min()) if len(v) else 0.0); hi = max(n0, n1, float(v.max()) if len(v) else 0.0)
        return np.clip(t, lo, hi)

    def aceptable(t):
        Q = _desplazar(P, np.interp(acum, ss, t))
        r = _radio_min(Q)
        return r >= min(RADIO_SUAVE_REL * r0, RADIO_OK_M * 100.0) or r >= RADIO_OK_M * 100.0

    c = np.clip(c, -DESPL_MAX_CM, DESPL_MAX_CM)
    sin = resolver(np.full(N, np.nan), 1.0)              # solo la transicion entre los nudos
    if np.sum(~np.isnan(c)) < 3 or libre.sum() < 2:
        return sin, False
    t = None
    for paso in range(2):
        for lam in LAMBDAS_SUAVE:
            cand = acotar(resolver(c, lam))
            if aceptable(cand):
                t = cand
                break
        if t is None or medir is None:
            break
        c2 = medir(_desplazar(P, np.interp(acum, ss, t)))
        c = np.where(np.isnan(c2), np.nan, t + c2)
    return (sin, False) if t is None else (t, True)


def _mediana_movil(v, w):
    v = np.asarray(v, float)
    if not np.any(~np.isnan(v)):
        return v
    r_ = w // 2
    return np.array([np.nanmedian(v[max(0, i - r_):i + r_ + 1]) if not np.isnan(v[i]) else np.nan
                     for i in range(len(v))])


def _puntas(v, ss, L, n0, n1, extremo, pend):
    """Solo el limite de las puntas de _rampa (valor del nudo en cada extremo y pendiente maxima hasta el)."""
    return _rampa(v, ss, L, envolvente=False, n0=n0, n1=n1, extremo=extremo, pend=pend) if len(v) else v


def _cota(mp, sh_est):
    """Cota del suelo (cm respecto al carril) en la posicion desplazada sh_est de cada estacion del muestreo."""
    paso, lat_max = _MUESTRAS_PASO
    dz = []
    for (_, fila), e_ in zip(mp['est'], sh_est):
        k = int(round((e_ + lat_max) / paso))
        b_ = fila[k] if 0 <= k < len(fila) else None
        dz.append(0.0 if b_ is None else float(b_))
    return dz


_MUESTRAS_PASO = (25.0, 350.0)


def ajustar(doc, muestras=None, notas=None):
    """Mueve los puntos de doc['piezas'] (UE, cm). Devuelve un resumen."""
    global _MUESTRAS_PASO
    m = muestras if muestras is not None else cargar()
    if m is None:
        return {'ajustadas': 0, 'motivo': 'sin muestras'}
    paso, lat_max = m['paso_lat'], m['lat_max']
    _MUESTRAS_PASO = (paso, lat_max)
    ocultas = filtrar_ocultas(doc, m)
    por_id = {p['id']: p for p in doc['piezas']}
    res = {'ajustadas': 0, 'desplazadas': 0, 'recotadas': 0, 'max_despl_cm': 0.0, 'max_cota_cm': 0.0, 'sin_suelo': 0,
           'marcas_ocultas': ocultas, 'con_marcas': 0, 'nudos_movidos': 0, 'max_nudo_cm': 0.0, 'suaves_centradas': 0, 'detalle': []}

    # 0) por pieza: estaciones y centro de las lineas pintadas (carriles largos: las del muestreo del firme, cada 2 m;
    #    enlaces y piezas cortas: cada metro)
    info = {}
    for p in doc['piezas']:
        if p.get('role') == 'ring' or len(p['pts']) < 2:
            continue
        P = np.array(p['pts'], float)
        acum = np.r_[0, np.cumsum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])))]
        L = acum[-1]
        if L < 1.0:
            continue
        mp = m['piezas'].get(p['id'])
        if mp is not None and abs(L - mp['largo']) > 200.0:
            mp = None                                    # la pieza ha cambiado desde el muestreo
        largo = mp is not None and L >= LARGO_DESPL_CM and not p['id'].startswith('E_')
        if not largo and np.max(np.diff(acum)) > PASO_SUAVE_CM * 1.5:
            # puntos cada metro: con 2 puntos en 16 m (Eje70D_M2b) el desplazamiento no tenia forma y el control del
            # radio no veia la curva
            sd = np.linspace(0.0, L, max(2, int(math.ceil(L / PASO_SUAVE_CM)) + 1))
            P = np.column_stack([np.interp(sd, acum, P[:, c]) for c in range(3)]); acum = sd
        if largo:
            ss = np.array([e[0] for e in mp['est']])
        else:
            ss = np.linspace(0.0, L, max(5, int(math.ceil(L / PASO_SUAVE_CM)) + 1))
        w = []
        desc = _descentrados(p, P, acum, ss, w)
        w = np.array(w, float)
        ref = float(np.nanmedian(w)) if np.sum(~np.isnan(w)) >= MARCA_ANCHO_MIN_EST and not p['id'].startswith('E_') else None
        info[p['id']] = {'P': P, 'acum': acum, 'L': L, 'ss': ss, 'desc': desc, 'w': w, 'ref': ref, 'mp': mp,
                         'largo': largo}
    # ancho de referencia de los enlaces y piezas sin medidas suficientes: el de las vecinas
    for p in doc['piezas']:
        I = info.get(p['id'])
        if I is None or I['ref'] is not None:
            continue
        vec = [info[q]['ref'] for q in (p.get('next') or []) if q in info and info[q]['ref'] is not None]
        vec += [info[q['id']]['ref'] for q in doc['piezas'] if p['id'] in (q.get('next') or []) and q['id'] in info
                and info[q['id']]['ref'] is not None]
        I['ref'] = float(np.mean(vec)) if vec else None
    for pid, I in info.items():
        # el ancho solo filtra junto a los nudos y en enlaces y piezas cortas (alli estan las cunas de los carriles que
        # nacen o mueren); en el interior de un carril largo su ancho puede cambiar (tubos, 3,3 -> 3,9 m)
        d = I['desc'].copy()
        if I['ref'] is not None:
            fuera = np.abs(I['w'] - I['ref']) > MARCA_ANCHO_TOL_CM
            if I['largo']:
                fuera &= (I['ss'] <= NUDO_VENTANA_CM) | (I['ss'] >= I['L'] - NUDO_VENTANA_CM)
            d[fuera] = np.nan
        I['desc'] = _mediana_movil(d, MARCA_SUAVIZADO_EST if I['largo'] else SUAVIZADO_SUAVE_EST)

    # 1) nudos: el final de cada pieza y el principio de cada una de sus siguientes son el mismo punto
    padre = {}

    def raiz(k):
        while padre.setdefault(k, k) != k:
            padre[k] = padre[padre[k]]; k = padre[k]
        return k

    for p in doc['piezas']:
        for q in p.get('next') or []:
            if q in por_id:
                padre[raiz((p['id'], 1))] = raiz((q, 0))
        # pieza corta: sus dos nudos se mueven juntos (con 20 cm de diferencia en 1,5 m, E_Eje120D_M2_Eje31D_T0_C1, en
        # la boca del tunel, quedaba un quiebro de radio 6 m)
        if p['id'] in info and info[p['id']]['L'] < NUDO_PIEZA_CORTA_CM:
            padre[raiz((p['id'], 0))] = raiz((p['id'], 1))
    grupos = {}
    for pid in por_id:
        for e in (0, 1):
            grupos.setdefault(raiz((pid, e)), []).append((pid, e))
    vec_nudo = {}
    for r, miembros in grupos.items():
        fijo = False; aportes = {True: []}
        for pid, e in miembros:
            p = por_id[pid]
            if pid not in info or (p.get('role') == 'rb_approach' and e == 1) or (p.get('role') == 'rb_exit' and e == 0):
                fijo = True; break                      # anillo de glorieta y su union con accesos y salidas: quietos
            I = info[pid]
            cerca = (I['ss'] <= NUDO_VENTANA_CM) if e == 0 else (I['ss'] >= I['L'] - NUDO_VENTANA_CM)
            v = I['desc'][cerca]; v = v[~np.isnan(v)]
            # solo carriles (un enlace mide en plena bifurcacion: Eje106 -> tubo T2) y con varias medidas (una estacion
            # suelta al final del Eje31D_T3_C1 pedia -122 cm y metia el enlace en la franja pintada del tubo)
            if len(v) >= NUDO_MIN_MEDIDAS and not pid.startswith('E_'):
                aportes[True].append(float(np.median(v)) * _normal(I['P'], e == 1))
        if fijo:
            vec_nudo[r] = np.zeros(2); continue
        a = aportes[True]
        if not a:
            vec_nudo[r] = np.zeros(2); continue
        A = np.array(a)
        n_ref = A[0] / (np.hypot(*A[0]) or 1.0)
        proy = A @ n_ref
        v = np.median(A, axis=0) if len(A) > 2 and np.ptp(proy) > NUDO_DESACUERDO_CM else A.mean(axis=0)
        mod = float(np.hypot(*v))
        if mod > DESPL_MAX_CM:
            v = v * DESPL_MAX_CM / mod
        vec_nudo[r] = v
        if mod < 4.0:
            vec_nudo[r] = np.zeros(2)
        elif mod >= 5.0:
            res['nudos_movidos'] += 1; res['max_nudo_cm'] = max(res['max_nudo_cm'], min(mod, DESPL_MAX_CM))

    def n_punta(pid, e):
        I = info[pid]
        v = float(vec_nudo[raiz((pid, e))] @ _normal(I['P'], e == 1))
        return v

    # 2) cada pieza entre sus nudos
    for p in doc['piezas']:
        if p['id'] not in info:
            continue
        I = info[p['id']]; P, acum, L, ss, desc, mp = I['P'], I['acum'], I['L'], I['ss'], I['desc'], I['mp']
        n0, n1 = n_punta(p['id'], 0), n_punta(p['id'], 1)
        if I['largo']:
            cv = _curvaturas(P, acum, ss)
            # sin acercarse a menos de VECINO_MIN_CM del carril de al lado en el sentido del desplazamiento (Eje81D_M0b se
            # echaba 1,4 m encima del M1b, que va sobre el hueco entre calzadas); antes de las rampas, para que queden suaves
            Pst = np.array([[np.interp(s_, acum, P[:, 0]), np.interp(s_, acum, P[:, 1])] for s_ in ss])
            topes = {1.0: np.full(len(ss), 1e9), -1.0: np.full(len(ss), 1e9)}
            for lado, signo in (('right', 1.0), ('left', -1.0)):
                q = por_id.get(p.get(lado) or '')
                if q is None:
                    continue
                Qv = np.array(q['pts'], float)[:, :2]
                dv = np.array([np.min(np.hypot(Qv[:, 0] - x, Qv[:, 1] - y)) for x, y in Pst])
                tope = np.maximum(0.0, dv - VECINO_MIN_CM)
                # el tope tambien en rampa (solo crece PENDIENTE_LAT desde sus minimos): las rampas del desplazamiento
                # se extienden a los lados y no deben pasarse
                topes[signo] = np.min(tope[None, :] + np.abs(ss[:, None] - ss[None, :]) * PENDIENTE_LAT, axis=1)

            def limitar(v):
                v = v.copy()
                for signo, t in topes.items():
                    m_ = v * signo > 0
                    v[m_] = signo * np.minimum(np.abs(v[m_]), t[m_])
                return v

            def calcular(curvas):
                sh_, dz_, nos_ = [], [], 0
                for (_, fila), c_, e_ in zip(mp['est'], cv if curvas else [0.0] * len(cv), desc):
                    if not np.isnan(e_):
                        # mandan las lineas pintadas del mapa: centrado entre ellas, cota del suelo en esa posicion
                        kk = int(round((e_ + lat_max) / paso))
                        b_ = fila[kk] if 0 <= kk < len(fila) else None
                        sh_.append(e_ if abs(e_) >= 4.0 else 0.0); dz_.append(0.0 if b_ is None else float(b_))
                        continue
                    a_, b_, sin_ = _estacion(fila, paso, lat_max, c_)
                    sh_.append(a_); dz_.append(0.0 if b_ is None else float(b_)); nos_ += sin_
                sh_ = _suavizar(sh_, 3)
                sh_ = limitar(_rampa(limitar(sh_), ss, L, n0=n0, n1=n1, extremo=EXTREMO_NUDO_CM))
                # la union con las vecinas manda sobre el tope del vecino (si no, quedaria un hueco)
                sh_ = _puntas(sh_, ss, L, n0, n1, EXTREMO_NUDO_CM, PENDIENTE_LAT)
                dz_ = _rampa(_suavizar(dz_), ss, L, envolvente=False)
                if np.max(np.abs(dz_)) < COTA_MIN_CM:
                    dz_[:] = 0.0
                return sh_, dz_, nos_, _desplazar(P, np.interp(acum, ss, sh_), np.interp(acum, ss, dz_))

            sh, dz, nos, Q = calcular(True)
            # la holgura de curva no debe cerrar el giro (Eje98D_M0 pasaba de R 71 a 44 m por la rampa del tramo vecino)
            if _radio_min(Q) < 0.8 * _radio_min(P):
                sh, dz, nos, Q = calcular(False)
            centrada = False
        else:
            def medir(Qm, p=p, ss=ss, ref=I['ref']):
                aq = np.r_[0, np.cumsum(np.hypot(np.diff(Qm[:, 0]), np.diff(Qm[:, 1])))]
                w_ = []
                d_ = _descentrados(p, Qm, aq, np.minimum(ss, aq[-1]), w_)
                if ref is not None:
                    d_[np.abs(np.array(w_, float) - ref) > MARCA_ANCHO_TOL_CM] = np.nan
                return _mediana_movil(d_, SUAVIZADO_SUAVE_EST)

            sh, centrada = _suave(P, acum, ss, desc, n0, n1, medir)
            dz = np.zeros(len(ss)); nos = 0
            if mp is not None and L >= LARGO_MIN_CM:
                sm = np.array([e[0] for e in mp['est']])
                dzm = _rampa(_suavizar(_cota(mp, np.interp(sm, ss, sh))), sm, L, envolvente=False)
                if np.max(np.abs(dzm)) >= COTA_MIN_CM:
                    dz = np.interp(ss, sm, dzm)
            Q = _desplazar(P, np.interp(acum, ss, sh), np.interp(acum, ss, dz))
            res['suaves_centradas'] += centrada
        # las puntas, exactamente en su nudo (cada pieza se mueve por su normal y en un nudo los rumbos difieren un poco)
        for e, idx in ((0, 0), (1, len(Q) - 1)):
            dlt = (P[idx, :2] + vec_nudo[raiz((p['id'], e))]) - Q[idx, :2]
            if np.hypot(*dlt) > 0.05:
                dist = acum if e == 0 else L - acum
                Q[:, :2] += np.outer(np.clip(1.0 - dist / AJUSTE_PUNTA_CM, 0.0, 1.0), dlt)
        if np.max(np.abs(sh)) < 5.0 and not np.any(dz) and n0 == 0.0 and n1 == 0.0:
            res['sin_suelo'] += nos
            continue
        p['pts'] = [[round(float(x), 1) for x in q] for q in Q]
        md, mz = float(np.max(np.abs(sh))), float(np.max(np.abs(dz)))
        res['ajustadas'] += 1; res['desplazadas'] += md >= 5.0; res['recotadas'] += mz > 0
        res['max_despl_cm'] = max(res['max_despl_cm'], md); res['max_cota_cm'] = max(res['max_cota_cm'], mz)
        res['sin_suelo'] += nos
        res['con_marcas'] += int(np.sum(~np.isnan(desc)))
        if md >= 30.0 or mz >= 15.0:
            res['detalle'].append((p['id'], round(md), round(mz)))
            if notas is not None:
                notas.append(f"firme: {p['id']} desplazado hasta {md:.0f} cm, cota hasta {mz:.0f} cm")

    # 3) comprobacion: los puntos de union siguen juntos
    hueco = 0.0
    for p in doc['piezas']:
        for q in p.get('next') or []:
            if q in por_id and p['id'] in info and q in info:
                a = np.array(p['pts'][-1][:2]); b = np.array(por_id[q]['pts'][0][:2])
                a0 = info[p['id']]['P'][-1, :2]; b0 = info[q]['P'][0, :2]
                hueco = max(hueco, float(np.hypot(*(b - a))) - float(np.hypot(*(b0 - a0))))
    res['max_hueco_nuevo_cm'] = round(hueco, 1)
    res['detalle'].sort(key=lambda x: -max(x[1], x[2]))
    return res
