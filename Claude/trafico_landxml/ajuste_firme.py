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
Los desplazamientos se suavizan a lo largo del carril y se anulan en los extremos (los enlaces con las piezas vecinas
no se mueven). Las muestras deben tomarse sobre la red SIN ajustar (a_ue(red, firme=False)).
"""
import gzip, json, math, os
import numpy as np

AQUI = os.path.dirname(os.path.abspath(__file__))
MUESTRAS = os.path.join(AQUI, 'firme_muestras.json.gz')
SALTO_BORDE_CM = 4.0
HOLGURA_CM = 110.0          # medio coche (~90 cm) + margen
HOLGURA_CAIDA_CM = 150.0    # junto a una caida de mas de CAIDA_CM
CAIDA_CM = 15.0
VECINO_MIN_CM = 300.0       # distancia minima al carril vecino tras desplazar
HUECO_JUNTA_CM = 75.0       # junta sin suelo que aun cuenta como escalon si detras hay suelo a otra altura
DESPL_MAX_CM = 150.0
COTA_MIN_CM = 5.0
LARGO_MIN_CM = 2000.0
LARGO_DESPL_CM = 4000.0     # mas cortas: solo cota (no hay sitio para rampas suaves)
EXTREMO_CM = 600.0
PENDIENTE_LAT = 0.02        # cm de desplazamiento (o de cota) por cm recorrido
REDONDEO_EST = 9            # media movil final (estaciones de 2 m)


def cargar(path=MUESTRAS):
    if not os.path.exists(path):
        return None
    with gzip.open(path, 'rt', encoding='utf-8') as f:
        return json.load(f)


def _estacion(fila, paso, lat_max):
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


def _suavizar(v, w=5):
    v = np.asarray(v, float)
    if len(v) < 3:
        return v
    r = w // 2
    med = np.array([np.median(v[max(0, i - r):i + r + 1]) for i in range(len(v))])
    return np.array([med[max(0, i - r):i + r + 1].mean() for i in range(len(v))])


def _rampa(v, ss, L, envolvente=True):
    """Cambios suaves a lo largo del carril: como mucho PENDIENTE_LAT cm por cm recorrido, y 0 en los EXTREMO_CM de
    cada punta (los enlaces con las piezas vecinas no se mueven). Con envolvente, el valor necesario se alcanza entero
    donde hace falta y se empieza a mover antes (en la curva del Eje36D_M0 un desplazamiento de 0 a 62 cm en 25 m dejo
    el radio en 53 m y los coches se salian)."""
    v = np.asarray(v, float)
    d = np.abs(ss[:, None] - ss[None, :]) * PENDIENTE_LAT
    if envolvente:
        pos = np.max(np.maximum(v, 0.0)[None, :] - d, axis=1).clip(min=0.0)
        neg = np.min(np.minimum(v, 0.0)[None, :] + d, axis=1).clip(max=0.0)
        v = pos + neg
    tope = PENDIENTE_LAT * np.maximum(0.0, np.minimum(ss, L - ss) - EXTREMO_CM)
    v = np.clip(v, -tope, tope)
    # redondear las esquinas de las rampas (cada cambio brusco de pendiente es una curva cerrada)
    r = REDONDEO_EST // 2
    v = np.array([v[max(0, i - r):i + r + 1].mean() for i in range(len(v))])
    return np.clip(v, -tope, tope)


def ajustar(doc, muestras=None, notas=None):
    """Mueve los puntos de doc['piezas'] (UE, cm). Devuelve un resumen."""
    m = muestras if muestras is not None else cargar()
    if m is None:
        return {'ajustadas': 0, 'motivo': 'sin muestras'}
    paso, lat_max = m['paso_lat'], m['lat_max']
    por_id = {p['id']: p for p in doc['piezas']}
    res = {'ajustadas': 0, 'desplazadas': 0, 'recotadas': 0, 'max_despl_cm': 0.0, 'max_cota_cm': 0.0, 'sin_suelo': 0,
           'detalle': []}
    for p in doc['piezas']:
        mp = m['piezas'].get(p['id'])
        if mp is None or p.get('role') == 'ring' or len(p['pts']) < 2:
            continue
        P = np.array(p['pts'], float)
        acum = np.r_[0, np.cumsum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])))]
        L = acum[-1]
        if L < LARGO_MIN_CM or abs(L - mp['largo']) > 200.0:
            continue                                    # corta, o la pieza ha cambiado desde el muestreo
        ss = np.array([e[0] for e in mp['est']]); sh = []; dz = []; nos = 0
        for _, fila in mp['est']:
            a, b, sin = _estacion(fila, paso, lat_max)
            sh.append(a); dz.append(0.0 if b is None else float(b)); nos += sin
        sh = _suavizar(sh, 3)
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
        sh = limitar(_rampa(limitar(sh), ss, L)) if L >= LARGO_DESPL_CM else np.zeros_like(sh)
        dz = _rampa(_suavizar(dz), ss, L, envolvente=False)
        if np.max(np.abs(dz)) < COTA_MIN_CM:
            dz[:] = 0.0
        if np.max(np.abs(sh)) < 5.0 and not np.any(dz):
            res['sin_suelo'] += nos
            continue
        shp = np.interp(acum, ss, sh); dzp = np.interp(acum, ss, dz)
        Q = P.copy()
        for i in range(len(P)):
            a, b = P[max(0, i - 1)], P[min(len(P) - 1, i + 1)]
            dx, dy = b[0] - a[0], b[1] - a[1]; n = math.hypot(dx, dy) or 1.0; dx, dy = dx / n, dy / n
            Q[i, 0] = P[i, 0] - dy * shp[i]; Q[i, 1] = P[i, 1] + dx * shp[i]; Q[i, 2] = P[i, 2] + dzp[i]
        p['pts'] = [[round(float(x), 1) for x in q] for q in Q]
        md, mz = float(np.max(np.abs(sh))), float(np.max(np.abs(dz)))
        res['ajustadas'] += 1; res['desplazadas'] += md >= 5.0; res['recotadas'] += mz > 0
        res['max_despl_cm'] = max(res['max_despl_cm'], md); res['max_cota_cm'] = max(res['max_cota_cm'], mz)
        res['sin_suelo'] += nos
        if md >= 30.0 or mz >= 15.0:
            res['detalle'].append((p['id'], round(md), round(mz)))
            if notas is not None:
                notas.append(f"firme: {p['id']} desplazado hasta {md:.0f} cm, cota hasta {mz:.0f} cm")
    res['detalle'].sort(key=lambda x: -max(x[1], x[2]))
    return res
