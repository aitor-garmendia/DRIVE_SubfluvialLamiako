"""Huecos del firme del mapa de pruebas bajo los carriles -> huecos_sinrenderdoc.json.

Las pruebas headless usan DRIVE_Subfluvial_SinRenderDoc (Main sin la fotogrametria). Ahi faltan trozos de calzada
que en Main supuestamente cubre la fotogrametria: Eje122D_M0 entero, Eje35D_M0 bajo la estructura, el arranque del
Eje81 (los coches nacen con media calzada en el vacio y trompean), Eje82D_M2 y Eje32D_M1b. Los incidentes ahi no son
fallos de la red de trafico y las pruebas los cuentan aparte (comparar_pruebas.py).

Un hueco es una estacion del muestreo del firme (firme_muestras.json.gz, cada 2 m) en la que alguna muestra a menos de
HUECO_LAT_CM del eje del carril no encontro suelo. Se calcula sobre la red SIN ajustar (la del muestreo).
Uso: python huecos_firme.py
"""
import json, os
import numpy as np

AQUI = os.path.dirname(os.path.abspath(__file__))
SALIDA = os.path.join(AQUI, 'huecos_sinrenderdoc.json')
HUECO_LAT_CM = 100.0
HUECO_SEGUIDO_M = 4.0


def huecos(doc, m):
    paso, lat_max = m['paso_lat'], m['lat_max']
    out = []
    for p in doc['piezas']:
        mp = m['piezas'].get(p['id'])
        if mp is None or p.get('role') == 'ring' or len(p['pts']) < 2:
            continue
        P = np.array(p['pts'], float); ac = np.r_[0, np.cumsum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])))]
        if abs(ac[-1] - mp['largo']) > 200.0:
            continue
        for s_, fila in mp['est']:
            c = len(fila) // 2; k = int(HUECO_LAT_CM / paso)
            if all(v is not None for v in fila[c - k:c + k + 1]):
                continue
            x, y = (float(np.interp(s_, ac, P[:, cc])) for cc in range(2))
            out.append([p['id'], round(s_ / 100.0, 1), round(x), round(y)])
    # una estacion suelta es una junta estrecha (bocas del tunel, enlaces): los coches la pasan; solo cuentan los huecos
    # con otra estacion sin suelo de la misma pieza a menos de HUECO_SEGUIDO_M
    return [h for h in out if any(o is not h and o[0] == h[0] and abs(o[1] - h[1]) <= HUECO_SEGUIDO_M for o in out)]


if __name__ == '__main__':
    import ajuste_firme as AF, red_marcas as RM
    m = AF.cargar()
    h = huecos(RM.a_ue(RM.generar(), firme=False), m)
    json.dump({'mapa': m.get('mapa'), 'columnas': 'pieza s_m x_ue y_ue', 'huecos': h}, open(SALIDA, 'w', encoding='utf-8'),
              ensure_ascii=False)
    import collections
    print(len(h), 'estaciones con hueco:', collections.Counter(x[0] for x in h).most_common())
