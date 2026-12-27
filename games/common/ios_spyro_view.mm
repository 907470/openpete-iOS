// games/common/ios_spyro_view.mm - see ios_spyro_view.h.
//
// A capture is the avatar's projected triangles for each drawn frame (player.c's cap_tri: three
// screen-space vertices with view depth, texture coordinates, packed colours and the texture page
// and palette each triangle used) plus a 1024x512 VRAM snapshot. The triangles are drawn with a
// depth buffer, textured by decoding each (page, palette) pair out of the snapshot once at load.
#import "ios_spyro_view.h"
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <math.h>
#include <string.h>
#include <map>
#include <tuple>
#include <vector>

namespace {
struct Vtx { float x, y, z, u, v, slice, r, g, b, tex; };   // 40 bytes
struct Frame { uint32_t first, count; };                    // vertex range
struct Clip { std::vector<Frame> frames; float cx, cy; };
struct Uniforms { float offset[2]; float scale[2]; };

const float kFps = 30.0f;
const float kPxToNdc = 0.0045f;       // 100 capture pixels = 0.45 of the screen height
const float kSpeed = 0.07f;           // NDC per second across the screen

NSString* const kShader = @R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Vtx { float x, y, z, u, v, slice, r, g, b, tex; };
struct U { float2 offset; float2 scale; };
struct VOut { float4 pos [[position]]; float2 uv; float slice [[flat]]; float3 col; float tex [[flat]]; };
vertex VOut spy_vs(uint vid [[vertex_id]], const device Vtx* v [[buffer(0)]], constant U& u [[buffer(1)]]) {
    Vtx p = v[vid];
    VOut o;
    o.pos = float4(u.offset.x + p.x * u.scale.x, u.offset.y - p.y * u.scale.y,
                   clamp((p.z - 400.0) / 3500.0, 0.0, 1.0) * 0.9 + 0.05, 1.0);
    o.uv = float2(p.u, p.v);
    o.slice = p.slice; o.col = float3(p.r, p.g, p.b); o.tex = p.tex;
    return o;
}
fragment float4 spy_fs(VOut in [[stage_in]], texture2d_array<float> tex [[texture(0)]]) {
    constexpr sampler s(filter::nearest, address::clamp_to_edge);
    if (in.tex > 0.5) {
        float4 t = tex.sample(s, in.uv, uint(in.slice + 0.5));
        if (t.a < 0.5) discard_fragment();
        return float4(min(t.rgb * in.col * 2.0, 1.0), 1.0);
    }
    return float4(in.col, 1.0);
}
)MSL";
}  // namespace

@implementation OPSpyroView {
    CAMetalLayer* _layer;
    id<MTLDevice> _dev;
    id<MTLCommandQueue> _q;
    id<MTLRenderPipelineState> _ps;
    id<MTLDepthStencilState> _ds;
    id<MTLTexture> _depth, _atlas;
    id<MTLBuffer> _vbuf;
    std::vector<Clip> _clips;
    std::vector<std::pair<int, int>> _seq;   // (clip, repeats), played in turn
    CADisplayLink* _link;
    double _t0;
    BOOL _ready, _loaded;
}

+ (Class)layerClass { return CAMetalLayer.class; }

- (instancetype)initWithFrame:(CGRect)f {
    if ((self = [super initWithFrame:f])) {
        self.userInteractionEnabled = NO;
        self.opaque = NO;
        self.backgroundColor = UIColor.clearColor;
        _layer = (CAMetalLayer*)self.layer;
        _layer.opaque = NO;
        _dev = MTLCreateSystemDefaultDevice();
        if (!_dev) return self;
        _layer.device = _dev;
        _layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        _layer.framebufferOnly = YES;
        _q = [_dev newCommandQueue];
        NSError* err = nil;
        id<MTLLibrary> lib = [_dev newLibraryWithSource:kShader options:nil error:&err];
        if (!lib) { NSLog(@"spyro shader: %@", err); return self; }
        MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
        pd.vertexFunction = [lib newFunctionWithName:@"spy_vs"];
        pd.fragmentFunction = [lib newFunctionWithName:@"spy_fs"];
        pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        pd.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        _ps = [_dev newRenderPipelineStateWithDescriptor:pd error:&err];
        MTLDepthStencilDescriptor* dd = [MTLDepthStencilDescriptor new];
        dd.depthCompareFunction = MTLCompareFunctionLess;
        dd.depthWriteEnabled = YES;
        _ds = [_dev newDepthStencilStateWithDescriptor:dd];
        _ready = _ps && _ds;
        if (!_ready) NSLog(@"spyro pipeline: %@", err);
    }
    return self;
}

- (BOOL)hasSpyro { return _ready && _loaded; }

