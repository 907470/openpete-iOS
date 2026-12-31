# Textures

`assets/textures/<name>.png` replaces one texture in the native renderer.
Nothing here reaches guest RAM: every substitution happens on the host
side, so a texture-only mod is non-mutative.

When several enabled mods ship the same file, the mod listed later in
`enabled.txt` wins. Mod roots outrank the base asset directory and the
player's own data directory.

Three name forms match:

| Form | Matches |
|---|---|
| `<label>-s<chash>-<bx>x<by>+<bw>x<bh>-<phash>-<bpp>bpp.png` (sprite form) | The texels of one box of any upload: the content hash (XXH3-64 of the box's texels row by row, one byte per palette index at 4 and 8 bpp, the texel's two bytes at 16 bpp), the texel box within the upload, the palette hash (XXH3-64 of the full 16- or 256-entry CLUT row, 0 at 16 bpp), and the bit depth. `s` marks the form. |
| `<label>-<thash>-<bx>x<by>+<bw>x<bh>-<phash>-<bpp>bpp.png` (block form) | One upload's texels at a box: the upload hash (XXH3-64 of every texel of the `LoadImage` upload the texture arrived in), then the box, palette hash and depth as above. |
| `<name>.png` | A symbolic identity the game layer annotates: the 512x256 title-screen UI atlas is `title_ui` on Spyro 1 and `ui_atlas` on Spyro 2 and 3. |

The label is the draw's scene category and is ignored by the matcher; a
name may omit it and open with the hash field. Hashes are 16 hex digits.

The upload hash covers the whole upload, not the box. Spyro 2 and 3 load
each level's textures, the HUD sprites among them, as 512x256 blocks, so a
block-form name is a per-level name. A sprite-form file serves every
upload whose texels at its box hash to its content hash, so one file
covers a sprite in every level that loads it unchanged at the same place
in its block. The box is a position inside the upload: the same art at
another position is another file (the Spyro 3 gem counter sits at three
positions over four levels). The content hash cannot be written by hand;
take it from a dump.

A file serves a draw whose texel box lies inside the file's box, with the
same palette hash and depth. Symbolic files are tried first. Block-form
and sprite-form files then compete in one contest, in this order:

1. The smaller box wins, measured as the file's box joined with the
   draw's box. A 2D sprite's draw box leaves out the right column and
   bottom row its edges reach but the PSX GPU never draws, and the join
   puts them back, so a `193x21` block file from an earlier dump and a
   `192x20` sprite file of the same sprite tie.
2. The later source wins (mods over the player's folder over the shipped
   folder, later mods over earlier ones).
3. In one source, the block form wins: a block-form name beside a sprite
   file at the same box overrides it in that one level.
4. The file whose own box is smaller wins, then the file read later.

