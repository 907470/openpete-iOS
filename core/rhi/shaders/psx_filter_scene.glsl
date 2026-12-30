/* psx_filter_scene.glsl - the bilinear texel filter of a scene face that
 * carries a texel bound (openpete_scene_bound.h).
 *
 * Included by the filtered twins of psx_scene.frag and psx_scene_key.frag
 * (OP_SCENE_FILT) after u_vram and pc, and by the drop shadow's twin, which
 * packs its material and so defines OP_SF_PAGE, OP_SF_CLUT and OP_SF_BPP
 * first. A face without a bound takes the stage's own fetch of the one
 * nearest texel. A stage that draws walked terrain defines OP_SF_WALK: such a
 * face can have a scroll ring (op_sf_ring) and read its CLUT through the
 * per-pixel ladder (op_sf_lad).
 *
 * Texel k covers k to k + 1 and is centred at k + 0.5; the taps are the four
 * texels whose centres surround the coordinate. The nearest texel, which
 * alone decides coverage and alpha, is always one of them: the coordinate
 * lies in the triangle's UV hull, so it is not under -0.5, and op_texel's
 * snap moves it by at most OP_TEXEL_SNAP.
 *
 * A tap counts when the triangle draws its texel (the texel's square meets
 * the triangle's inside: no edge has the whole square on or past it, and the
 * square lies in the UV box), or when the texture continues across every edge
 * the texel's centre lies past and the texel lies in the joint UV box of the
 * triangle and the halves it runs on into round its corners: past the end of an open edge a
 * centre lies beyond that edge alone, over texels neither half draws. The
 * joint box is the triangle's, one texel wider on each side a bit marks
 * (OPENPETE_BOUND_PAST_SHIFT): no tap of a coordinate in the triangle lies
 * further out. A coordinate that rounding puts just outside the triangle has
 * the same taps; one more than half a texel outside would reach a column
 * further, which no box holds, so that tap is left out. The nearest texel
 * always counts, inside the boxes or not (on a rectangle not in every stage,
 * OP_SF_NEAR). The bound of a face that draws
 * from one picture is that picture's rectangle: a tap in it counts. A
 * transparent texel never does, and on a blended face neither does one of the
 * other STP class. The weights of the taps that count are divided by their
 * sum, so no texel the model does not draw there enters the colour.
 *
 * An opaque face keeps the nearest texel's silhouette, which depth, key and
 * rank read. A blended one writes none of them: its drawn class and its
 * coverage are ter_cover's (terrain_cover.glsl), over the taps the bound
 * keeps.
 *
 * A walked terrain tile's bound is the rectangle of its art, which is the rule
 * the retained terrain takes without a neighbour table: there a tap past the
 * tile reads the edge texel, here it is left out, and since the weights are a
 * product of one per axis, dividing by the rest gives the same mean. */
#ifndef OPENPETE_PSX_FILTER_SCENE_GLSL
#define OPENPETE_PSX_FILTER_SCENE_GLSL

/* The coverage of a blended fragment; the terrain's own switch stays off. */
#define OP_TER_COVER_OFF
#include "terrain_cover.glsl"
#include "psx_filter_mix.glsl"

/* The draw's texture page and CLUT origins and its texel depth. */
#ifndef OP_SF_PAGE
#define OP_SF_PAGE ivec2(pc.tpage_x, pc.tpage_y)
#define OP_SF_CLUT ivec2(pc.clut_x, pc.clut_y)
#define OP_SF_BPP pc.bpp
#endif

/* The filter constant of a scene stage (RHI_SPEC_TEX_FILTER, rhi.h). The
 * filter is an RHI_TEX_FILTER_* value: 0 nearest, 7 the bounded taps; above it
 * the forms below.
 * The blend is the pipeline's: 0 opaque, 1 one that reads the source's alpha
 * (PSX ABR 0), 2 one whose source factor is constant. */
layout(constant_id = 31) const int OP_SCENE_FILTER_WORD = 0;
const int OP_SCENE_FILTER = OP_SCENE_FILTER_WORD & 255;
const int OP_SCENE_BLEND = OP_SCENE_FILTER_WORD >> 8;
const int OP_SF_FREE = 8;       /* no bound */
const int OP_SF_CLEAR = 9;      /* control: every mask bit clear */
const int OP_SF_DIAG = 10;      /* control: a quad's shared edge open without the side test */
const int OP_SF_PAINT = 11;     /* census: the filtered fragments painted */
const int OP_SF_REACH = 12;     /* control: the joint box not asked */
const int OP_SF_UNCOVERED = 13; /* control: nearest coverage on blended faces */
const int OP_SF_BEHIND = 14;    /* census: blended faces left out, the picture behind them */

