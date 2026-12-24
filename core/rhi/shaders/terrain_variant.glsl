/* terrain_variant.glsl - the terms of the retained terrain's variant select
 * that its vertex stage and its CPU span lists share. Included by
 * terrain.vert and, as C, by native_terrain_cache.c and terrain.c: only
 * macros, over unsigned operands, that mean the same in both languages.
 *
 * A high-poly face with near variants (OPTV_FF_HQELIG) is baked once flat
 * and once subdivided, and terrain.vert draws exactly one of the two. A
 * chunk of the plain opaque arena holds the flat variants of such faces as
 * its first run and the subdivided vertices as its last, and one of the runs
 * often has no path to the screen under a whole box of face corners
 * (native_terrain_cache.c tc_run_dead):
 *
 * Pinned (OPTV_PINNED), the finer variant of every such face that faces the
 * camera and is not wholly behind the eye draws, at every distance. The flat
 * run is dead when no corner carries the GTE vertex flag (gte_flag) and
 * OPTV_GF_CULLHP is set: without the flag every corner lies in front of the
 * eye and the face's facing is the one verdict both tests read, so a front
 * face is dropped for its finer variant and a back face by the NCLIP cull.
 * The faces the stage exempts from either test fail OPTV_FLAT_OF_NEAR: a
 * low-poly one, a second-walk one (OPTV_FF_WATER) and a blended one, which a
 * heavy-fog level may draw flat.
 *
 * Not pinned, the finer variant draws only where the corners' summed SZ3 is
 * under OPTV_NEAR_SUM (near_canonical), with no exemption, so the subdivided
 * run is dead when every corner lies past OPTV_NEAR_VZ; without
 * OPTV_GF_NEARHQ it is dead everywhere. */

/* g.fog.y bits (GF_*, OPTC_GF_*). */
#define OPTV_GF_NEARHQ 1u
#define OPTV_GF_CULLHP 4u
#define OPTV_GF_HQPIN  256u
#define OPTV_GF_TRI2   8192u
/* face_flags bits (FF_*, OPTC_FF_*). */
#define OPTV_FF_TIER_LP (1u << 9)
#define OPTV_FF_QUAD    (1u << 14)
#define OPTV_FF_HQELIG  (1u << 17)
#define OPTV_FF_WATER   (1u << 23)

/* Whether flags gf pin the finer variant of a quad, or of a triangle (tri). */
#define OPTV_PINNED(gf, tri) \
    (((gf) & (OPTV_GF_NEARHQ | OPTV_GF_HQPIN)) == (OPTV_GF_NEARHQ | OPTV_GF_HQPIN) && \
     (!(tri) || ((gf) & OPTV_GF_TRI2) != 0u))

/* Whether a vertex of face flags ff, flags16 f16 and far material word mat0
 * is of an opaque face's flat variant that a finer one stands beside. */
#define OPTV_FLAT_OF_NEAR(ff, f16, mat0) \
    (((ff) & (OPTV_FF_HQELIG | OPTV_FF_TIER_LP | OPTV_FF_WATER)) == OPTV_FF_HQELIG && \
     ((f16) & 1u) == 0u && (((mat0) >> 21) & 3u) == 0u)

/* Whether a vertex of flags16 f16 is of a finer variant. */
#define OPTV_FINE(f16) (((f16) & 1u) != 0u)

/* near_canonical's distance bound on the four corners' SZ3 (4 * m3) sum, and
 * the view-Z at and past which four corners reach it whatever their split. */
#define OPTV_NEAR_SUM 8192.0
#define OPTV_NEAR_VZ  (OPTV_NEAR_SUM / 16.0)

/* gte_flag's bounds: a corner is flagged at or behind the eye, or under view-Z
 * OPTV_FLAG_VZ when it projects outside the GTE's screen range or lies
 * under H_canon / OPTV_FLAG_HDIV (the divide-overflow regime). */
#define OPTV_FLAG_VZ   384.0
#define OPTV_FLAG_HDIV 8.0
#define OPTV_SCREEN_LO (-1024.0)
#define OPTV_SCREEN_HI 1023.0
