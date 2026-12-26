/* psx_tap_run.glsl - a material under the texture filter: op_material() runs
 * once per filter tap and the results are filtered.
 *
 * Included by the engine half of openpete_psx_material.glsl (the retained
 * terrain, and the walked faces under OP_SCENE_FILT) and of
 * openpete_psx_decal.glsl (under OP_SCENE_FILT), after the includer's inputs
 * are globals a run can set. The includer defines OP_TAP_MAX, the most runs a
 * face takes, and OP_TAP_FADE(c) and OP_TAP_UNFADE(c), the distance fade put
 * into a colour and taken out of it; it supplies op_tap_at_() and
 * op_tap_base_(), and its main() calls op_tap_runs_(). Not a mod-facing
 * interface. */
#ifndef OPENPETE_PSX_TAP_RUN_GLSL
#define OPENPETE_PSX_TAP_RUN_GLSL

vec4 op_material(vec4 base);
/* Sets the inputs the material reads to those of tap i. */
void op_tap_at_(int i);
/* The stock colour of the texel the inputs name, unbounded above in a run. */
vec4 op_tap_base_();

/* Where in its texel a run's op_uv() lies: the centre, less a margin that
 * keeps a source which rounds the coordinate on the texel. */
const float OP_TAP_AT = 0.5 - 1.0 / 256.0;

/* Set by a run whose material discards. */
bool op_tap_dead_ = false;
/* Set where the material runs once and its discard is the fragment's. The kill
 * behind it also keeps a discarding material recognisable in every compiled
 * module, by which the engine refuses to compose it. */
bool op_tap_kill_ = false;

/* The upper bound of a modulated colour: 1, and none in a run, whose results
 * are bounded after the filter. Of composed materials that holds for the last
 * alone: the others' results are what the next one reads, bounded as without
 * the filter. */
float op_tap_hi_ = 1.0;
/* The bound of the last, or only, material. */
float op_tap_top_ = 1.0;
#define OP_CHAIN_STEP(last) op_tap_hi_ = (last) ? op_tap_top_ : 1.0

/* c bounded above by 1 as the target takes it, the distance fade in it. */
vec3 op_tap_bound_(vec3 c)
{
    return OP_TAP_UNFADE(min(OP_TAP_FADE(c), 1.0));
}

/* How far the taps' colours, each bounded by 1, are moved towards 1 so that
 * their weighted mean is the mean of the unbounded ones, bounded itself: sum
 * is the weighted sum of the unbounded colours, a their weights' sum, low the
 * bounded colours'. 0 where no colour passes 1. */
vec3 op_tap_fill_(vec4 sum, vec3 low)
{
    if (!(sum.a > 0.0)) return vec3(0.0);
    const vec3 lo = low / sum.a, room = 1.0 - lo;
    return clamp((min(sum.rgb / sum.a, 1.0) - lo) / max(room, 1e-6), 0.0, 1.0);
}

/* The material's colour without a filter: one run, on the inputs as they are. */
vec4 op_tap_once_()
{
    op_tap_kill_ = true;
    return op_material(op_tap_base_());
}

/* The material's colour under the texture filter, cov its coverage.
 *
 * op_material() runs on n taps, the first four of weights w, on its texel's
 * stock colour bounded by 1. Beside a colour the bound cuts, the bases are
 * raised so that their filtered colour is the filtered stock colour
 * (op_tap_fill_): a material linear in base draws what it would draw on that.
 *
 * The results are filtered by the taps' weights. A result of alpha 0 is a
 * transparent texel, whatever the texture holds there, so a material that
 * paints its own art is filtered over that art. A face without coverage
 * (cover) keeps the silhouette, the alpha and, where it is blended, the STP
 * class of the nearest texel, run near. One with coverage takes ter_cover's
 * coverage and drawn class (terrain_cover.glsl) over the results, the class of
 * a result being that of its base.
 *
 * A component that is no number counts as 0, as a target stores it: in the sums
 * it would spoil the pixel. The test is a comparison with a number no colour
 * lies under and not isnan(), which a compiler that takes every value for a
 * number may drop. A maximum with 0 would be wrong: a base with the distance
 * fade taken out can lie below 0. A run of weight 0 enters no sum, whatever it
 * returns.
 *
 * Every tap runs, one of weight 0 too, so that all lanes of a derivative quad,
 * which share the face and the draw, take the first four runs and a derivative
 * the material takes of anything but op_uv() is defined there. A fragment
 * without a filter (on) runs once, on the inputs as they are. */
