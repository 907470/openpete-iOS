/*
   Hyllian's xBR-lv2 Shader
   
   Copyright (C) 2011-2016 Hyllian - sergiogdb@gmail.com

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software and associated documentation files (the "Software"), to deal
   in the Software without restriction, including without limitation the rights
   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
   copies of the Software, and to permit persons to whom the Software is
   furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
   THE SOFTWARE.

   Incorporates some of the ideas from SABR shader. Thanks to Joshua Street.
*/
/* The texture filter "xbr" (core/mods/mod_filter_builtin.c), from
 * xbr/shaders/xbr-lv2.glsl of https://github.com/libretro/glsl-shaders (CORNER_C,
 * SMOOTH_TIPS, small_details 0). Every decision reads the palette words (key), and
 * the engine mixes what it picks. */
#define OP_FLT_XBR_SCALE 3.0
#define OP_FLT_XBR_EQ_THRESHOLD 15.0
#define op_flt_lv2_cf 2.0
const vec3 op_flt_rgbw = vec3(14.352, 28.176, 5.472);

float op_flt_c_df(vec3 a, vec3 b) { vec3 d = abs(a - b); return d.r + d.g + d.b; }
float op_flt_eq(float a, float b) { return step(abs(a - b), OP_FLT_XBR_EQ_THRESHOLD); }
float op_flt_neq(float a, float b) { return 1.0 - op_flt_eq(a, b); }
float op_flt_ne(float a, float b) { return a != b ? 1.0 : 0.0; }
/* Added and taken away in the published order: another one rounds otherwise, and a tie between two corners then falls to the other. */
float op_flt_slope(float v, float delta, float from) { return clamp((v + delta - from) / (2.0 * delta), 0.0, 1.0); }

#define OP_FLT_L(x, y) dot(op_key_rgb(t[op_at(sx * (x), sy * (y))].key), op_flt_rgbw)
#define OP_FLT_COL(x, y) op_key_rgb(t[op_at(x, y)].key)
/* How far the corner is covered; f_: by its neighbour in x, else the one in y. */
float op_flt_corner(OpTexel t[OP_TEXELS], int sx, int sy, vec2 at, out bool f_)
{
    vec2 p = vec2(sx, sy) * at + 0.5;
    float e = OP_FLT_L(0, 0), b = OP_FLT_L(0, -1), c = OP_FLT_L(1, -1), d = OP_FLT_L(-1, 0), f = OP_FLT_L(1, 0), g = OP_FLT_L(-1, 1), h = OP_FLT_L(0, 1), i = OP_FLT_L(1, 1);
    float i4 = OP_FLT_L(2, 1), i5 = OP_FLT_L(1, 2), h5 = OP_FLT_L(0, 2), f4 = OP_FLT_L(2, 0);
    float irlv0 = op_flt_ne(e, f) * op_flt_ne(e, h);
    float irlv1 = irlv0 * (op_flt_neq(f, b) * op_flt_neq(f, c) + op_flt_neq(h, d) * op_flt_neq(h, g)
                           + op_flt_eq(e, i) * (op_flt_neq(f, f4) * op_flt_neq(f, i4) + op_flt_neq(h, h5) * op_flt_neq(h, i5)) + op_flt_eq(e, g) + op_flt_eq(e, c));
    float wd1 = abs(e - c) + abs(e - g) + abs(i - h5) + abs(i - f4) + 4.0 * abs(h - f);
    float wd2 = abs(h - d) + abs(h - i5) + abs(f - i4) + abs(f - b) + 4.0 * abs(e - i);
    float edri = step(wd1, wd2) * irlv0, edr = step(wd1 + 0.1, wd2) * step(0.5, irlv1);
    float edr_l = step(op_flt_lv2_cf * abs(f - g), abs(h - c)) * op_flt_ne(e, g) * op_flt_ne(d, g) * edr;
    float edr_u = step(op_flt_lv2_cf * abs(h - c), abs(f - g)) * op_flt_ne(e, c) * op_flt_ne(b, c) * edr;
    /* The published shader turns its corners, so a tie falls to the neighbour that comes first in its turn. */
    f_ = sx * sy > 0 ? abs(e - f) <= abs(e - h) : abs(e - f) < abs(e - h);
    return max(max(edr_l * op_flt_slope(p.y + 0.5 * p.x, 0.5 / OP_FLT_XBR_SCALE, 1.0), edr_u * op_flt_slope(p.y + 2.0 * p.x, 1.0 / OP_FLT_XBR_SCALE, 2.0)),
               max(edr * op_flt_slope(p.x + p.y, 1.0 / OP_FLT_XBR_SCALE, 1.5), edri * op_flt_slope(p.x + p.y, 1.0 / OP_FLT_XBR_SCALE, 1.75)));
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    /* All four corners of the texel, at places fixed in the file, counted as the published shader counts them: a quarter turn each from +x +y.
     * The pixel lies in one; its two neighbours can reach into it too, the lower numbered is mixed first. */
    bool f1, f2, f3, f4;
    float c1 = op_flt_corner(t, 1, 1, f, f1), c2 = op_flt_corner(t, 1, -1, f, f2), c3 = op_flt_corner(t, -1, -1, f, f3), c4 = op_flt_corner(t, -1, 1, f, f4);
    bool xn = f.x < 0.0, yn = f.y < 0.0, even = xn != yn;       /* in corner 2 or 4 */
    int sx = xn ? -1 : 1, sy = yn ? -1 : 1;
    float o = yn ? (xn ? c3 : c2) : (xn ? c4 : c1), a = even ? c1 : c2, b = even ? c3 : c4;
    bool fo = yn ? (xn ? f3 : f2) : (xn ? f4 : f1), fa = even ? f1 : f2, fb = even ? f3 : f4;
    ivec2 io = fo ? ivec2(sx, 0) : ivec2(0, sy);
    ivec2 ia = fa ? ivec2(1, 0) : ivec2(0, even ? 1 : -1), ib = fb ? ivec2(-1, 0) : ivec2(0, even ? -1 : 1);
    vec3 e = OP_FLT_COL(0, 0), r = OP_FLT_COL(1, 0), l = OP_FLT_COL(-1, 0), d = OP_FLT_COL(0, 1), u = OP_FLT_COL(0, -1);
    vec3 co = fo ? (xn ? l : r) : (yn ? u : d), ca = fa ? r : (even ? d : u), cb = fb ? l : (even ? u : d);
    vec3 k1 = mix(e, co, o), k2 = mix(mix(e, ca, a), cb, b);
    float d1 = op_flt_c_df(e, k1), d2 = op_flt_c_df(e, k2);
    bool own = even ? d1 >= d2 : d1 > d2;
    /* The texel under the pixel and the two that can cover it. */
    at[0] = ivec2(0); at[1] = own ? io : ia; at[2] = own ? ivec2(0) : ib;
    w[0] = own ? 1.0 - o : (1.0 - a) * (1.0 - b);
    w[1] = own ? o : a * (1.0 - b);
    w[2] = own ? 0.0 : b;
}