layout(location = 11) flat in uvec2 vTf;

/* Whether this fragment's face is filtered. bpp 32 is a mod texture; lad the
 * per-pixel CLUT ladder, a terrain face's. */
bool op_sf_on(bool lad)
{
#ifdef OP_SF_WALK
    return OP_SCENE_FILTER != 0 && ((vTf.y >> 19) & 3u) != 0u && OP_SF_BPP != 32;
#else
    return OP_SCENE_FILTER != 0 && ((vTf.y >> 19) & 3u) != 0u && OP_SF_BPP != 32 && !lad;
#endif
}

#ifdef OP_SF_WALK
/* The fragment's position on the per-pixel CLUT ladder (op_hq_ladder_pos), 0
 * or more on it and negative off it; the stage sets it ahead of op_sf_shade. */
float op_sf_lad = -1.0;
#define OP_SF_LADDER(lad, lpos) op_sf_lad = (lad) ? (lpos) : -1.0

/* The mask the first tap's row wraps by: a scrolled tile's art repeats every
 * 32 or 64 rows from row 0 of its page, and its scroll moves the coordinate
 * over several copies. The second tap's row is then at most the ring's height,
 * the first row of the copy above it, which the bound's rectangle holds. */
int op_sf_ring()
{
    const uint r = (vTf.y >> 29) & 3u;
    return r != 0u ? int(16u << r) - 1 : -1;
}
#define OP_SF_WRAP(t) (t).y &= op_sf_ring()
/* Whether the nearest texel counts outside the bound: not on a rectangle,
 * where rounding puts a coordinate just past a tile's first texel and the
 * nearest one is another tile's. Its silhouette stands all the same. */
#define OP_SF_NEAR(is) ((is) && ((vTf.y >> 20) & 1u) == 0u)
#define OP_SF_PAINT_WALK + (op_sf_ring() >= 0 ? 32.0 : 0.0) + (op_sf_lad >= 0.0 ? 16.0 : 0.0)
#else
#define OP_SF_LADDER(lad, lpos)
#define OP_SF_WRAP(t)
#define OP_SF_NEAR(is) (is)
#define OP_SF_PAINT_WALK
#endif

/* Whether this fragment's face takes filtered coverage: a blended one. */
bool op_sf_covers()
{
    return OP_SCENE_BLEND != 0 && OP_SCENE_FILTER != OP_SF_UNCOVERED;
}

/* The filtered texel. c: straight colour in the face's CLUT row and the alpha
 * of a texel of the drawn class, 0 where nothing draws: at a transparent
 * nearest texel, on a face with coverage where no tap is solid; c2: the
 * colour in the fog band's second row, c's own where the face has none; cov:
 * the coverage as ter_cover returns it, 1 on a face without. */
struct OpSceneTexel { vec4 c; vec3 c2; float cov; };

/* Whether texel x lies in the box b: its low corner in xy, its high in zw. */
bool op_sf_in(vec2 x, vec4 b)
{
    return all(greaterThanEqual(x, b.xy)) && all(lessThan(x, b.zw));
}

/* 1 for each tap that counts, in the order (0,0), (1,0), (0,1), (1,1) from
 * texel t; near is the nearest texel's place in it. */
