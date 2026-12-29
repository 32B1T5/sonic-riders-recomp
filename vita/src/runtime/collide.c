/* A race's heaviest sums, native (vita/hle.txt): lines against the track's triangles, pairs of objects, bending the models. The same operations
 * and roundings as the game's code, bit for bit: a bit off would change a race. SR_MOVIECHECK=1 runs both and compares. */
#include <math.h>
#include "runtime.h"
#define NCHK 3
#include "hle_check.h"

typedef struct { float x, y, z; } V3;
static inline float ldf(uint32_t ea) { return u32_as_f32(ld32k(ea)); }
static inline void stf(uint32_t ea, float f) { st32k(ea, f32_as_u32(f)); }
static inline V3 ldv(uint32_t ea) { return (V3){ldf(ea), ldf(ea + 4), ldf(ea + 8)}; }
static inline void stv(uint32_t ea, V3 v) { stf(ea, v.x), stf(ea + 4, v.y), stf(ea + 8, v.z); }
static inline V3 sub(V3 a, V3 b) { return (V3){a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline float madd(float a, float b, float c) { return (float)((double)a * b + c); }  /* fmadds: the product is not rounded */
static inline float msub(float a, float b, float c) { return (float)((double)a * b - c); }
static inline float dot(V3 a, V3 b) { return madd(a.z, b.z, madd(a.x, b.x, a.y * b.y)); }
static inline V3 cross(V3 a, V3 b) {  /* 8004D00C */
    return (V3){msub(a.y, b.z, b.y * a.z), -msub(a.x, b.z, b.x * a.z), -msub(a.y, b.x, b.y * a.x)};
}
static V3 unit(Cpu* c, V3 v) {  /* 8004CF6C: an estimate and one Newton step */
    float half = ldf(c->r[2] - 0x77C0), three = ldf(c->r[2] - 0x77BC), n = madd(v.z, v.z, v.x * v.x) + v.y * v.y;
    double e = ppc_frsqrte(n);
    float k = (float)-((double)(float)(e * round25(e)) * n - three) * (float)(e * half);
    return (V3){v.x * k, v.y * k, v.z * k};
}
static float root(Cpu* c, float n) {
    float half = ldf(c->r[2] - 0x77C0), three = ldf(c->r[2] - 0x77BC);
    if (n == 0) return n;
    double e = ppc_frsqrte(n);
    return n * ((float)-((double)(float)(e * round25(e)) * n - three) * (float)(e * half));
}
/* on the inner side of the edge a-b, both seen from the point */
static inline int inside(V3 a, V3 b, V3 n, float eps, float zero) {
    V3 q = cross(a, b);
    return !(fabsf(q.z) + (fabsf(q.x) + fabsf(q.y)) > eps) || !(zero <= dot(q, n));
}

/* 8184EDC0. r3: the line's ends; r4: + 4 how many groups, from + 8 on 0x30 bytes each: centre, radius squared, + 0x10 the strips (byte seen,
 * byte turn, u16 triangles), + 0x14, + 0x18, + 0x1C the vertices, + 0x20 the normals, + 0x24 how many strips, + 0x25 the ground; r5: 1 = only the
 * groups seen by the call before; r6: the nearest hit (point, normal's address, u16 flags, + 0x14, + 0x18, u16 ground, + 0x20 how far along) */
static void track_hit(Cpu* c) {
    const uint32_t again = c->r[5], out = c->r[6], model = c->r[4], k = 0x819C4B80u;
    const V3 A = ldv(c->r[3]), B = ldv(c->r[3] + 12), d = sub(B, A);
    const float zero = ldf(k + 0x34), one = ldf(k + 0x30), eps = ldf(k + 0x38);
    float best = ldf(k + 0x58);
    undo(out, 0x24);
    st16k(out + 0x10, 0);
    uint32_t groups = ld16k(model + 4), g = model + 8;
    do {
        uint32_t strip = ld32k(g + 0x10);
        if (again) {
            if (!(ld8k(strip) & 1)) goto next;
        } else {
            V3 m = ldv(g), a = sub(A, m), b;
            float r = ldf(g + 0xC);
            if (!(dot(a, a) <= r) && (b = sub(B, m), !(dot(b, b) <= r))) { st8k(strip, 0); wrote(strip, 1); goto next; }
            st8k(strip, ld8k(strip) | 1);
            wrote(strip, 1);
        }
        uint32_t v = ld32k(g + 0x1C), n = ld32k(g + 0x20), strips = ld8k(g + 0x24);
        do {
            uint32_t turn = ld8k(strip + 1), odd = 0, left = ld16k(strip + 2), step = 12 + (turn ^ 1) * 24;
            do {
                V3 N = ldv(n);
                float into = dot(d, N);
                if (!(zero <= into)) {
                    V3 v0 = ldv(v);
                    float h = dot(sub(A, v0), N), t;
                    if (!(h <= zero) && (t = -(h / into), !(t > one || t < zero || best <= t))) {
                        V3 P = {madd(d.x, t, A.x), madd(d.y, t, A.y), madd(d.z, t, A.z)};
                        V3 p0 = sub(v0, P), p1 = sub(ldv(v + (2 - odd) * 12), P), p2 = sub(ldv(v + 12 + odd * 12), P);
                        if (inside(p0, p1, N, eps, zero) && inside(p1, p2, N, eps, zero) && inside(p2, p0, N, eps, zero)) {
                            best = t;
                            stv(out, P);
                            st32k(out + 0xC, n);
                            st16k(out + 0x10, ld16k(out + 0x10) | 4);
                            st32k(out + 0x14, ld32k(g + 0x14)), st32k(out + 0x18, ld32k(g + 0x18));
                            st16k(out + 0x1C, ld8k(g + 0x25));
                            stf(out + 0x20, t);
                        }
                    }
                }
                v += step, odd ^= turn, n += 12;
                if (--left) PPC_LOOP();
            } while (left);
            strip += 4, v += turn * 24;
            if (--strips) PPC_LOOP();
        } while (strips);
    next:
        g += 0x30;
        if (--groups) PPC_LOOP();
    } while (groups);
    wrote(out, 0x24);
}

/* 818BFF54: the line A, A + d against one triangle. N: its normal; not made a unit yet (*raw) when the signs alone tell that the line misses it, as
 * for most. They are the game's signs: a sum has to be 40 times its largest rounding error away from zero, else the game's own way decides. */
static int triangle(Cpu* c, V3 v0, V3 v1, V3 v2, V3 A, V3 d, uint32_t out, uint32_t place, V3* normal, int* raw) {
    const uint32_t k = 0x819CB600u;
    const float zero = ldf(k + 0x130), one = ldf(k + 0x138), eps = ldf(k + 0x158);
    V3 N = cross(sub(v2, v0), sub(v1, v0)), a = sub(A, v0);
    float nn = dot(N, N);
    *normal = N, *raw = 0;
    if (!(nn > zero)) return 0;
    if (zero == 0 && nn > 1e-12f) {
        float into = dot(d, N), h = dot(a, N), einto = 1e-5f * (fabsf(d.x * N.x) + fabsf(d.y * N.y) + fabsf(d.z * N.z)),
              eh = 1e-5f * (fabsf(a.x * N.x) + fabsf(a.y * N.y) + fabsf(a.z * N.z));
        if (into > einto || h < -eh || (into < -einto && h > eh && h + one * into > eh + one * einto)) { *raw = 1; return 0; }
    }
    *normal = N = unit(c, N);
    float into = dot(d, N), h, t;
    if (zero <= into || (h = dot(a, N)) <= zero || (t = -(h / into), t > one || t < zero)) return 0;
    V3 P = {madd(d.x, t, A.x), madd(d.y, t, A.y), madd(d.z, t, A.z)};
    V3 p0 = sub(v0, P), p1 = sub(v1, P), p2 = sub(v2, P);
    if (!inside(p0, p1, N, eps, zero) || !inside(p1, p2, N, eps, zero) || !inside(p2, p0, N, eps, zero)) return 0;
    float s = ldf(k + 0x134);
    stv(out, P);
    *normal = (V3){N.x * s, N.y * s, N.z * s};
    st32k(out + 0xC, place);
    st16k(out + 0x10, ld16k(out + 0x10) | 4);
    st16k(out + 0x14, 0x18);
    return 1;
}
/* A racer's wake: a strip in a ring of rows (+ 0x54 points a row, + 0x58 rows, + 0x4C the first, + 0x44 points of 0x48 bytes, + 0x48 rows of 0x2C,
 * + 0x26 in use), two for each racer. Is there one that can be used? */
static uint32_t wake(uint32_t racer, uint32_t which) {
    uint32_t w = ld32k(ld32k(ld32k(0x81A170A8u) + racer * 4) + 0xC) + which * 0x158, state = ld8k(w + 0x150);
    return ld32k(w + 0x40) && ld8k(w + 0x151) && state && state != 3 ? w : 0;
}
static inline int row_used(uint32_t w, uint32_t row) { return ld8k(ld32k(w + 0x48) + row * 0x2C + 0x26); }

/* 818BFB44: a racer's path against the wake they follow. r3: the line's ends, r4: the racer, r5: the hit, r6: 1 = the other way round */
void f_8003505C(Cpu* c);
static void wake_hit(Cpu* c) {
    const uint32_t line = c->r[3], pl = c->r[4], out = c->r[5], racer = ld32k(pl + 0xE90), which = ld32k(pl + 0xE94), place = 0x81A86E8Cu + ld8k(pl + 0x1029) * 12;
    undo(line, 24), undo(out, 0x16), undo(pl + 0x103D, 2), undo(pl + 0xF98, 8), undo(pl + 0xF28, 8), undo(place, 12);
    if (c->r[6] & 0xFF) { V3 A = ldv(line), B = ldv(line + 12); stv(line, B), stv(line + 12, A); }
    wrote(line, 24);
    st16k(out + 0x10, 0);
    const uint32_t w = wake(racer, which);
    if (!w) { wrote(out, 0x16); return; }
    c->f[1].ps0 = c->f[1].ps1 = ldf(0x819CB748u) * ldf(0x819C5260u + (ld32k(0x8021B8C8u) + (ld32k(0x8021B8C0u) == racer ? 4 : 0)) * 16);
    f_8003505C(c);
    if (ld32k(w + 0x5C) < c->r[3]) { wrote(out, 0x16); return; }
    const uint32_t width = ld32k(w + 0x54), rows = ld32k(w + 0x58), first = ld32k(w + 0x4C), points = ld32k(w + 0x44), mid = ld32k(pl + 0xE9C);
    const float least = ldf(0x819CB74Cu);
    st8k(pl + 0x103E, (uint8_t)which), st8k(pl + 0x103D, (uint8_t)racer);
    st32k(pl + 0xF98, (int32_t)(mid - 6) < 0 ? 0 : mid - 6);
    st32k(pl + 0xF9C, (int32_t)(mid + 5) < (int32_t)rows ? mid + 5 : rows - 1);
    const V3 A = ldv(line), d = sub(ldv(line + 12), A);
    V3 N = {0};
    int hit = 0, any = 0, raw = 0;
    for (uint32_t i = ld32k(pl + 0xF98); i < ld32k(pl + 0xF9C) && !hit; i++) {
        if (i >= rows - 2) continue;
        uint32_t row = first + i, next = row + 1;
        if (next >= rows) { next -= rows; if (row >= rows) row -= rows; }
        if (!row_used(w, row) || !row_used(w, next)) continue;
        for (uint32_t k = 0; k < width - 1 && !hit; k++) {
            uint32_t p = points + (k + width * row) * 0x48, q = points + (row == rows - 1 ? k : k + width * (row + 1)) * 0x48;
            if (ldf(p + 0x3C) <= least || ldf(q + 0x3C) <= least) continue;
            V3 v0 = ldv(p), v1 = ldv(p + 0x48), v2 = ldv(q);
            any = 1;
            hit = triangle(c, v0, v1, v2, A, d, out, place, &N, &raw) || triangle(c, v2, v1, ldv(q + 0x48), A, d, out, place, &N, &raw);
            if (hit) stf(pl + 0xF28, (float)k), stf(pl + 0xF2C, (float)row);
            PPC_LOOP();
        }
    }
    if (any) stv(place, raw ? unit(c, N) : N);  /* the game leaves the last triangle's there */
    wrote(place, 12), wrote(out, 0x16), wrote(pl + 0x103D, 2), wrote(pl + 0xF98, 8), wrote(pl + 0xF28, 8);
}

/* 818BF74C: the nearest point of the middle of every other racer's wakes. r3: the racer, r4: the place, r5: per racer the wake (+ 0x18 whose, + 0x1C which,
 * + 0x20 the row, + 0x24 its number from the first, + 0x2C how far), r6: how many racers */
void hle_nearest_wake(Cpu* c) {
    const uint32_t me = ld8k(c->r[3] + 0x1029), racers = c->r[6], half = (ld32k(0x81A0E6D0u) - 1) >> 1;
    const V3 at = ldv(c->r[4]);
    const float none = ldf(0x819CB734u);
    const uint32_t zero = ld32k(0x819CB730u), nonebits = ld32k(0x819CB734u);
    uint32_t e = c->r[5], found = 0;
    for (uint32_t i = 0; i < racers; i++) {
        uint32_t o = e + i * 0x30;
        for (int j = 0; j < 0x18; j += 4) st32k(o + j, zero);
        st32k(o + 0x18, ~0u), st32k(o + 0x1C, 0), st32k(o + 0x20, 0), st32k(o + 0x24, 0), st8k(o + 0x28, 0xFF), st32k(o + 0x2C, nonebits);
    }
    for (uint32_t racer = 0; racer < racers; racer++, e += 0x30) {
        if (racer == me) continue;
        float best = none, bestn = 0;
        for (uint32_t which = 0; which < 2; which++) {
            uint32_t w = wake(racer, which), n = w ? ld32k(w + 0x5C) : 0;
            if (n < 3) continue;
            const uint32_t first = ld32k(w + 0x4C), rows = ld32k(w + 0x58), width = ld32k(w + 0x54), points = ld32k(w + 0x44);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t row = first + i;
                if (row >= rows) row -= rows;
                if (row_used(w, row)) {
                    V3 v = sub(ldv(points + (half + width * row) * 0x48), at);
                    float sum = madd(v.x, v.x, v.y * v.y) + v.z * v.z;
                    if (best == none || sum <= bestn * 1.0001f) {  /* clearly farther: no root needed */
                        float far = root(c, sum);
                        if (far < best || best == none) {
                            best = far, bestn = sum, found = 1;
                            st32k(e + 0x18, racer), st32k(e + 0x1C, which), st32k(e + 0x20, row), st32k(e + 0x24, i), stf(e + 0x2C, far);
                        }
                    }
                }
                PPC_LOOP();
            }
        }
    }
    c->r[3] = found;
}

/* 8184F404. The objects are a list (+ 0x168 the next one; the ones that look for others come first). Each step: every object moves its shape, forgets
 * what it touched, and then each looking one is tested against all after it that have its kind or kind 0x3F. The game walks the list again for
 * each looking object; here the kinds are read once into a table. */
#define MAXOBJ 1024
void f_8184F404_orig(Cpu* c);
void hle_memset(Cpu* c);
static void touched(uint32_t o, uint32_t point, float dist, uint32_t other) {
    uint32_t n = ld32k(o + 0x160), e = o + 0x98 + n * 20;
    if (n == 10) return;
    for (int i = 0; i < 12; i += 4) st32k(e + i, ld32k(point + i));
    stf(e + 0xC, dist), st32k(e + 0x10, other);
    st32k(o + 0x88, ld32k(o + 0x88) | 2);
    st32k(o + 0x160, n + 1);
}
static inline uint32_t kind(uint32_t o) { return ld32k(o + 0x88) & 1 ? ld8k(ld32k(o + 0x8C) + 0x18) : 0x100; }
void hle_object_pairs(Cpu* c) {
    static uint32_t obj[MAXOBJ];
    static uint16_t kinds[MAXOBJ];
    const uint32_t head = ld32k(0x81A17008u), sp = c->r[1], lr = c->lr;
    uint32_t n = 0, o;
    if (!head) return;
    for (o = ld32k(head + 0x168); o; o = ld32k(o + 0x168))
        if (n++ == MAXOBJ - 1 || (ld32k(o + 0x88) & 8)) { f_8184F404_orig(c); return; }  /* a new order in the list: rare */
    if (ld32k(0x8021BB88u)) { f_8184F404_orig(c); return; }
    c->r[1] = sp - 0x30;
    st32k(c->r[1], sp);
    for (o = ld32k(head + 0x168); o; o = ld32k(o + 0x168)) {
        uint32_t fn = ld32k(o + 0x90);
        if (fn) c->r[3] = o, c->r[4] = o + 0x30, c->r[5] = ld32k(o + 0x16C), c->pc = fn, ppc_dispatch(c);
        st32k(o + 0x88, ld32k(o + 0x88) & ~6u);
        st32k(o + 0x44, 0), st32k(o + 0x40, 0), st32k(o + 0x3C, 0);
        c->r[3] = o + 0x98, c->r[4] = 0, c->r[5] = 0xC8, hle_memset(c);
        st32k(o + 0x160, 0);
        PPC_LOOP();
    }
    n = 0;
    for (o = ld32k(head + 0x168); o && n < MAXOBJ; o = ld32k(o + 0x168)) obj[n] = o, kinds[n++] = (uint16_t)kind(o);
    for (uint32_t i = 0; i < n && (ld32k(obj[i] + 0x54) & 4); i++) {
        const uint32_t a = obj[i], mine = kinds[i];
        for (uint32_t j = i + 1; mine != 0x100 && j < n; j++) {
            const uint32_t b = obj[j];
            if (checking() && (kind(b) != kinds[j] || kind(a) != mine || ld32k(obj[j - 1] + 0x168) != b)) rt_log("[moviecheck] object_pairs: %08X changed", b);
            if (kinds[j] != mine && kinds[j] != 0x3F) continue;
            c->r[3] = a, c->r[4] = b, c->r[5] = sp - 0x1C, c->r[6] = sp - 0x28;
            c->pc = ld32k(0x819D98E0u + (ld32k(a + 0x50) | ld32k(b + 0x50)) * 4);
            ppc_dispatch(c);
            float dist = (float)c->f[1].ps0;
            if (dist < ldf(0x819C4C64u)) touched(a, sp - 0x1C, dist, b), touched(b, sp - 0x28, dist, a);
        }
        PPC_LOOP();
        uint32_t f = ld32k(a + 0x54);
        if (f & 0x10) st32k(a + 0x54, f & ~0x10u), st32k(a + 0x5C, ld32k(0x819C4C68u));
    }
    c->r[1] = sp, c->lr = lr;
}

/* 8005E77C: a model bent by its bones. r3, r4: where the new places' and normals' addresses go; r5: + 2 how many, + 4 the places, + 0xA how many
 * normals, + 0xC the normals (3 bytes each), + 0x2C per vertex two bones and the first one's share (/ 16384); r6: the bones, 3x4 floats each */
void f_800630F4(Cpu* c);
void f_8000B524(Cpu* c);
void f_80009804(Cpu* c);
static void bend(Cpu* c) {
    const uint32_t pout = c->r[3], nout = c->r[4], d = c->r[5], bones = c->r[6], n = ld16k(d + 2), bytes = n * 12, nbytes = ld16k(d + 0xA) * 3;
    undo(c->r[13] - 0x7728, 4), undo(c->r[13] - 0x7730, 4), undo(pout, 4), undo(nout, 4);
    c->gqr[6] = 0x06060606, c->gqr[7] = 0x0E050E05;
    c->r[3] = pout, c->r[4] = bytes, f_800630F4(c);
    c->r[3] = nout, c->r[4] = nbytes, f_800630F4(c);
    const uint32_t to = ld32k(pout), nto = ld32k(nout), from = ld32k(d + 4), nfrom = ld32k(d + 0xC), bone = ld32k(d + 0x2C);
    const float one = ldf(c->r[2] - 0x7698), least = ldf(c->r[2] - 0x7694);
    double m[12];
    uint32_t last = ~0u;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w = ld32k(bone + i * 4), p = from + i * 12, q = nfrom + i * 3;
        if (w != last) {
            uint32_t a = bones + (w >> 24) * 0x30, b = bones + (w >> 16 & 0xFF) * 0x30;
            float s = (float)(w & 0xFFFF) * (1 / 16384.0f), t = one - s;
            for (int k = 0; k < 12; k++) m[k] = t < least ? ldf(a + k * 4) : madd(ldf(a + k * 4), s, ldf(b + k * 4) * t);
            last = w;
        }
        double x = ldf(p), y = ldf(p + 4), z = ldf(p + 8);
        double nx = (int8_t)ld8k(q) * (1 / 64.0), ny = (int8_t)ld8k(q + 1) * (1 / 64.0), nz = (int8_t)ld8k(q + 2) * (1 / 64.0);
        for (int k = 0; k < 3; k++) {
            const double* r = m + k * 4;
            stf(to + i * 12 + k * 4, (float)r[3] + (float)(r[2] * z + (float)(r[0] * x + (float)(r[1] * y))));
            st8k(nto + i * 3 + k, (uint8_t)psq_quant((float)(r[2] * nz + (float)(r[0] * nx + (float)(r[1] * ny))), 6, 6));
        }
        PPC_LOOP();
    }
    wrote(to, bytes), wrote(nto, n * 3);
    c->r[3] = to, c->r[4] = bytes, f_8000B524(c);
    c->r[3] = nto, c->r[4] = nbytes, f_8000B524(c);
    f_80009804(c);
}

