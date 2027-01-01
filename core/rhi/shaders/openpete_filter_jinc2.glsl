/*
   Hyllian's jinc windowed-jinc 2-lobe sharper with anti-ringing Shader
   
   Copyright (C) 2011-2016 Hyllian/Jararaca - sergiogdb@gmail.com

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

*/
/* The texture filter "jinc2" (core/mods/mod_filter_builtin.c), from
 * windowed/shaders/jinc2.glsl of https://github.com/libretro/glsl-shaders: the
 * weights of the sixteen texels round the pixel. Its anti-ringing at strength 0.8
 * is the engine's (OP_FILTER_HOLD). */
#define OP_FLT_JINC2_WINDOW_SINC 0.44
#define OP_FLT_JINC2_SINC 0.82
const float op_flt_pi = 3.1415926535897932384626433832795;
const float op_flt_wa = OP_FLT_JINC2_WINDOW_SINC * op_flt_pi;
const float op_flt_wb = OP_FLT_JINC2_SINC * op_flt_pi;

float op_flt_resampler(float x) { return x == 0.0 ? op_flt_wa * op_flt_wb : sin(x * op_flt_wa) * sin(x * op_flt_wb) / (x * x); }

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    for (int i = 0; i < 16; i++) { at[i] = ivec2(i & 3, i >> 2) - 1; w[i] = op_flt_resampler(distance(vec2(at[i]), f)); }
}