// One 256x256 slab for a texture page + palette, decoded from the VRAM snapshot.
static void decodeSlab(const uint16_t* vram, int tpx, int tpy, int clx, int cly, int bpp, uint8_t* out) {
    for (int v = 0; v < 256; v++)
        for (int u = 0; u < 256; u++) {
            int y = tpy + v;
            if (y < 0 || y >= 512) { memset(out + (v * 256 + u) * 4, 0, 4); continue; }
            uint16_t c;
            if (bpp == 4) {
                uint16_t w = vram[y * 1024 + ((tpx + (u >> 2)) & 1023)];
                c = vram[(cly & 511) * 1024 + ((clx + ((w >> ((u & 3) * 4)) & 15)) & 1023)];
            } else if (bpp == 8) {
                uint16_t w = vram[y * 1024 + ((tpx + (u >> 1)) & 1023)];
                c = vram[(cly & 511) * 1024 + ((clx + ((w >> ((u & 1) * 8)) & 255)) & 1023)];
            } else {
                c = vram[y * 1024 + ((tpx + u) & 1023)];
            }
            uint8_t* p = out + (v * 256 + u) * 4;
            p[0] = (uint8_t)(((c >> 10) & 31) * 255 / 31);   // BGRA
            p[1] = (uint8_t)(((c >> 5) & 31) * 255 / 31);
            p[2] = (uint8_t)((c & 31) * 255 / 31);
            p[3] = c ? 255 : 0;
        }
}

- (BOOL)loadFolder:(NSString*)dir {
    if (!_ready) return NO;
    NSData* vd = [NSData dataWithContentsOfFile:[dir stringByAppendingPathComponent:@"vram.bin"]];
    if (vd.length < 1024 * 512 * 2) return NO;
    const uint16_t* vram = (const uint16_t*)vd.bytes;
    // The flight: the transition's dive, a banked glide, then the wing flap a few times.
    const struct { int anim, reps; } plan[] = { {0x16, 1}, {0x11, 1}, {0x07, 3} };
    std::map<std::tuple<int, int, int, int, int>, int> slabs;
    std::vector<uint8_t> atlasData;
    std::vector<Vtx> verts;
    _clips.clear(); _seq.clear();
    for (auto& pl : plan) {
        NSString* name = [NSString stringWithFormat:@"spyro_anim_%02X.cap", pl.anim];
        NSData* d = [NSData dataWithContentsOfFile:[dir stringByAppendingPathComponent:name]];
        const uint8_t* b = (const uint8_t*)d.bytes;
        size_t n = d.length;
        if (n < 17 || memcmp(b, "OPSPYCAP1", 9) != 0) continue;
        uint32_t nf; memcpy(&nf, b + 13, 4);
        size_t o = 17;
        Clip clip; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        size_t vstart = verts.size();
        for (uint32_t fi = 0; fi < nf && o + 4 <= n; fi++) {
            uint32_t cnt; memcpy(&cnt, b + o, 4); o += 4;
            if (o + (size_t)cnt * 72 > n) break;
            Frame fr; fr.first = (uint32_t)verts.size(); fr.count = 0;
            for (uint32_t k = 0; k < cnt; k++, o += 72) {
                const uint8_t* t = b + o;
                float sx[3], sy[3], vz[3]; int16_t u[3], v[3]; uint32_t rgb[3]; int16_t pg[4]; uint8_t fl[4];
                memcpy(sx, t, 12); memcpy(sy, t + 12, 12); memcpy(vz, t + 24, 12);
                memcpy(u, t + 36, 6); memcpy(v, t + 42, 6); memcpy(rgb, t + 48, 12);
                memcpy(pg, t + 60, 8); memcpy(fl, t + 68, 4);
                int slab = 0;
                if (fl[1]) {
                    auto key = std::make_tuple((int)pg[0], (int)pg[1], (int)pg[2], (int)pg[3], (int)fl[0]);
                    auto it = slabs.find(key);
                    if (it == slabs.end()) {
                        if (slabs.size() >= 64) continue;
                        slab = (int)slabs.size();
                        slabs[key] = slab;
                        atlasData.resize((size_t)(slab + 1) * 256 * 256 * 4);
                        decodeSlab(vram, pg[0], pg[1], pg[2], pg[3], fl[0], atlasData.data() + (size_t)slab * 256 * 256 * 4);
                    } else slab = it->second;
                }
                for (int j = 0; j < 3; j++) {
                    Vtx p;
                    p.x = sx[j]; p.y = sy[j]; p.z = vz[j];
                    p.u = (u[j] + 0.5f) / 256.0f; p.v = (v[j] + 0.5f) / 256.0f; p.slice = (float)slab;
                    p.r = (rgb[j] & 255) / 255.0f; p.g = ((rgb[j] >> 8) & 255) / 255.0f; p.b = ((rgb[j] >> 16) & 255) / 255.0f;
                    p.tex = fl[1] ? 1.0f : 0.0f;
                    verts.push_back(p);
                    x0 = fminf(x0, sx[j]); x1 = fmaxf(x1, sx[j]); y0 = fminf(y0, sy[j]); y1 = fmaxf(y1, sy[j]);
                }
                fr.count += 3;
            }
            clip.frames.push_back(fr);
        }
        if (clip.frames.size() < 3) { verts.resize(vstart); continue; }
        clip.cx = (x0 + x1) * 0.5f; clip.cy = (y0 + y1) * 0.5f;
        _seq.push_back({(int)_clips.size(), pl.reps});
        _clips.push_back(clip);
    }
    if (_clips.empty() || verts.empty() || slabs.empty()) return NO;
    // Re-centre each clip's vertices on its own bounding box centre.
    for (auto& c : _clips)
        for (auto& f : c.frames)
            for (uint32_t i = 0; i < f.count; i++) { verts[f.first + i].x -= c.cx; verts[f.first + i].y -= c.cy; }
    _vbuf = [_dev newBufferWithBytes:verts.data() length:verts.size() * sizeof(Vtx) options:MTLResourceStorageModeShared];
    MTLTextureDescriptor* td = [MTLTextureDescriptor new];
    td.textureType = MTLTextureType2DArray; td.pixelFormat = MTLPixelFormatBGRA8Unorm;
    td.width = 256; td.height = 256; td.arrayLength = slabs.size(); td.usage = MTLTextureUsageShaderRead;
    _atlas = [_dev newTextureWithDescriptor:td];
    for (NSUInteger s = 0; s < slabs.size(); s++)
        [_atlas replaceRegion:MTLRegionMake2D(0, 0, 256, 256) mipmapLevel:0 slice:s
                    withBytes:atlasData.data() + s * 256 * 256 * 4 bytesPerRow:256 * 4 bytesPerImage:0];
    _t0 = CACurrentMediaTime();
    _loaded = YES;
    NSLog(@"spyro: %zu clips, %zu triangles, %zu textures", _clips.size(), verts.size() / 3, slabs.size());
    return YES;
}

