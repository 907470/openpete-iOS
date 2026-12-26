#!/usr/bin/env bash
#
# live_present_mods.sh - the filter mods of check_live_present_ab.sh's rows.
# SOURCED, not executed.
#
#   lp_write_mod NAME DIR   write mod NAME into DIR/NAME; returns 1 for a
#                           name this file does not hold
#
# The filters read neither time nor the last present, so a run repeats.

lp_write_mod() {
    local d="$2/$1"
    case "$1" in
        ab-filter-taps|ab-filter-rect) mkdir -p "$d/src" "$d/shaders" || return 1;;
        *) return 1;;
    esac
    cat >"$d/mod.toml" <<TOML
[mod]
id = "$1"
name = "Live-present filter: $1"
version = "0.1.0"
game    = ["spyro-1", "spyro-2", "spyro-3"]
api     = 1
state    = "none"
runahead = "pure"
sim_mutative = false
TOML
    "_lp_${1//-/_}" "$d"
}

_lp_ab_filter_taps() {  # mod directory
    cat >"$1/src/taps.c" <<'CEOF'
/* One SCENE pass and two COMPOSITE passes, each sampling its input at pixel
 * corners. The first pass of a point reads the window image, a second pass
 * the first one's target, so both ways a filter's input is bound show. */
#include <openpete_mod_api.h>

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    static const int points[3] = { OP_POSTFX_SCENE, OP_POSTFX_COMPOSITE, OP_POSTFX_COMPOSITE };
    int armed = 0;
    const int frag = api->shader_register(self, "shaders/taps.frag");
    for (int i = 0; frag >= 0 && i < 3; i++) {
        const int fx = api->postfx_register(self, frag, points[i], i);
        if (fx < 0) continue;
        api->postfx_enable(self, fx, 1);
        armed++;
    }
    api->log(self, OP_MOD_LOG_INFO, armed == 3 ? "ab-filter-taps: 3 passes armed" : "ab-filter-taps: not armed");
    return 0;
}
CEOF
    cat >"$1/shaders/taps.frag" <<'GLSL'
#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_POSTFX_STAGE_FRAGMENT 1
#include "openpete_shader_api.glsl"

/* A quarter pixel off the centre on both axes: a linear sampler weights four
 * pixels, a nearest one returns one of them. */
void main() {
    op_color = vec4(texture(op_prev_pass, op_uv + 0.25 / op_resolution).rgb, 1.0);
}
GLSL
}

_lp_ab_filter_rect() {  # mod directory
    cat >"$1/src/rect.c" <<'CEOF'
/* A SCENE and a COMPOSITE pass that print op_scene_rect and op_scene_grid
 * into two rows of bands. */
#include <openpete_mod_api.h>

/* std140 mirror of rect.frag's block. */
typedef struct { float top; } rect_params_t;

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    static const int points[2] = { OP_POSTFX_SCENE, OP_POSTFX_COMPOSITE };
    static const float top[2] = { 0.70f, 0.85f };
    int armed = 0;
    const int frag = api->shader_register(self, "shaders/rect.frag");
    for (int i = 0; frag >= 0 && i < 2; i++) {
        const int fx = api->postfx_register(self, frag, points[i], 0);
        if (fx < 0) continue;
        const rect_params_t p = { top[i] };
        api->postfx_set_uniforms(self, fx, &p, sizeof p);
        api->postfx_enable(self, fx, 1);
        armed++;
    }
    api->log(self, OP_MOD_LOG_INFO, armed == 2 ? "ab-filter-rect: 2 passes armed" : "ab-filter-rect: not armed");
    return 0;
}
CEOF
    cat >"$1/shaders/rect.frag" <<'GLSL'
#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_POSTFX_STAGE_FRAGMENT 1
#include "openpete_shader_api.glsl"

layout(set = 3, binding = 1, std140) uniform rect_params {
    float top;   /* upper edge of this pass's row of bands, in uv */
};

/* Eight bands across a tenth of the height: the four terms of op_scene_rect,
 * then of op_scene_grid over 512. Red holds the term in steps of 1/255, green
 * the rest within a step, so a change of 1/65025 shows. */
void main() {
    vec3 c = texture(op_prev_pass, op_uv).rgb;
    if (op_uv.y >= top && op_uv.y < top + 0.1) {
        int k = clamp(int(op_uv.x * 8.0), 0, 7);
        float v = k < 4 ? op_scene_rect[k] : op_scene_grid[k - 4] / 512.0;
        float s = clamp(v, 0.0, 1.0) * 255.0;
        c = vec3(floor(s) / 255.0, fract(s), 0.0);
    }
    op_color = vec4(c, 1.0);
}
GLSL
}