Versions up to v0.5.1 read a sprite-form name as a symbolic name and serve
nothing for it, without a log line; a mod that must serve on them ships
both forms. The migration of a per-level pack is on
[Texture packs](../user/customizing/texture-packs.md#packs-made-by-earlier-versions).

To obtain the names, run the game with `OPENPETE_TEXPACK_DUMP_DIR=<dir>`
set: every texture drawn is decoded from VRAM and written once under its
sprite-form name, and `<dir>/index.tsv` gets one line per file, the
sprite-form name, a tab, and the block-form name of the upload it was
dumped from. A re-dump into a folder that already holds files keeps the
earlier lines whose file still exists, so the index covers every level
dumped there, and a file another level's line names is never removed. An
edited file is neither overwritten nor removed; the log names the first one
found, and deleting the file has the original dumped again.
Screen-space 2D draws are written with each texel replicated to square
pixels, so a dump can be edited at its displayed aspect and dropped back
in unchanged. World textures are written at 1:1.

A re-dump into a folder of block-form files adds sprite-form files beside
them; the contest above decides between the two. A 2D sprite that an
older dump wrote as one file can be written as several where two sprites'
boxes shared only the column or row their draws never reach. On Spyro 3
three HUD files split this way: Sunny Villa `72x48+25x33` into
`72x48+24x16` and `72x64+24x16`; Molten Crater `0x174+49x43` into
`0x174+48x30` and `0x204+24x12`, and `224x153+32x21` into `224x153+31x20`
and `255x153+1x20`. The old file still serves every part inside its box.
HUD tiles flush with their upload's bottom edge resolved to no entry up
to v0.5.1, so they were neither dumped nor served: Spyro 2's three 16 bpp
`128x120` tiles at `0x0`, `128x0` and `256x0`, and Spyro 3's four 16 bpp
`128x216` tiles at `0x0`, `128x0`, `256x0` and `384x0`.

A replacement image is sampled at its own resolution, so a larger PNG is
an HD replacement. Fogged replacement texels blend toward the level's
fog colours; a pack whose art re-grades a level retargets that blend with
`api->texpack_fog_shift`.

`assets/textures/own/<hexid>.png` registers a texture under an ID the
mod chooses, for models the mod installs itself. The directory is read
once, when the mod loads.

`api->texture_register(self, id, rgba, w, h)` is the code form, for
pixels the mod builds at run time (decoded from a disc, generated, or
read from its own data). It copies `w` x `h` RGBA8 pixels, rows top to
bottom, at most 1024 on a side, and is legal from any context, including
a thread the mod starts: the renderer draws either the previous image
or the whole new one. Registering an ID again replaces the image for
every face that selects it.

A face selects an own texture with [tpage](glossary.md#tpage) mode bits
(`attr >> 7 & 3`) equal to 3, a mode the PSX reserves, and the ID in the
[CLUT](glossary.md#clut) halfword. Only the native renderer draws these
faces. A face whose ID has no registration draws nothing, on models and
terrain alike, so register before the faces that select the ID are on
screen.

Texel alpha, on models and terrain: below 128 the texel is transparent;
128 to 191 is the PSX semi-transparent texel, which blends at the face's
rate on a blended face and draws opaque on an opaque one; 192 and above is
opaque. Texels modulate with the face's corner colours as stock texels do:
texel * colour / 128. Filtering is linear.

## Model faces

A model face's UVs are texel coordinates into the image. The selection
works on the textured faces of models on all three games: on Spyro 1 the
faceblock records' texture words, on Spyro 2 and 3 the texture words of
both model kinds, the animated models and the simple ones. On Spyro 2 and
3 the first word after a textured record's two face words holds the CLUT
halfword (`u0 | v0 << 8 | id << 16`) and the second the tpage halfword
(`u1 | v1 << 8 | tpage << 16`, the blend flag in bit 31).

## Terrain faces

A terrain face takes its texture from the level's
[Tiledef](glossary.md#tiledef) entries, on all three games. An entry
selects an own texture with tpage `0x180` (mode bits 3) and the ID in its
CLUT halfword: `word0 = u0 | v0 << 8 | id << 16`,
`word1 = u1 | v1 << 8 | tpage << 16`. A blended face takes the
semi-transparency rate in tpage bits 5-6 (`0x180 | abr << 5`); on Spyro 2
and 3 the face is blended by tpage bit 15 (`0x8180 | abr << 5`), on Spyro
1 by its face word 2 bit 7. (u0, v0) is the top-left corner and
(u1, v1) the second corner each game's stock tiles store there: top-right
on Spyro 1, bottom-right on Spyro 2 and 3. Selection is per entry, so
every face whose tile index names the entry draws the image.

UVs are not texel coordinates on terrain. They count units of a fixed
extent that spans the whole image, whatever its size: 32 for the
low-detail (LQ) entries, 64 for the high-detail (HQ) entries.

| Game | Entry | Extent | Whole-image entry |
|---|---|---|---|
| Spyro 1 | LQ far and near halves, `m_LQTexturePointer + tile * 16`, `+ 8` | 32 | u0 = v0 = 0, u1 = 31, v1 = 0 |
| Spyro 1 | HQ record, `m_HQTexturePointer + tile * 168`: the base entry, the four 2x2 quadrant entries at `+8`, the sixteen 4x4 cell entries at `+40` | 64 | quadrant q at u0 = 32 (q & 1), v0 = 32 (q >> 1), u1 = u0 + 31; cell c at quadrant q = c >> 2, sub-cell s = c & 3, u0 = 32 (q & 1) + 16 (s & 1), v0 = 32 (q >> 1) + 16 (s >> 1), u1 = u0 + 15 |
| Spyro 2, 3 | LQ far and near halves: the table at environment header `+0x20`, `+ tile * 48`, `+ 8` | 32 | u0 = v0 = 0, u1 = v1 = 31 |
| Spyro 2, 3 | HQ quadrant entries at `+0x10` of the same 48 bytes | 64 | quadrant q at u0 = 32 (q & 1), v0 = 32 (q >> 1), u1 = u0 + 31, v1 = v0 + 31 |

So a 64x64, 32x16 or 16x32 image fills a tile the same way a 32x32 one
does, and the HQ record's quadrants and cells draw their sub-rects of it.
A UV past the extent draws the image's edge texels. The orientation bits
of `word1 >> 25` rotate and flip the corners as on a stock tile.

An entry that reads the game's VRAM instead of an own texture should start
its art at a multiple of 32 texels in u and v (16 for a cell): off that grid
no [texture filter](glossary.md#texture-filter) reaches the tile, and single
pixels along its edges can show the texels beside its art.

The texture has no palette. Where the game would fade a stock texture on
the same face through its fogged palette steps, an own texture fades
toward the neutral texel instead, at which the face draws its corner
colours:

| `--fog` | An own-textured terrain face |
|---|---|
| `classic` | fades per pixel along the curve the palette steps follow, as a texture-pack replacement does; on a heavy-fog level under `--lod extended`, one step per face, as stock |
| `per-pixel` | fades per pixel along the same curve |
| `off` | does not fade |

Re-registering an ID reaches the terrain faces that select it by the next
[present](glossary.md#present). Rewriting a tile's LQ entry makes its faces
read the LQ entry and the HQ record again by the next present; an HQ
record rewritten alone is read again only where terrain draws through the
CPU path. The terrain cache holds one entry per ID and one per
texture-pack replacement, up to 65535 per level, and packs their images
into an atlas 2048 texels wide that grows in height as the level needs,
up to 16384 rows (128 MiB) or the GPU's image limit. While the atlas
grows, the faces of an image that did not fit draw through the slower CPU
path for a few presents.

`--texpack-dir DIR` or `OPENPETE_TEXPACK_DIR` points the base pack at a
directory outside any mod; mod roots always join it.