vec4 op_sf_counts(ivec2 t, int near)
{
    const vec4 uv01 = vec4((uvec4(vTf.x) >> uvec4(0u, 8u, 16u, 24u)) & 255u);
    const vec2 q = vec2(t);
    uint mask = (vTf.y >> 16) & 7u;
    const uint diag = (vTf.y >> 21) & 3u;
    if (OP_SCENE_FILTER == OP_SF_CLEAR) mask = 0u;
    if (OP_SCENE_FILTER == OP_SF_DIAG && diag != 0u) mask |= 1u << (diag - 1u);
    const vec2 p0 = uv01.xy, p1 = uv01.zw;
    const vec2 p2 = vec2((uvec2(vTf.y) >> uvec2(0u, 8u)) & 255u);
    /* The UV box, one texel wide where the UVs share a coordinate; a
     * rectangle's corners name its first and last texel, so its box ends one
     * past the last. */
    const vec2 lo = min(min(p0, p1), p2), hi = max(max(max(p0, p1), p2) + float((vTf.y >> 20) & 1u), lo + 1.0);
    const vec4 past = vec4((uvec4(vTf.y) >> uvec4(25u, 27u, 26u, 28u)) & 1u);
    const vec4 own = vec4(lo, hi), joint = vec4(lo - past.xy, hi + past.zw);
    const vec2 a = p1 - p0, b = p2 - p0;
    const float area = a.x * b.y - a.y * b.x;
    /* Per edge, the edge function at the first tap's low corner, positive
     * inside: its greatest value over the texel's square is at + the positive
     * parts of the normal, its value at the centre at + half the normal's
     * sum. A triangle without area has no inside: its texels are its box's,
     * and nothing runs on past it. */
    const float s = area < 0.0 ? -1.0 : 1.0;
    const vec2 d0 = s * a, d1 = s * (p2 - p1), d2 = s * -b;
    const vec3 nx = -vec3(d0.y, d1.y, d2.y), ny = vec3(d0.x, d1.x, d2.x);
    const vec3 at = nx * (q.x - vec3(p0.x, p1.x, p2.x)) + ny * (q.y - vec3(p0.y, p1.y, p2.y));
    const vec3 inside = at + max(nx, 0.0) + max(ny, 0.0) + (area == 0.0 ? 1e9 : 0.0);
    const vec3 centre = at + 0.5 * (nx + ny) + vec3(notEqual(uvec3(mask) & uvec3(1u, 2u, 4u), uvec3(0u))) * 1e9
                      - (area == 0.0 ? 4e9 : 0.0);
    vec4 r;
    for (int i = 0; i < 4; i++) {
        const vec3 e = ((i & 1) != 0 ? nx : vec3(0.0)) + ((i & 2) != 0 ? ny : vec3(0.0));
        const vec3 c = inside + e, m = centre + e;
        const vec2 x = q + vec2(float(i & 1), float(i >> 1));
        const bool drawn = op_sf_in(x, own) && min(min(c.x, c.y), c.z) > 0.0;
        const bool runs = (OP_SCENE_FILTER == OP_SF_REACH || op_sf_in(x, joint)) && min(min(m.x, m.y), m.z) >= 0.0;
        r[i] = drawn || runs || OP_SF_NEAR(i == near) ? 1.0 : 0.0;
    }
    return r;
}

/* The weights of the four taps around coordinate uv, whose nearest texel is ti,
 * in the order of op_sf_counts and 0 for a tap that does not count: t the
 * first tap, its row inside a scrolled tile's ring, near the nearest texel's
 * place among them. */
#ifdef OP_FILTER_FORM
vec2 op_sf_f_;      /* op_sf_taps' place between the four, for a mod's filter to weigh the same taps by */
#endif
#if OP_FORM_IN_PLACE_
vec4 op_sf_k_;      /* 1 for each of op_sf_taps' four that the bound keeps */
#endif
vec4 op_sf_taps(vec2 uv, ivec2 ti, out ivec2 t, out int near)
{
    const vec2 q = uv - 0.5, f = fract(q);
#ifdef OP_FILTER_FORM
    op_sf_f_ = f;
#endif
    t = ivec2(floor(q));
    const ivec2 d = clamp(ti - t, ivec2(0), ivec2(1));
    near = d.x + 2 * d.y;
    OP_SF_WRAP(t);
    const vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
#if OP_FORM_IN_PLACE_
    op_sf_k_ = OP_SCENE_FILTER != OP_SF_FREE ? op_sf_counts(t, near) : vec4(1.0);
    return w * op_sf_k_;
#else
    return OP_SCENE_FILTER != OP_SF_FREE ? w * op_sf_counts(t, near) : w;
#endif
}

/* The CLUT entries of the four taps in row r0 (e0) and in the row dr from it
 * (e1; 0 where dr is 0). idx holds the taps' CLUT indices. */
void op_sf_entries(uvec4 idx, int r0, int dr, out uvec4 e0, out uvec4 e1)
{
    for (int i = 0; i < 4; i++) e0[i] = texelFetch(u_vram, ivec2(OP_SF_CLUT.x + int(idx[i]), r0), 0).r;
    e1 = uvec4(0u);
    if (dr != 0)
        for (int i = 0; i < 4; i++) e1[i] = texelFetch(u_vram, ivec2(OP_SF_CLUT.x + int(idx[i]), r0 + dr), 0).r;
}

