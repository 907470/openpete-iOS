/* terrain_cover_census.glsl - the coverage censuses of the retained terrain
 * (OPENPETE_TERRAIN_TEXCENSUS 9 and 10, terrain.frag compiled with
 * OP_TEX_CENSUS of the same value), drawn under filter value 2. Included by
 * terrain_shade.glsl; harness only.
 *
 * 9 writes, blending off, one 24-bit word per fragment that value 2 draws
 * (R the low byte), the word ter_pc.cword names, so that a host reader has
 * every input of the fragment's shade, tap by tap, and computes it from the
 * texture memory (tools/texfilter/cover_identity.py). The taps' addresses
 * come from the per-tap form (op_tap_resolve, op_tap_bound), not from the
 * one-read form under test:
 *
 *   0       bits 0-1 the blend class, 2 the CLUT ladder is on, 3 a solid tap
 *           leaves 0 to 1 at the fog or the modulation, 4 a tap of the other
 *           class, 5 a tap reads a neighbour, 6 the nearest texel is
 *           transparent, 7 set; 8-11 the solid taps, 12-15 the STP-set
 *           ones; 16-23 the check byte (b0 * 37 + b1 * 11 + 90) & 255
 *   1       ws, wt and wx (terrain_cover.glsl) times 255
 *   2       the coverage times 2^24 - 1
 *   3       the fraction of the sample position, U and V times 4096
 *   4-7     tap k's index word: VRAM column | row << 10 | the texel's place
 *           in the word << 20 | depth class << 22
 *   8-11    tap k's CLUT: column / 16 | row << 6 | the ladder fraction times
 *           255 << 16
 *   12, 13  the shade's factor per channel, over 8, in 16 bits: high, low
 *           bytes
 *   14, 15  the shade's offset per channel, plus 4 and over 8, the same
 *
 * A texel t shades to t * factor + offset, the fog's affine and the
 * modulation, where no term clamps. Taps are in the order U, then V.
 *
 * 10 counts layers: every fragment of a blended face adds 8 to R and, where
 * value 2 draws it, 8 to G; an opaque one writes 0 (the caller blends B+F). */
#ifndef OPENPETE_TERRAIN_COVER_CENSUS_GLSL
#define OPENPETE_TERRAIN_COVER_CENSUS_GLSL

/* The affine op_hq_fog and the modulation by col apply to a texel: factor m,
 * offset b. */
void ter_cover_affine(vec3 col, float vz, out vec3 m, out vec3 b)
{
    const uint wa = vMat.z, wb = vMat.w;
    m = vec3(1.0);
    b = vec3(0.0);
    if ((wb & 0x80000000u) != 0u) {
        m = vec3(0.0);
        b = vec3(128.0 / 255.0);
    } else if ((wa & 0x80000000u) != 0u) {
        const float t = (wb & 0x40000000u) != 0u ? 1.0
            : clamp(vz * g.hd_lad.x + (g.hd_lad.y - ((wa & 0x40000000u) != 0u ? 8192.0 / 3840.0 : 0.0)), 0.0, 1.0);
        m = mix(vec3(1.0), vec3(op_hq_fog_s10(wa, 0), op_hq_fog_s10(wa, 10), op_hq_fog_s10(wa, 20)), t);
        b = vec3(op_hq_fog_s10(wb, 0), op_hq_fog_s10(wb, 10), op_hq_fog_s10(wb, 20)) * t;
    }
}

/* The low 24 bits of w as three bytes. */
uvec3 ter_cover_bytes(uint w)
{
    return uvec3(w & 255u, (w >> 8) & 255u, (w >> 16) & 255u);
}

/* Set ter_census to this textured fragment's word and return the alpha
 * terrain.frag discards at 0: 0 where value 2 draws nothing (census 10 keeps
 * every fragment of a blended face). ti is the nearest texel, uvq the texel
 * coordinate, col the vertex colour, vz the view-Z, the rest the face's page,
 * CLUT, depth class and ladder state. */