static float length(Cpu* c, V3 d) { return root(c, madd(d.x, d.x, d.y * d.y) + d.z * d.z); }
/* 8004D048: how far apart two points are */
void hle_distance(Cpu* c) { c->f[1].ps0 = c->f[1].ps1 = length(c, sub(ldv(c->r[3]), ldv(c->r[4]))); }

/* 818508A4: do two moving balls meet? r3 to r4 and r5 to r6: their paths, f1 and f3: their sizes, r10: options (8: they may start touching). Nearly
 * every pair passes wide of the other: that is told here, all else by the game's code. */
void f_818508A4_orig(Cpu* c);
void hle_balls_meet(Cpu* c) {
    if (!(c->r[10] & 0x10)) {
        V3 A = ldv(c->r[3]), C = ldv(c->r[5]), v = sub(sub(ldv(c->r[4]), A), sub(ldv(c->r[6]), C)), s = sub(A, C);
        float size = (float)(c->f[1].ps0 + c->f[3].ps0), vv = dot(v, v), sv = dot(s, v), gap = (float)-((double)size * size - (s.x * s.x + s.y * s.y + s.z * s.z));
        if ((vv == 0 || msub(sv, sv, vv * gap) < 0) && !(c->r[10] & 8 && root(c, madd(s.z, s.z, s.x * s.x) + s.y * s.y) <= size)) { c->r[3] = 0; return; }
    }
    f_818508A4_orig(c);
}