/* The indices of the four taps from texel t (their colour words at 16 bpp).
 * A coordinate under half a texel has taps at -1, which no bound reaches, so
 * their weight is 0: they read texel 0 instead, since a fetch outside the
 * image is not allowed without robust image access. */
uvec4 op_sf_indices(ivec2 t)
{
    const int sh = OP_SF_BPP == 8 ? 1 : OP_SF_BPP == 16 ? 0 : 2, bits = 16 >> sh, m = (1 << sh) - 1;
    const ivec2 a = max(t, ivec2(0)), b = max(t + 1, ivec2(0));
    const int u0 = OP_SF_PAGE.x * (1 << sh) + a.x, u1 = OP_SF_PAGE.x * (1 << sh) + b.x;
    const int y0 = OP_SF_PAGE.y + a.y, y1 = OP_SF_PAGE.y + b.y;
    const int s0 = (u0 & m) * bits, s1 = (u1 & m) * bits;
    const int c0 = u0 >> sh, c1 = u1 >> sh;
    const uvec4 w = uvec4(texelFetch(u_vram, ivec2(c0, y0), 0).r, texelFetch(u_vram, ivec2(c1, y0), 0).r,
                          texelFetch(u_vram, ivec2(c0, y1), 0).r, texelFetch(u_vram, ivec2(c1, y1), 0).r);
    return (w >> uvec4(s0, s1, s0, s1)) & ((1u << bits) - 1u);
}

/* The weighted sum of the taps' colours. */
vec3 op_sf_sum(uvec4 e, vec4 w)
{
    return op_decode555(e.x).rgb * w.x + op_decode555(e.y).rgb * w.y
         + op_decode555(e.z).rgb * w.z + op_decode555(e.w).rgb * w.w;
}

/* The filtered texel at coordinate uv, whose nearest texel is ti. A face in
 * the moby fog band (colour alpha alpha, op_clut_fog_mix) has a second CLUT
 * row, whose colour c2 returns; where a texel is transparent there, its first
 * row's stands. A face on the per-pixel ladder (op_sf_lad), which is never in
 * that band, reads the ladder row and, at a fraction above 0, the next one
 * the same way, and c is the two mixed by the fraction. The weights come
 * first, so that the bound's edge functions are dead before the texel reads. The
 * weights of a mod's filter in place (psx_filter_mix.glsl) stand in the sum alone:
 * class, coverage and which taps count stay the bilinear ones'. Under a negative
 * weight c and c2 can lie outside 0 to 1; the stage bounds the lit colour. */
OpSceneTexel op_sf_shade(vec2 uv, ivec2 ti, float alpha)
{
    OpSceneTexel o;
    ivec2 t;
    int near;
    vec4 w = op_sf_taps(uv, ti, t, near);
    const uint code = uint(round(clamp(alpha, 0.0, 1.0) * 255.0));
    bool band = OP_SF_BPP != 16 && (code >> 4) != 15u && (code & 15u) != 0u;
#ifdef OP_SF_WALK
    const bool lad = op_sf_lad >= 0.0;
    const int lrow = int(op_sf_lad);
    const float lfrac = lad ? op_sf_lad - float(lrow) : 0.0;
    const int r0 = lad ? op_hq_ladder_row(OP_SF_CLUT.y, lrow) : OP_SF_CLUT.y;
    int dr = band ? int(code >> 4) - 7 : 0;
    if (lad) {
        band = lfrac > 0.0;
        dr = band ? op_hq_ladder_row(OP_SF_CLUT.y, lrow + 1) - r0 : 0;
    }
#define OP_SF_ROWS r0, dr
#else
#define OP_SF_ROWS OP_SF_CLUT.y, band ? int(code >> 4) - 7 : 0
#endif
    uvec4 e0 = op_sf_indices(t), e1 = uvec4(0u);
    if (OP_SF_BPP != 16) {
        const uvec4 idx = e0;
        op_sf_entries(idx, OP_SF_ROWS, e0, e1);
    }
    const uint en = e0[near];
    o.c = vec4(0.0);
    o.c2 = vec3(0.0);
    o.cov = 1.0;
    if (OP_SCENE_FILTER == OP_SF_BEHIND && OP_SCENE_BLEND != 0) return o;
    float a = 1.0 - 0.5 * float(en >> 15);
    if (op_sf_covers()) {
        o.cov = ter_cover(w, e0);
        if (o.cov == 0.0) return o;
        a = o.cov < 0.0 ? 0.5 : 1.0;
    } else {
        if (en == 0u) return o;
        w *= vec4(notEqual(e0, uvec4(0u)));
        if (OP_SCENE_BLEND != 0) w *= vec4(equal(e0 >> 15, uvec4(en >> 15)));
    }
#if OP_FORM_IN_PLACE_
    if (w.x + w.y + w.z + w.w > 0.0) {
        vec4 on = op_sf_k_ * vec4(notEqual(e0, uvec4(0u)));
        if (OP_SCENE_BLEND != 0) on *= vec4(equal(e0 >> 15, uvec4(a == 0.5 ? 1u : 0u)));
        w = op_form_mix_(w, on, op_sf_f_);
        w /= w.x + w.y + w.z + w.w;
    } else {
        w = vec4(equal(ivec4(0, 1, 2, 3), ivec4(near)));
    }
#elif defined(OP_SF_WALK)
    /* The nearest texel counts for nothing there, and no other tap may be left. */
    const float sum = w.x + w.y + w.z + w.w;
    w = sum > 0.0 ? w / sum : vec4(equal(ivec4(0, 1, 2, 3), ivec4(near)));
#else
    w /= w.x + w.y + w.z + w.w;
#endif
    o.c = vec4(op_sf_sum(e0, w), a);
    o.c2 = band ? op_sf_sum(mix(e1, e0, equal(e1, uvec4(0u))), w) : o.c.rgb;
#ifdef OP_SF_WALK
    o.c.rgb = mix(o.c.rgb, o.c2, lfrac);
#endif
    return o;
}