float ter_cover_census(ivec2 ti, vec2 uvq, vec3 col, float vz, ivec2 page, ivec2 clut, uint bppc, bool lad,
                       int lrow, float lfrac)
{
    const uint cls = (vMat.x >> 21) & 3u;
    const vec4 near = op_filter_tap(u_vram, page, clut, bppc, ti, lad, lrow, lfrac);
    ter_filter_shade(uvq, near, page, clut, bppc, lad, lrow, lfrac);   /* sets op_tap_ctx and op_nbr */
    const ivec2 t = ivec2(floor(uvq - 0.5));
    const vec2 f = fract(uvq - 0.5);
    vec3 fm, fb;
    ter_cover_affine(col, vz, fm, fb);
    const vec3 mc = col * (255.0 / 128.0);
    uvec4 addr, cltw, e;
    bool clamped = false, nbr = false;
    for (int k = 0; k < 4; k++) {
        const ivec2 tk = t + ivec2(k & 1, k >> 1);
        ivec2 pg = page, cl = clut, b;
        uint bp = bppc;
        const bool n = op_tap_resolve(tk, pg, cl, bp, b);
        if (!n) b = op_tap_bound(tk);
        nbr = nbr || n;
        const vec4 c = op_filter_tap(u_vram, pg, cl, bp, b, lad, lrow, lfrac);
        const int sh = 2 - int(bp);
        const ivec2 a = ivec2(pg.x + (b.x >> sh), pg.y + b.y);
        const int row = lad ? ((cl.y & 512) | ((cl.y + lrow) & 511)) : cl.y;
        addr[k] = uint(a.x) | (uint(a.y) << 10) | (uint(b.x & ((1 << sh) - 1)) << 20) | (bp << 22);
        cltw[k] = (uint(cl.x) >> 4) | (uint(row) << 6) | (uint(round((lad ? lfrac : 0.0) * 255.0)) << 16);
        e[k] = c.a == 0.0 ? 0u : (c.a < 1.0 ? 0x8001u : 1u);
        const vec3 s = c.rgb * fm + fb, o = s * mc;
        clamped = clamped || (c.a != 0.0 && (any(lessThan(s, vec3(0.0))) || any(greaterThan(s, vec3(1.0)))
                                             || any(greaterThan(o, vec3(1.0)))));
    }
    const vec4 raw = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    vec4 w = raw;
    const float cov = abs(ter_cover(w, e));
#if OP_TEX_CENSUS == 10
    ter_census = cls != 0u ? uvec3(8u, cov > 0.0 ? 8u : 0u, 0u) : uvec3(0u);
    return cls != 0u ? 1.0 : near.a;
#endif
    const float ws = w.x + w.y + w.z + w.w;
    const float wt = dot(raw, vec4(equal(e, uvec4(0u))));
    const float wx = max(1.0 - ws - wt, 0.0);
    const uvec4 solid = uvec4(notEqual(e, uvec4(0u))), stp = e >> 15;
    const uint lo = cls | (lad ? 4u : 0u) | (clamped ? 8u : 0u)
                  | (dot(vec4(solid), vec4(1.0)) != dot(vec4(stp), vec4(1.0)) && any(notEqual(stp, uvec4(0u))) ? 16u : 0u)
                  | (nbr ? 32u : 0u) | (near.a == 0.0 ? 64u : 0u) | 128u;
    const uint hi = solid.x | (solid.y << 1) | (solid.z << 2) | (solid.w << 3)
                  | (stp.x << 4) | (stp.y << 5) | (stp.z << 6) | (stp.w << 7);
    const uvec3 m16 = uvec3(round(clamp(fm * mc / 8.0, 0.0, 1.0) * 65535.0));
    const uvec3 b16 = uvec3(round(clamp((fb * mc + 4.0) / 8.0, 0.0, 1.0) * 65535.0));
    const int k = ter_pc.cword;
    if (k == 0) ter_census = uvec3(lo, hi, (lo * 37u + hi * 11u + 90u) & 255u);
    else if (k == 1) ter_census = uvec3(round(vec3(ws, wt, wx) * 255.0));
    else if (k == 2) ter_census = ter_cover_bytes(uint(cov * 16777215.0));
    else if (k == 3) ter_census = ter_cover_bytes(uint(f.x * 4096.0) | (uint(f.y * 4096.0) << 12));
    else if (k < 8) ter_census = ter_cover_bytes(addr[k - 4]);
    else if (k < 12) ter_census = ter_cover_bytes(cltw[k - 8]);
    else if (k < 14) ter_census = k == 12 ? m16 >> 8 : m16 & 255u;
    else ter_census = k == 14 ? b16 >> 8 : b16 & 255u;
    return cls != 0u ? cov : near.a;
}

/* The word of a fragment that no texel fetch shaded (untextured, or a
 * texture-pack or mod-texture face): 0, or under census 10 a layer that
 * draws where the face is blended. */
uvec3 ter_cover_unfetched()
{
#if OP_TEX_CENSUS == 10
    return ((vMat.x >> 21) & 3u) != 0u ? uvec3(8u, 8u, 0u) : uvec3(0u);
#else
    return uvec3(0u);
#endif
}

#endif /* OPENPETE_TERRAIN_COVER_CENSUS_GLSL */
