// Scale2x with edges one screen pixel wide. The pixel is mixed from the four quarters nearest to it on the
// doubled picture. Quarters are half a texel wide; those of the next texels obey the same rule, seen from there.
// Turned: the pixel lies in the quarter of texel (0, 0) towards (1, 1), so f runs from 0 to 0.5.

// The place a quarter shows. c: its texel; h, v: the neighbours it touches, beside and above or below;
// ho, vo: the neighbours across the texel from those.
ivec2 crisp_soft_quarter(OpTexel h, OpTexel v, OpTexel ho, OpTexel vo, ivec2 c, ivec2 to_h)
{
    bool take = h.on && v.on && h.key == v.key
             && !(ho.on && ho.key == h.key)
             && !(vo.on && vo.key == v.key);
    return take ? c + to_h : c;
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel c   = t[op_at( 0,  0)];
    OpTexel l   = t[op_at(-1,  0)];
    OpTexel r   = t[op_at( 1,  0)];
    OpTexel u   = t[op_at( 0, -1)];
    OpTexel d   = t[op_at( 0,  1)];
    OpTexel ur  = t[op_at( 1, -1)];
    OpTexel dl  = t[op_at(-1,  1)];
    OpTexel dr  = t[op_at( 1,  1)];
    OpTexel rr  = t[op_at( 2,  0)];
    OpTexel dd  = t[op_at( 0,  2)];
    OpTexel drr = t[op_at( 2,  1)];
    OpTexel ddr = t[op_at( 1,  2)];

    if (max(px.x, px.y) > 1.0) {
        // Seen small: a quarter is less than half a pixel. Mix whole texels, which flickers least.
        at[0] = ivec2(0, 0);  w[0] = c.on  ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
        at[1] = ivec2(1, 0);  w[1] = r.on  ? f.x * (1.0 - f.y) : 0.0;
        at[2] = ivec2(0, 1);  w[2] = d.on  ? (1.0 - f.x) * f.y : 0.0;
        at[3] = ivec2(1, 1);  w[3] = dr.on ? f.x * f.y : 0.0;
        return;
    }

    // The nearest edge between quarters, on each axis: at 0 inside the texel, or at 0.5, its border.
    bool nx = f.x > 0.25;
    bool ny = f.y > 0.25;
    // The share of the quarter beyond that edge, right of it and below it. A ramp wider than a quarter
    // would reach a third quarter, so it stops at 0.5.
    vec2 wide = clamp(px, vec2(1e-5), vec2(0.5));
    vec2 edge = vec2(nx ? 0.5 : 0.0, ny ? 0.5 : 0.0);
    vec2 s = clamp((f - edge) / wide + 0.5, vec2(0.0), vec2(1.0));

    // Quarters by texel and by the corner of it: pp towards (1, 1), mp towards (-1, 1), and so on.
    ivec2 c_pp = crisp_soft_quarter(r, d, l, u, ivec2(0, 0), ivec2(1, 0));
    ivec2 c_mp = crisp_soft_quarter(l, d, r, u, ivec2(0, 0), ivec2(-1, 0));
    ivec2 c_pm = crisp_soft_quarter(r, u, l, d, ivec2(0, 0), ivec2(1, 0));
    ivec2 c_mm = crisp_soft_quarter(l, u, r, d, ivec2(0, 0), ivec2(-1, 0));
    ivec2 r_mp = crisp_soft_quarter(c, dr, rr, ur, ivec2(1, 0), ivec2(-1, 0));
    ivec2 r_mm = crisp_soft_quarter(c, ur, rr, dr, ivec2(1, 0), ivec2(-1, 0));
    ivec2 d_pm = crisp_soft_quarter(dr, c, dl, dd, ivec2(0, 1), ivec2(1, 0));
    ivec2 d_mm = crisp_soft_quarter(dl, c, dr, dd, ivec2(0, 1), ivec2(-1, 0));
    ivec2 x_mm = crisp_soft_quarter(d, r, drr, ddr, ivec2(1, 1), ivec2(-1, 0));

    // left and right, upper and lower of the four quarters round the pixel
    at[0] = nx ? (ny ? c_pp : c_pm) : (ny ? c_mp : c_mm);
    at[1] = nx ? (ny ? r_mp : r_mm) : (ny ? c_pp : c_pm);
    at[2] = nx ? (ny ? d_pm : c_pp) : (ny ? d_mm : c_mp);
    at[3] = nx ? (ny ? x_mm : r_mp) : (ny ? d_pm : c_pp);

    // A quarter of a texel that is not drawn has no say, so an outline keeps the colour inside it.
    bool on1 = nx ? r.on : c.on;
    bool on2 = ny ? d.on : c.on;
    bool on3 = nx ? (ny ? dr.on : r.on) : (ny ? d.on : c.on);
    w[0] = c.on ? (1.0 - s.x) * (1.0 - s.y) : 0.0;
    w[1] = on1  ? s.x * (1.0 - s.y) : 0.0;
    w[2] = on2  ? (1.0 - s.x) * s.y : 0.0;
    w[3] = on3  ? s.x * s.y : 0.0;
}