vec4 op_tap_runs_(vec4 w, int n, int near, bool on, bool blended, bool cover, out float cov)
{
    vec4 base[OP_TAP_MAX];
    /* Per class, the clear one (0) and the STP-set one (1): the bases' sums,
     * unbounded with their weights and bounded, then the results'. */
    vec4 b0 = vec4(0.0), b1 = vec4(0.0), s0 = vec4(0.0), s1 = vec4(0.0), cn = vec4(0.0);
    vec3 l0 = vec3(0.0), l1 = vec3(0.0);
    float w0 = 0.0, w1 = 0.0, m0 = 0.0, m1 = 0.0, clear = 0.0;
    bool sn = false;
    if (on) op_tap_hi_ = op_tap_top_ = 1e9;
    for (int i = 0; i < n; i++) {
        if (on) op_tap_at_(i);
        base[i] = op_tap_base_();
    }
    /* A loop of its own: in the one above, the sums live across the texel reads
     * and cost Intel's compiler its 32-wide program. */
    for (int i = 0; on && i < 4; i++) {
        const vec3 y = OP_TAP_FADE(base[i].rgb);
        const float wi = base[i].a != 0.0 ? w[i] : 0.0;
        if (blended && base[i].a < 1.0) {
            b1 += vec4(y, 1.0) * wi;
            l1 += min(y, 1.0) * wi;
        } else {
            b0 += vec4(y, 1.0) * wi;
            l0 += min(y, 1.0) * wi;
        }
    }
    const vec3 r0 = op_tap_fill_(b0, l0), r1 = op_tap_fill_(b1, l1);
    for (int i = 0; i < n; i++) {
        if (on) op_tap_at_(i);
        op_tap_dead_ = false;
        vec4 b = base[i];
        const bool stp = blended && b.a > 0.0 && b.a < 1.0;
        if (on) b.rgb = OP_TAP_UNFADE(mix(min(OP_TAP_FADE(b.rgb), 1.0), vec3(1.0), stp ? r1 : r0));
        vec4 c = op_material(b);
        if (op_tap_dead_) c.a = 0.0;
        c = mix(vec4(0.0), c, greaterThan(c, vec4(-1e9)));
        if (i == near) {
            cn = c;
            sn = stp;
        }
        const float wi = i < 4 ? w[i] : 0.0;
        if (!(wi > 0.0)) c = vec4(0.0);
        if (c.a == 0.0) {
            clear += wi;
        } else if (stp) {
            s1 += c * wi;
            w1 += wi;
            m1 = max(m1, wi);
        } else {
            s0 += c * wi;
            w0 += wi;
            m0 = max(m0, wi);
        }
    }
    cov = 1.0;
    if (!on) return cn;
    if (!cover && cn.a == 0.0) return vec4(0.0);
    const bool set = cover ? m1 >= m0 : sn;
    const float ws = set ? w1 : w0;
    if (cover && !(ws > 0.0)) return vec4(0.0);
#if OP_TAP_MAX > 4 || defined(OP_SF_WALK)
    /* The nearest texel is no tap, or lies past the bound, and no tap is solid. */
    if (!(ws > 0.0)) return vec4(op_tap_bound_(cn.rgb), cn.a);
#endif
    const vec4 c = (set ? s1 : s0) / ws;
    if (cover) cov = 1.0 - clear / (ws + clear);
    return vec4(op_tap_bound_(c.rgb), cover ? c.a : cn.a);
}

/* A material's discard ends its run, not the fragment. The includer defines
 * discard as this after its main(). */
#define OP_TAP_DISCARD do { op_tap_dead_ = true; if (op_tap_kill_) discard; } while (false)

#endif /* OPENPETE_PSX_TAP_RUN_GLSL */
