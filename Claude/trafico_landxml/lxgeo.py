"""Lectura de LandXML (Istram): ejes en planta (E,N), rasante y secciones."""
import math, xml.etree.ElementTree as ET
NS = '{http://www.landxml.org/schema/LandXML-1.2}'

def load(path):
    raw = open(path, 'rb').read().decode('latin-1')
    return ET.fromstring(raw.split('?>', 1)[1])

def _pt(el):  # Istram: "N E"
    n, e = map(float, el.text.split()[:2]); return (e, n)

def _ang(v): return math.atan2(v[1], v[0])

def sample_plan(al, step=1.0):
    """Devuelve lista de (sta, E, N, heading) cada ~step m."""
    out = []
    for g in al.find(NS + 'CoordGeom'):
        tag = g.tag.replace(NS, ''); L = float(g.get('length')); s0 = float(g.get('staStart'))
        S = _pt(g.find(NS + 'Start')); E = _pt(g.find(NS + 'End'))
        n = max(2, int(math.ceil(L / step)) + 1)
        pts = []
        if tag == 'Line':
            h = _ang((E[0] - S[0], E[1] - S[1]))
            for i in range(n):
                t = i / (n - 1); pts.append((s0 + t * L, S[0] + t * (E[0] - S[0]), S[1] + t * (E[1] - S[1]), h))
        elif tag == 'Curve':
            # De Start a End alrededor de Center, con el radio pasando de |S-C| a |E-C|: algunas curvas de Istram no
            # cierran (Eje65 PK 222,7: radio 695 y End a 687 m del centro) y con R y L/R el eje saltaba 8 m al final.
            C = _pt(g.find(NS + 'Center')); R = float(g.get('radius'))
            a0 = _ang((S[0] - C[0], S[1] - C[1])); a1 = _ang((E[0] - C[0], E[1] - C[1]))
            sg = 1 if g.get('rot') == 'ccw' else -1
            sw = sg * ((sg * (a1 - a0)) % (2 * math.pi))
            if abs(sw) < 1e-9 or abs(abs(sw) * R - L) > max(1.0, 0.2 * L):
                sw = sg * L / R          # extremos que no cuadran con la longitud: como antes
            r0 = math.hypot(S[0] - C[0], S[1] - C[1]); r1 = math.hypot(E[0] - C[0], E[1] - C[1])
            for i in range(n):
                t = i / (n - 1); a = a0 + sw * t; r = r0 + (r1 - r0) * t
                pts.append((s0 + t * L, C[0] + r * math.cos(a), C[1] + r * math.sin(a), a + (math.pi / 2 if sw > 0 else -math.pi / 2)))
        elif tag == 'Spiral':
            PI = _pt(g.find(NS + 'PI'))
            h0 = _ang((PI[0] - S[0], PI[1] - S[1]))
            rs = g.get('radiusStart'); re_ = g.get('radiusEnd')
            k0 = 0.0 if rs == 'INF' else 1.0 / float(rs); k1 = 0.0 if re_ == 'INF' else 1.0 / float(re_)
            sg = 1 if g.get('rot') == 'ccw' else -1
            m = max(200, n * 4); ds = L / m; x, y, h = S[0], S[1], h0; raw = [(0.0, x, y, h)]
            for i in range(m):
                sm = (i + 0.5) * ds; k = sg * (k0 + (k1 - k0) * sm / L)
                hm = h + k * ds / 2; x += math.cos(hm) * ds; y += math.sin(hm) * ds; h += k * ds
                raw.append(((i + 1) * ds, x, y, h))
            ex, ey = E[0] - x, E[1] - y  # reparto del pequeño error de integracion
            for i in range(n):
                j = round(i / (n - 1) * m); s, px, py, ph = raw[j]; t = s / L
                pts.append((s0 + s, px + ex * t, py + ey * t, ph))
        else:
            continue
        if out and pts: pts = pts[1:]
        out.extend(pts)
    return out

def profile(al):
    pa = al.find(NS + 'Profile/' + NS + 'ProfAlign')
    if pa is None: return lambda s: 0.0
    P = []
    for e in pa:
        tag = e.tag.replace(NS, ''); s, z = map(float, e.text.split()[:2])
        P.append((s, z, float(e.get('length', 0)) if tag in ('ParaCurve', 'CircCurve') else 0.0))
    def z_at(s):
        if s <= P[0][0]:
            g = (P[1][1] - P[0][1]) / (P[1][0] - P[0][0]); return P[0][1] + g * (s - P[0][0])
        for i in range(1, len(P) - 1):
            si, zi, Li = P[i]
            g1 = (zi - P[i - 1][1]) / (si - P[i - 1][0]); g2 = (P[i + 1][1] - zi) / (P[i + 1][0] - si)
            if Li > 0 and si - Li / 2 <= s <= si + Li / 2:
                d = s - (si - Li / 2); return zi - g1 * Li / 2 + g1 * d + (g2 - g1) / (2 * Li) * d * d
        for i in range(len(P) - 1):
            if P[i][0] <= s <= P[i + 1][0] or i == len(P) - 2:
                g = (P[i + 1][1] - P[i][1]) / (P[i + 1][0] - P[i][0]); return P[i][1] + g * (s - P[i][0])
    return z_at

def sections(al):
    """[(sta, [(offset, z, code)])] de la superficie Rasante."""
    cs = al.find(NS + 'CrossSects'); out = []
    if cs is None: return out
    for c in cs.findall(NS + 'CrossSect'):
        for su in c.findall(NS + 'CrossSectSurf'):
            v = list(map(float, su.find(NS + 'PntList2D').text.split()))
            f = su.find(NS + 'Feature'); codes = [x.split(':')[0] for x in f.text.split(',')] if f is not None and f.text else []
            pts = [(v[i], v[i + 1], codes[i // 2] if i // 2 < len(codes) else '') for i in range(0, len(v), 2)]
            out.append((float(c.get('sta')), pts))
    return out
