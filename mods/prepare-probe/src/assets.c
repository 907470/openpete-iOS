/* assets.c - with gen.assets = 1 the step also makes what the engine looks up
 * for a mod: a texture of its own, a texture and a sound that replace the
 * game's, a track, a sound that the entry plays, a shader with an include
 * that the entry registers, and a level's data as the disc holds it. A file of
 * the same path in the mod's folder is used in place of each. gen.assets = 2
 * leaves the game's sound and the level out, 3 adds a track list, and 4 makes a
 * texture filter alone. The names and the disc's layout are Spyro 1's. */
#include "prepare/gen.h"
#include "openpete_mod_prepare.h"

#include <stdlib.h>
#include <string.h>

/* Colour bytes of the made images' one square, whose side is the image's. */
#define SIDE 4u
#define ROW (1u + SIDE * 4u)
#define RAW (SIDE * ROW)

/** @brief Append a 32-bit value, high byte first. */
static uint8_t* put32(uint8_t* p, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) *p++ = (uint8_t)(v >> s);
    return p;
}

/** @brief Append a PNG chunk with its length and check value. */
static uint8_t* chunk(uint8_t* p, const char* type, const uint8_t* data, uint32_t n) {
    p = put32(p, n);
    const uint8_t* const from = p;
    memcpy(p, type, 4);
    if (n) memcpy(p + 4, data, n);
    p += 4 + n;
    uint32_t crc = 0xFFFFFFFFu;
    for (const uint8_t* b = from; b < p; b++) {
        crc ^= *b;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return put32(p, ~crc);
}

/** @brief Write a square image of one colour, its data stored without compression.
 * @return output_write's result. */
static int image(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* name) {
    static const uint8_t k_sign[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    uint8_t out[256], head[13], data[11 + RAW], *p = data;
    uint32_t a = 1, b = 0;
    put32(put32(head, SIDE), SIDE);
    memcpy(head + 8, "\x08\x06\0\0", 5);
    memcpy(p, "\x78\x01\x01", 3);
    p[3] = (uint8_t)RAW;
    p[4] = (uint8_t)(RAW >> 8);
    p[5] = (uint8_t)~p[3];
    p[6] = (uint8_t)~p[4];
    p += 7;
    for (uint32_t i = 0; i < RAW; i++) {
        *p = (uint8_t)(i % ROW == 0 ? 0 : 200);
        a = (a + *p++) % 65521u;
        b = (b + a) % 65521u;
    }
    put32(p, b << 16 | a);
    memcpy(out, k_sign, sizeof k_sign);
    p = chunk(out + sizeof k_sign, "IHDR", head, sizeof head);
    p = chunk(p, "IDAT", data, sizeof data);
    p = chunk(p, "IEND", NULL, 0);
    return api->output_write(self, name, out, (uint64_t)(p - out));
}

/** @brief Write a tenth of a second of a square wave as a WAV file.
 * @return output_write's result. */
static int sound(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* name) {
    static const uint8_t k_head[44] = "RIFF\x94\x08\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\x22\x56\0\0\x44\xAC\0\0\x02\0\x10\0"
                                      "data\x70\x08";
    uint8_t out[sizeof k_head + 2160];
    memcpy(out, k_head, sizeof k_head);
    for (size_t i = 0; i < 1080; i++) {
        out[sizeof k_head + 2 * i] = 0;
        out[sizeof k_head + 2 * i + 1] = i / 25 % 2 ? 0x10 : 0xF0;
    }
    return api->output_write(self, name, out, sizeof out);
}

/* The user data of a raw sector, and where it starts. */
#define USER 2048u
#define USER_AT 24u
/* The sector of WAD.WAD, and in its first one the row of the level the first demo plays: offset and length of its data. */
#define WAD_LBA 37u
#define WAD_ROW (72u + 1u * 16u + 8u)
#define LEVEL_MAX (8u << 20)

/** @brief Read a little-endian 32-bit value. */
static uint32_t get32(const uint8_t* p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/** @brief Write the data of level 11, read from the player's disc.
 * @return 0, or -1 when a call fails. */
static int level(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    uint8_t raw[SECTOR];
    if (api->read_sector(self, api->game_id(self), WAD_LBA, raw) != 0) return -1;
    const uint32_t at = get32(raw + USER_AT + WAD_ROW), len = get32(raw + USER_AT + WAD_ROW + 4);
    uint8_t* const data = len && len <= LEVEL_MAX ? (uint8_t*)malloc(len + USER) : NULL;
    int rc = data ? 0 : -1;
    for (uint32_t done = 0; rc == 0 && done < len; done += USER) {
        rc = api->read_sector(self, api->game_id(self), WAD_LBA + (at + done) / USER, raw);
        memcpy(data + done, raw + USER_AT, USER);
    }
    if (rc == 0) rc = api->output_write(self, "assets/wad/level11.data.bin", data, len);
    free(data);
    return rc;
}

int probe_assets_make(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    static const char k_shader[] = "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
                                   "#include \"openpete_psx_material.glsl\"\n#include \"probe_part.glsl\"\n"
                                   "vec4 op_material(vec4 base) { return vec4(probe_part(base.rgb), base.a); }\n";
    static const char k_part[] = "vec3 probe_part(vec3 c) { return c * vec3(0.5, 1.0, 0.5); }\n";
    static const char k_filter[] = "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { w[0] = 1.0; }\n";
    static const char k_list[] = "20 named.wav\n";
    const int which = (int)api->config_int(self, "gen.assets", 0);
    if (which == 4) return api->output_write(self, "shaders/made.glsl", k_filter, sizeof k_filter - 1);
    int rc = image(api, self, "assets/textures/own/0f21.png");
    if (rc == 0) rc = image(api, self, "assets/textures/title_ui.png");
    if (rc == 0 && which != 2) rc = sound(api, self, "assets/sfx/spyroCharge.wav");
    if (rc == 0 && which != 2) rc = level(api, self);
    if (rc == 0 && which == 3) rc = api->output_write(self, "assets/music/manifest.txt", k_list, sizeof k_list - 1);
    if (rc == 0) rc = sound(api, self, "assets/sfx/own/probe.wav");
    if (rc == 0) rc = sound(api, self, "assets/music/track_20.wav");
    if (rc == 0) rc = sound(api, self, "assets/music/named.wav");
    if (rc == 0) rc = api->output_write(self, "shaders/probe.frag", k_shader, sizeof k_shader - 1);
    if (rc == 0) rc = api->output_write(self, "shaders/probe_part.glsl", k_part, sizeof k_part - 1);
    return rc;
}
