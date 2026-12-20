// games/common/ios_sky_view.mm - see ios_sky_view.h.
//
// Constants follow the engine launcher's sky (core/launcher/launcher_sky.cpp): pan 2 deg/s,
// 90 deg horizontal field of view, 8 deg up, 8 s hold, 2.5 s crossfade, a vignette. Each layer
// draws its dome with a stencil that lets a pixel be written once (so overlapping triangles do
// not blend twice) and then fills what the dome leaves uncovered with the level's clear colour.
#import "ios_sky_view.h"
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <string>

namespace {
const float kPanDegPerSec = 2.0f, kHFov = 90.0f, kPitchDeg = 8.0f;
const double kHold = 8.0, kFade = 2.5, kIntro = 2.0;

struct Dome {
    std::string name;
    uint8_t bg[3];
    uint32_t nv = 0, nt = 0;
    id<MTLBuffer> vbuf, ibuf;
};

NSString* const kShader = @R"MSL(
#include <metal_stdlib>
using namespace metal;
struct U { float4x4 vp; float4 bg; float alpha; float vignette; float2 pad; };
struct VIn { short3 dir [[attribute(0)]]; uchar4 col [[attribute(1)]]; };
struct VOut { float4 pos [[position]]; float3 col; };
vertex VOut dome_vs(VIn in [[stage_in]], constant U& u [[buffer(1)]]) {
    VOut o;
    float3 d = float3(in.dir) / 32767.0;
    o.pos = u.vp * float4(d, 1.0);
    o.col = float3(in.col.rgb) / 255.0;
    return o;
}
vertex VOut fill_vs(uint vid [[vertex_id]], constant U& u [[buffer(1)]]) {
    float2 p = float2((vid << 1) & 2, vid & 2);
    VOut o;
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.col = u.bg.rgb;
    return o;
}
fragment float4 sky_fs(VOut in [[stage_in]], constant U& u [[buffer(1)]]) {
    float3 c = in.col;
    return float4(c, u.alpha);
}
)MSL";

struct Uniforms { float vp[16]; float bg[4]; float alpha; float vignette; float pad[2]; };

void perspective(float* m, float fovx, float aspect, float n, float f) {
    float tx = tanf(fovx * 0.5f), ty = tx / aspect;
    memset(m, 0, 16 * sizeof(float));
    m[0] = 1.0f / tx; m[5] = 1.0f / ty;
    m[10] = f / (f - n); m[11] = 1.0f; m[14] = -f * n / (f - n);   // column-major, w = z
}
void mul(float* o, const float* a, const float* b) {   // o = a * b, column-major
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k * 4 + rr] * b[c * 4 + k];
            r[c * 4 + rr] = s;
        }
    memcpy(o, r, sizeof r);
}
void viewRot(float* m, float yaw, float pitch) {   // rotate the world by -yaw about Y then -pitch about X
    float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    float ry[16] = {cy, 0, -sy, 0,  0, 1, 0, 0,  sy, 0, cy, 0,  0, 0, 0, 1};
    float rx[16] = {1, 0, 0, 0,  0, cp, -sp, 0,  0, sp, cp, 0,  0, 0, 0, 1};
    mul(m, rx, ry);
}
}  // namespace

@implementation OPSkyView {
    CAMetalLayer* _layer;
    id<MTLDevice> _dev;
    id<MTLCommandQueue> _q;
    id<MTLRenderPipelineState> _domePS, _fillPS;
    id<MTLDepthStencilState> _once;
    id<MTLTexture> _stencil;
    std::vector<Dome> _domes;
    std::vector<int> _bag;
    CADisplayLink* _link;
    int _cur, _next;
    double _t0, _layerT;   // clock start; seconds the current layer has been up
    double _last;
    double _fade;          // < 0 when holding, else seconds into the crossfade
    float _yaw;
    BOOL _ready;
    int _shown;
}

+ (Class)layerClass { return CAMetalLayer.class; }