/* 800664FC: is a ball (r3: centre, size) within a stretch's size (r4: its two ends, size) of it? */
static inline int near_stretch(V3 p, float size, V3 a, V3 b, float width, float zero, float one) {
    V3 q = sub(p, a), d = sub(b, a);
    float t = dot(q, d) / dot(d, d), r = size + width, n;
    if (t < zero) n = dot(q, q);
    else if (t > one) { V3 e = sub(d, q); n = dot(e, e); }
    else { V3 e = {msub(t, d.x, q.x), msub(t, d.y, q.y), msub(t, d.z, q.z)}; n = dot(e, e); }
    return n <= r * r;
}
/* 8189E70C: which stretch of a path is nearest. r3: + 0x12 the stretch (+ 0x14: the one before), r4: the path (+ 8 points, + 0xC stretches of 0x30
 * bytes: two points' numbers, + 8 the width; + 0x20 how many), r5: the place */
void f_81854EC8(Cpu* c);
void hle_nearest_stretch(Cpu* c) {
    const uint32_t who = c->r[3], path = c->r[4], at = c->r[5], sp = c->r[1], lr = c->lr, was = ld16k(who + 0x12), points = ld32k(path + 8), list = ld32k(path + 0xC);
    const float size = ldf(0x819C7674u), zero = ldf(c->r[2] - 0x75F0), one = ldf(c->r[2] - 0x75EC);
    const V3 p = ldv(at);
    float best = ldf(0x8021BAA8u);
    int32_t i = (int32_t)ld32k(path + 0x20) - 1;
    c->r[1] = sp - 0x90;
    st32k(c->r[1], sp);
    do {
        uint32_t e = list + (uint32_t)i * 0x30, pa = points + ld16k(e) * 12, pb = points + ld16k(e + 2) * 12;
        V3 a = ldv(pa), b = ldv(pb);
        if (near_stretch(p, size, a, b, ldf(e + 8), zero, one)) {
            stv(sp - 0x50, a), stv(sp - 0x44, b);
            c->r[3] = at, c->r[4] = sp - 0x50, c->r[5] = 0, c->r[6] = sp - 0x88, f_81854EC8(c);
            float far = length(c, sub(ldv(sp - 0x88), p));
            if (far < best) {
                V3 q = sub(a, p), d = sub(b, a);
                float t = madd(-d.z, q.z, madd(-d.x, q.x, -d.y * q.y)) / dot(d, d);
                if (t <= ldf(0x819C7668u)) best = far, st16k(who + 0x12, (uint16_t)i);
            }
        }
        PPC_LOOP();
    } while (i-- > 0);
    c->r[1] = sp, c->lr = lr;
    if (was != ld16k(who + 0x12)) st16k(who + 0x14, (uint16_t)was);
}

void f_8005E77C_orig(Cpu* c);
void hle_bend(Cpu* c) { uint32_t lr = c->lr; run(c, bend, f_8005E77C_orig, 2, "bend"); c->lr = lr; }
void f_8184EDC0_orig(Cpu* c);
void f_818BFB44_orig(Cpu* c);
void hle_track_hit(Cpu* c) { g_ppc_cur_fn = 0x8184EDC0u; run(c, track_hit, f_8184EDC0_orig, 0, "track_hit"); }
void hle_wake_hit(Cpu* c) { g_ppc_cur_fn = 0x818BFB44u; uint32_t lr = c->lr; run(c, wake_hit, f_818BFB44_orig, 1, "wake_hit"); c->lr = lr; }