- (void)start {
    if (_link || !self.hasSpyro) return;
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    _link.preferredFramesPerSecond = 30;
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

- (void)stop { [_link invalidate]; _link = nil; }

- (void)layoutSubviews {
    [super layoutSubviews];
    CGFloat sc = MIN(self.window.screen.scale ?: UIScreen.mainScreen.scale, 2.0);
    _layer.contentsScale = sc;
    _layer.drawableSize = CGSizeMake(MAX(1, self.bounds.size.width * sc), MAX(1, self.bounds.size.height * sc));
}

- (void)tick:(CADisplayLink*)l {
    if (!self.hasSpyro || self.hidden || self.bounds.size.width < 1) return;
    double t = CACurrentMediaTime() - _t0;
    // Which clip and frame: the sequence loops, each clip played `reps` times.
    int total = 0;
    for (auto& s : _seq) total += (int)_clips[s.first].frames.size() * s.second;
    int tick = (int)(t * kFps) % total, ci = 0, fi = 0;
    for (auto& s : _seq) {
        int len = (int)_clips[s.first].frames.size() * s.second;
        if (tick < len) { ci = s.first; fi = tick % (int)_clips[s.first].frames.size(); break; }
        tick -= len;
    }
    const Frame& f = _clips[ci].frames[fi];
    CGSize ds = _layer.drawableSize;
    if (!_depth || _depth.width != ds.width || _depth.height != ds.height) {
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                    width:(NSUInteger)ds.width height:(NSUInteger)ds.height mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModePrivate;
        _depth = [_dev newTextureWithDescriptor:td];
    }
    id<CAMetalDrawable> drawable = [_layer nextDrawable];
    if (!drawable) return;
    // Across the screen from left to right, bobbing, then round again.
    float aspect = (float)(ds.width / ds.height), span = 2.0f * aspect + 1.2f;   // NDC-x units incl. margins
    (void)span;
    float cross = 2.8f / kSpeed;                                                 // seconds per crossing
    float ph = fmodf((float)t, cross) / cross;
    Uniforms u;
    u.offset[0] = -1.4f + 2.8f * ph;
    u.offset[1] = 0.38f + 0.04f * sinf((float)t * 1.1f);
    u.scale[0] = kPxToNdc / aspect; u.scale[1] = kPxToNdc;
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = drawable.texture;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.depthAttachment.texture = _depth;
    rp.depthAttachment.loadAction = MTLLoadActionClear;
    rp.depthAttachment.clearDepth = 1.0;
    rp.depthAttachment.storeAction = MTLStoreActionDontCare;
    id<MTLCommandBuffer> cb = [_q commandBuffer];
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:_ps];
    [e setDepthStencilState:_ds];
    [e setCullMode:MTLCullModeNone];
    [e setVertexBuffer:_vbuf offset:0 atIndex:0];
    [e setVertexBytes:&u length:sizeof u atIndex:1];
    [e setFragmentTexture:_atlas atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:f.first vertexCount:f.count];
    [e endEncoding];
    [cb presentDrawable:drawable];
    [cb commit];
}

- (void)dealloc { [_link invalidate]; }
@end