/* A filtered fragment's modulated colour rgb blended toward its colour in
 * the fog band's second row, as op_clut_fog_mix does for one texel. */
vec3 op_sf_band(vec3 rgb, vec3 c2, vec4 col)
{
    const uint code = uint(round(clamp(col.a, 0.0, 1.0) * 255.0));
    if ((code >> 4) == 15u || (code & 15u) == 0u || OP_SF_BPP == 16) return rgb;
    return mix(rgb, clamp(c2 * col.rgb * (255.0 / 128.0), 0.0, 1.0), float(code & 15u) / 30.0);
}

/* The output of a filtered fragment, its colour rgb after fog and modulation:
 * on a face with coverage the blend's source scaled by it, the alpha where
 * the blend reads it and the colour elsewhere. */
vec4 op_sf_out(vec3 rgb, OpSceneTexel o)
{
    return op_sf_covers() ? ter_cover_out(rgb, o.cov, uint(OP_SCENE_BLEND)) : vec4(rgb, o.c.a);
}

/* The census colour of a filtered fragment (OP_SF_PAINT): red 255; green 64
 * times the taps the bound leaves out; blue 64, or 128 where the fog band's
 * second row has weight, plus on walked terrain 32 with a scroll ring and 16
 * on the per-pixel ladder. */
vec4 op_sf_paint(vec2 uv, ivec2 ti, float alpha)
{
    ivec2 t = ivec2(floor(uv - 0.5));
    const ivec2 d = clamp(ti - t, ivec2(0), ivec2(1));
    OP_SF_WRAP(t);
    const vec4 k = op_sf_counts(t, d.x + 2 * d.y);
    const uint code = uint(round(clamp(alpha, 0.0, 1.0) * 255.0));
    const bool band = (code >> 4) != 15u && (code & 15u) != 0u;
    return vec4(1.0, (4.0 - dot(k, vec4(1.0))) * 64.0 / 255.0, ((band ? 128.0 : 64.0) OP_SF_PAINT_WALK) / 255.0, 1.0);
}

/* What a stage calls: OP_SF_QUAD(uv) ahead of every discard, OP_SF_TEXEL for the
 * filtered texel, and OP_SF_LIT for its colour where rgb is the one after fog and
 * modulation. With a mod's filter that does not draw in place (psx_filter_mix.glsl)
 * psx_tap_form_stage.glsl defines the three. */
#if OP_FORM_IN_PLACE_
#define OP_SF_QUAD(uv) op_form_px_init_(uv)
#elif !defined(OP_FILTER_FORM)
#define OP_SF_QUAD(uv)
#endif
#if OP_FORM_IN_PLACE_ || !defined(OP_FILTER_FORM)
#define OP_SF_TEXEL(uv, ti, alpha) op_sf_shade(uv, ti, alpha)
#define OP_SF_LIT(rgb, sf, col) op_sf_band(rgb, sf.c2, col)
#endif

#endif /* OPENPETE_PSX_FILTER_SCENE_GLSL */