- (instancetype)initWithFrame:(CGRect)f {
    if ((self = [super initWithFrame:f])) {
        self.userInteractionEnabled = NO;
        self.opaque = YES;
        _layer = (CAMetalLayer*)self.layer;
        _dev = MTLCreateSystemDefaultDevice();
        if (!_dev) return self;
        _layer.device = _dev;
        _layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        _layer.framebufferOnly = YES;
        _q = [_dev newCommandQueue];
        NSError* err = nil;
        id<MTLLibrary> lib = [_dev newLibraryWithSource:kShader options:nil error:&err];
        if (!lib) { NSLog(@"sky shader: %@", err); return self; }
        MTLVertexDescriptor* vd = [MTLVertexDescriptor new];
        vd.attributes[0].format = MTLVertexFormatShort3;  vd.attributes[0].offset = 0; vd.attributes[0].bufferIndex = 0;
        vd.attributes[1].format = MTLVertexFormatUChar4;  vd.attributes[1].offset = 6; vd.attributes[1].bufferIndex = 0;
        vd.layouts[0].stride = 9; vd.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
        MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
        pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        pd.colorAttachments[0].blendingEnabled = YES;
        pd.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        pd.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        pd.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
        pd.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorZero;
        pd.stencilAttachmentPixelFormat = MTLPixelFormatStencil8;
        pd.vertexFunction = [lib newFunctionWithName:@"dome_vs"];
        pd.fragmentFunction = [lib newFunctionWithName:@"sky_fs"];
        pd.vertexDescriptor = vd;
        _domePS = [_dev newRenderPipelineStateWithDescriptor:pd error:&err];
        pd.vertexDescriptor = nil;
        pd.vertexFunction = [lib newFunctionWithName:@"fill_vs"];
        _fillPS = [_dev newRenderPipelineStateWithDescriptor:pd error:&err];
        MTLDepthStencilDescriptor* dd = [MTLDepthStencilDescriptor new];
        MTLStencilDescriptor* sd = [MTLStencilDescriptor new];
        sd.stencilCompareFunction = MTLCompareFunctionEqual;
        sd.stencilFailureOperation = MTLStencilOperationKeep;
        sd.depthStencilPassOperation = MTLStencilOperationIncrementClamp;
        sd.readMask = 0xff; sd.writeMask = 0xff;
        dd.frontFaceStencil = sd; dd.backFaceStencil = sd;
        _once = [_dev newDepthStencilStateWithDescriptor:dd];
        _ready = _domePS && _fillPS && _once;
        if (!_ready) NSLog(@"sky pipeline: %@", err);
    }
    return self;
}

- (BOOL)hasSky { return _ready && !_domes.empty(); }

static uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

- (BOOL)loadDomes:(NSString*)path {
    if (!_ready) return NO;
    NSData* data = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
    const uint8_t* p = (const uint8_t*)data.bytes;
    size_t n = data.length, o = 12;
    if (n < 12 || memcmp(p, "OPDOMES1", 8) != 0) return NO;
    uint32_t count = rd32(p + 8);
    std::vector<Dome> out;
    for (uint32_t i = 0; i < count; i++) {
        if (o + 1 > n) break;
        size_t ln = p[o++];
        if (o + ln + 15 > n) break;
        Dome d;
        d.name.assign((const char*)p + o, ln);
        o += ln;
        d.nv = rd32(p + o); d.nt = rd32(p + o + 4);
        memcpy(d.bg, p + o + 12, 3);
        o += 15;
        size_t vb = (size_t)d.nv * 9, ib = (size_t)d.nt * 6;
        if (o + vb + ib > n) break;
        if (d.nv && d.nt) {
            d.vbuf = [_dev newBufferWithBytes:p + o length:vb options:MTLResourceStorageModeShared];
            d.ibuf = [_dev newBufferWithBytes:p + o + vb length:ib options:MTLResourceStorageModeShared];
            out.push_back(d);
        }
        o += vb + ib;
    }
    if (out.empty()) return NO;
    _domes = out;
    _bag.clear();
    _cur = [self drawNext];
    _next = -1;
    _shown = -1;
    _layerT = 0; _fade = -1; _yaw = (float)(arc4random_uniform(360)) * (float)M_PI / 180.0f;
    _t0 = CACurrentMediaTime(); _last = _t0;
    NSLog(@"sky: %zu domes loaded from %@", _domes.size(), path);
    return YES;
}

// A random level, never one twice in a row, through the whole set before it repeats.
- (int)drawNext {
    if (_bag.empty()) {
        for (int i = 0; i < (int)_domes.size(); i++) _bag.push_back(i);
        for (int i = (int)_bag.size() - 1; i > 0; i--) std::swap(_bag[i], _bag[arc4random_uniform(i + 1)]);
        if (_bag.size() > 1 && _bag.back() == _cur) std::swap(_bag.front(), _bag.back());
    }
    int v = _bag.back();
    _bag.pop_back();
    return v;
}

- (void)start {
    if (_link || !self.hasSky) return;
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    _link.preferredFramesPerSecond = 30;   // the sky pans slowly; keep the phone cool
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

- (void)showNext {
    if (_domes.size() > 1 && _fade < 0) _layerT = kHold;   // the next tick starts the fade
}

- (void)stop { [_link invalidate]; _link = nil; }

- (void)layoutSubviews {
    [super layoutSubviews];
    CGFloat s = self.window.screen.scale ?: UIScreen.mainScreen.scale;
    CGFloat sc = MIN(s, 2.0);   // half the pixels of a 3x phone screen: it is a backdrop
    _layer.contentsScale = sc;
    _layer.drawableSize = CGSizeMake(MAX(1, self.bounds.size.width * sc), MAX(1, self.bounds.size.height * sc));
}

- (void)tick:(CADisplayLink*)l {
    if (!self.hasSky || self.hidden || self.bounds.size.width < 1) return;
    double now = CACurrentMediaTime(), dt = MIN(now - _last, 0.1);
    _last = now;
    _yaw += kPanDegPerSec * (float)dt * (float)M_PI / 180.0f;
    _layerT += dt;
    if (_fade < 0) {
        if (_domes.size() > 1 && _layerT >= kHold) { _next = [self drawNext]; _fade = 0; }
    } else {
        _fade += dt;
        if (_fade >= kFade) { _cur = _next; _next = -1; _fade = -1; _layerT = 0; }
    }
    int shown = (_fade >= 0 && _fade >= kFade * 0.5) ? _next : _cur;
    if (shown != _shown && shown >= 0) {
        _shown = shown;
        if (self.levelChanged) self.levelChanged([NSString stringWithUTF8String:_domes[shown].name.c_str()]);
    }
    CGSize ds = _layer.drawableSize;
    if (!_stencil || _stencil.width != ds.width || _stencil.height != ds.height) {
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatStencil8
                                    width:(NSUInteger)ds.width height:(NSUInteger)ds.height mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModePrivate;
        _stencil = [_dev newTextureWithDescriptor:td];
    }
    id<CAMetalDrawable> drawable = [_layer nextDrawable];
    if (!drawable) return;
    float aspect = (float)(ds.width / ds.height), proj[16], rot[16], vp[16];
    perspective(proj, kHFov * (float)M_PI / 180.0f, aspect, 0.01f, 10.0f);
    viewRot(rot, _yaw, kPitchDeg * (float)M_PI / 180.0f);
    mul(vp, proj, rot);
    double since = now - _t0;
    float intro = (float)MIN(1.0, since / kIntro);   // the first level comes up from black

    id<MTLCommandBuffer> cb = [_q commandBuffer];
    for (int pass = 0; pass < (_fade < 0 ? 1 : 2); pass++) {
        const Dome& d = _domes[pass == 0 ? _cur : _next];
        float a = pass == 0 ? 1.0f : (float)MIN(1.0, _fade / kFade);
        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = drawable.texture;
        rp.colorAttachments[0].loadAction = pass == 0 ? MTLLoadActionClear : MTLLoadActionLoad;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.stencilAttachment.texture = _stencil;
        rp.stencilAttachment.loadAction = MTLLoadActionClear;
        rp.stencilAttachment.clearStencil = 0;
        rp.stencilAttachment.storeAction = MTLStoreActionDontCare;
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
        Uniforms u;
        memcpy(u.vp, vp, sizeof vp);
        for (int k = 0; k < 3; k++) u.bg[k] = d.bg[k] / 255.0f;
        u.bg[3] = 1;
        u.alpha = a * (pass == 0 ? intro : 1.0f);
        u.vignette = 0.25f; u.pad[0] = u.pad[1] = 0;
        [e setCullMode:MTLCullModeNone];
        [e setDepthStencilState:_once];
        [e setStencilReferenceValue:0];
        [e setRenderPipelineState:_domePS];
        [e setVertexBuffer:d.vbuf offset:0 atIndex:0];
        [e setVertexBytes:&u length:sizeof u atIndex:1];
        [e setFragmentBytes:&u length:sizeof u atIndex:1];
        [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:d.nt * 3 indexType:MTLIndexTypeUInt16
                     indexBuffer:d.ibuf indexBufferOffset:0];
        // What the dome leaves uncovered takes the level's clear colour.
        [e setRenderPipelineState:_fillPS];
        [e setVertexBytes:&u length:sizeof u atIndex:1];
        [e setFragmentBytes:&u length:sizeof u atIndex:1];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [e endEncoding];
    }
    [cb presentDrawable:drawable];
    [cb commit];
}

- (void)dealloc { [_link invalidate]; }
@end
