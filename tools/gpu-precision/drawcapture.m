// drawcapture: interposed (DYLD_INSERT_LIBRARIES) into the process that renders (actool's AssetCatalogAgent-AssetRuntime):
// records what replay.swift needs to draw one pipeline again, alone, with the same inputs:
//   - every library compiled from source at run time: $DRAWCAP_DIR/src-<n>.metal, its options in src-<n>.opts;
//   - every function made from those libraries, with its constant values (funcs.txt);
//   - every sampler state's descriptor and every render pipeline's descriptor (samplers.txt, pipelines.txt);
//   - with $DRAWCAP_PASS=<W>x<H>, every draw (up to $DRAWCAP_MAX) of the first render pass whose colour attachment 0 is
//     that size, those without a fragment function too, each with the pass's depth and stencil attachment
//     (`dsattachment`), for replaypass.swift; otherwise
//   - the first $DRAWCAP_MAX (default 2) draws whose fragment function's name contains $DRAWCAP_FS: the encoder's
//     state at the draw (draw-<k>.txt), the bytes and buffer contents it binds (draw-<k>-*.bin), its textures and its
//     colour attachments after the pass (draw-<k>-tex*.raw, draw-<k>-out*.raw), and the attachments before the pass when
//     it loads them (draw-<k>-in*.raw).
// Build without ARC (-fno-objc-arc). Public Metal API only.
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <unistd.h>

static NSString *dir(void) { return [NSString stringWithUTF8String:getenv("DRAWCAP_DIR")]; }
static void appendTo(NSString *name, NSString *line) {
    NSString *p = [dir() stringByAppendingPathComponent:name];
    FILE *f = fopen(p.UTF8String, "a"); if (f) { fprintf(f, "%s\n", line.UTF8String); fclose(f); }
}
static void swizzle(Class c, SEL s, IMP n, IMP *o) {
    Method m = class_getInstanceMethod(c, s);
    if (m && !*o) { *o = method_getImplementation(m); method_setImplementation(m, n); }
}
static char kName, kText, kConst, kState, kPending, kHooked;
static int libraries, draws;
static id passEncoder;   /* the encoder $DRAWCAP_PASS chose */

// ---- libraries, functions, constants
static NSString *optionsText(MTLCompileOptions *o) {
    NSMutableString *s = [NSMutableString string];
    [s appendFormat:@"languageVersion %lu\n", (unsigned long)o.languageVersion];
    [s appendFormat:@"mathMode %ld\n", (long)o.mathMode];
    [s appendFormat:@"mathFloatingPointFunctions %ld\n", (long)o.mathFloatingPointFunctions];
    [s appendFormat:@"preserveInvariance %d\n", o.preserveInvariance];
    [s appendFormat:@"optimizationLevel %ld\n", (long)o.optimizationLevel];
    [s appendFormat:@"libraryType %ld\n", (long)o.libraryType];
    for (NSString *k in [o.preprocessorMacros.allKeys sortedArrayUsingSelector:@selector(compare:)])
        [s appendFormat:@"macro %@=%@\n", k, o.preprocessorMacros[k]];
    return s;
}
static void noteLibrary(id lib, NSString *src, MTLCompileOptions *o) {
    if (!lib) return;
    int n = __sync_fetch_and_add(&libraries, 1);
    [src writeToFile:[dir() stringByAppendingPathComponent:[NSString stringWithFormat:@"src-%d.metal", n]] atomically:NO encoding:NSUTF8StringEncoding error:nil];
    [optionsText(o) writeToFile:[dir() stringByAppendingPathComponent:[NSString stringWithFormat:@"src-%d.opts", n]] atomically:NO encoding:NSUTF8StringEncoding error:nil];
    objc_setAssociatedObject(lib, &kName, @(n), OBJC_ASSOCIATION_RETAIN);
}
static IMP olibsrc, olibsrcasync, ofn, ofncv, ofndesc;
static id libSrc(id s, SEL c, NSString *src, MTLCompileOptions *o, NSError **e) {
    id l = ((id (*)(id, SEL, id, id, NSError **))olibsrc)(s, c, src, o, e); noteLibrary(l, src, o); return l;
}
static void libSrcAsync(id s, SEL c, NSString *src, MTLCompileOptions *o, void (^h)(id, NSError *)) {
    [src retain]; [o retain];
    ((void (*)(id, SEL, id, id, id))olibsrcasync)(s, c, src, o, ^(id l, NSError *e) { noteLibrary(l, src, o); h(l, e); });
}
// libraries made otherwise: how, and from what (their data is written as lib-<n>.metallib)
static IMP olibdata2, olibURL, olibBundle, olibDefault, olibFile, olibStitched;
static void noteOther(id lib, NSString *how, NSData *data) {
    if (!lib) return;
    int n = __sync_fetch_and_add(&libraries, 1);
    objc_setAssociatedObject(lib, &kName, @(n), OBJC_ASSOCIATION_RETAIN);
    if (data) [data writeToFile:[dir() stringByAppendingPathComponent:[NSString stringWithFormat:@"lib-%d.metallib", n]] atomically:NO];
    NSArray *names = [lib functionNames];
    appendTo(@"libraries.txt", [NSString stringWithFormat:@"src-%d %@ label %@ install %@ functions %lu: %@", n, how, [lib label],
        [lib respondsToSelector:@selector(installName)] ? [lib installName] : @"", (unsigned long)names.count,
        [[names subarrayWithRange:NSMakeRange(0, MIN(names.count, (NSUInteger)12))] componentsJoinedByString:@","]]);
}
static id libData(id s, SEL c, id data, NSError **e) {
    id l = ((id (*)(id, SEL, id, NSError **))olibdata2)(s, c, data, e);
    NSData *d = [data isKindOfClass:[NSData class]] ? data : nil;
    noteOther(l, [NSString stringWithFormat:@"data %lu bytes", (unsigned long)[data length]], d);
    return l;
}
static id libURL(id s, SEL c, NSURL *u, NSError **e) {
    id l = ((id (*)(id, SEL, id, NSError **))olibURL)(s, c, u, e); noteOther(l, [@"url " stringByAppendingString:u.path ?: @"?"], nil); return l;
}
static id libFile(id s, SEL c, NSString *p, NSError **e) {
    id l = ((id (*)(id, SEL, id, NSError **))olibFile)(s, c, p, e); noteOther(l, [@"file " stringByAppendingString:p ?: @"?"], nil); return l;
}
static id libBundle(id s, SEL c, NSBundle *b, NSError **e) {
    id l = ((id (*)(id, SEL, id, NSError **))olibBundle)(s, c, b, e); noteOther(l, [@"bundle " stringByAppendingString:b.bundlePath ?: @"?"], nil); return l;
}
static id libDefault(id s, SEL c) { id l = ((id (*)(id, SEL))olibDefault)(s, c); noteOther(l, @"default", nil); return l; }
static id libStitched(id s, SEL c, id d, NSError **e) { id l = ((id (*)(id, SEL, id, NSError **))olibStitched)(s, c, d, e); noteOther(l, @"stitched", nil); return l; }
static NSString *libName(id lib) { NSNumber *n = objc_getAssociatedObject(lib, &kName); return n ? [NSString stringWithFormat:@"src-%@", n] : @"other"; }
static void noteFunction(id lib, id f, NSString *constants) {
    if (!f) return;
    NSString *t = [NSString stringWithFormat:@"%@ %@%@", libName(lib), [f name], constants ?: @""];
    objc_setAssociatedObject(f, &kText, t, OBJC_ASSOCIATION_RETAIN);
    appendTo(@"funcs.txt", t);
}
static id fnName(id s, SEL c, NSString *n) { id f = ((id (*)(id, SEL, id))ofn)(s, c, n); noteFunction(s, f, nil); return f; }
static id fnNameCV(id s, SEL c, NSString *n, MTLFunctionConstantValues *cv, NSError **e) {
    id f = ((id (*)(id, SEL, id, id, NSError **))ofncv)(s, c, n, cv, e);
    NSArray *k = objc_getAssociatedObject(cv, &kConst);
    noteFunction(s, f, k.count ? [@" constants" stringByAppendingString:[k componentsJoinedByString:@""]] : nil);
    return f;
}
static id fnDesc(id s, SEL c, MTLFunctionDescriptor *d, NSError **e) {
    id f = ((id (*)(id, SEL, id, NSError **))ofndesc)(s, c, d, e);
    NSArray *k = d.constantValues ? objc_getAssociatedObject(d.constantValues, &kConst) : nil;
    if (d.constantValues) appendTo(@"constants.txt", [NSString stringWithFormat:@"%@ %@: %@", d.name, [f name],
        [[d.constantValues description] stringByReplacingOccurrencesOfString:@"\n" withString:@" "]]);
    noteFunction(s, f, [NSString stringWithFormat:@" from %@ options %lu%@", d.name, (unsigned long)d.options,
        k.count ? [@" constants" stringByAppendingString:[k componentsJoinedByString:@""]] : @""]);
    return f;
}
static NSString *constantText(const void *v, MTLDataType t) {
    switch (t) {
        case MTLDataTypeBool: return [NSString stringWithFormat:@"bool:%d", *(const bool *)v];
        case MTLDataTypeInt: return [NSString stringWithFormat:@"int:%d", *(const int *)v];
        case MTLDataTypeUInt: return [NSString stringWithFormat:@"uint:%u", *(const unsigned *)v];
        case MTLDataTypeShort: return [NSString stringWithFormat:@"short:%d", *(const short *)v];
        case MTLDataTypeUShort: return [NSString stringWithFormat:@"ushort:%u", *(const unsigned short *)v];
        case MTLDataTypeFloat: return [NSString stringWithFormat:@"float:%a", *(const float *)v];
        case MTLDataTypeHalf: return [NSString stringWithFormat:@"halfbits:%u", *(const unsigned short *)v];
        default: return [NSString stringWithFormat:@"type%lu:?", (unsigned long)t];
    }
}
static IMP ocvIdx, ocvName, ocvRange;
static void noteConst(id cv, NSString *e) {
    NSMutableArray *a = objc_getAssociatedObject(cv, &kConst);
    if (!a) { a = [NSMutableArray array]; objc_setAssociatedObject(cv, &kConst, a, OBJC_ASSOCIATION_RETAIN); }
    [a addObject:e];
}
static void cvIdx(id s, SEL c, const void *v, MTLDataType t, NSUInteger i) {
    noteConst(s, [NSString stringWithFormat:@" [%lu]=%@", (unsigned long)i, constantText(v, t)]);
    ((void (*)(id, SEL, const void *, MTLDataType, NSUInteger))ocvIdx)(s, c, v, t, i);
}
static NSUInteger dataTypeSize(MTLDataType t) {
    switch (t) {
        case MTLDataTypeBool: case MTLDataTypeChar: case MTLDataTypeUChar: return 1;
        case MTLDataTypeShort: case MTLDataTypeUShort: case MTLDataTypeHalf: return 2;
        default: return 4;
    }
}
static void cvRange(id s, SEL c, const void *v, MTLDataType t, NSRange r) {
    for (NSUInteger i = 0; i < r.length; i++)
        noteConst(s, [NSString stringWithFormat:@" [%lu]=%@", (unsigned long)(r.location + i), constantText((const char *)v + i * dataTypeSize(t), t)]);
    ((void (*)(id, SEL, const void *, MTLDataType, NSRange))ocvRange)(s, c, v, t, r);
}
static void cvName(id s, SEL c, const void *v, MTLDataType t, NSString *n) {
    noteConst(s, [NSString stringWithFormat:@" [%@]=%@", n, constantText(v, t)]);
    ((void (*)(id, SEL, const void *, MTLDataType, id))ocvName)(s, c, v, t, n);
}

// ---- depth and stencil states
static IMP ods;
static NSString *stencilText(MTLStencilDescriptor *d) {
    return d ? [NSString stringWithFormat:@"(compare %lu fail %lu depthFail %lu pass %lu read %x write %x)", (unsigned long)d.stencilCompareFunction,
        (unsigned long)d.stencilFailureOperation, (unsigned long)d.depthFailureOperation, (unsigned long)d.depthStencilPassOperation, d.readMask, d.writeMask] : @"none";
}
static id dss(id s, SEL c, MTLDepthStencilDescriptor *d) {
    id r = ((id (*)(id, SEL, id))ods)(s, c, d);
    if (r) objc_setAssociatedObject(r, &kText, [NSString stringWithFormat:@"depthCompare %lu depthWrite %d front %@ back %@",
        (unsigned long)d.depthCompareFunction, d.depthWriteEnabled, stencilText(d.frontFaceStencil), stencilText(d.backFaceStencil)], OBJC_ASSOCIATION_RETAIN);
    return r;
}

// ---- samplers and pipelines
static IMP osamp;
static id samp(id s, SEL c, MTLSamplerDescriptor *d) {
    id r = ((id (*)(id, SEL, id))osamp)(s, c, d);
    if (r) {
        NSString *t = [NSString stringWithFormat:@"min%lu mag%lu mip%lu s%lu t%lu r%lu norm%d aniso%lu compare%lu lod%a,%a border%lu",
            (unsigned long)d.minFilter, (unsigned long)d.magFilter, (unsigned long)d.mipFilter, (unsigned long)d.sAddressMode,
            (unsigned long)d.tAddressMode, (unsigned long)d.rAddressMode, d.normalizedCoordinates, (unsigned long)d.maxAnisotropy,
            (unsigned long)d.compareFunction, d.lodMinClamp, d.lodMaxClamp, (unsigned long)d.borderColor];
        objc_setAssociatedObject(r, &kText, t, OBJC_ASSOCIATION_RETAIN);
        appendTo(@"samplers.txt", [NSString stringWithFormat:@"%p %@", r, t]);
    }
    return r;
}
static NSString *pipelineText(MTLRenderPipelineDescriptor *d) {
    NSMutableString *l = [NSMutableString string];
    [l appendFormat:@"vs %@\nfs %@\nrasterSampleCount %lu\nalphaToCoverage %d\ninputPrimitiveTopology %lu\n",
        objc_getAssociatedObject(d.vertexFunction, &kText) ?: d.vertexFunction.name,
        objc_getAssociatedObject(d.fragmentFunction, &kText) ?: d.fragmentFunction.name,
        (unsigned long)d.rasterSampleCount, d.alphaToCoverageEnabled, (unsigned long)d.inputPrimitiveTopology];
    for (int a = 0; a < 8; a++) {
        MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[a];
        if (c.pixelFormat == MTLPixelFormatInvalid) continue;
        [l appendFormat:@"color %d format %lu blend %d rgb %lu %lu %lu alpha %lu %lu %lu mask %lu\n", a, (unsigned long)c.pixelFormat,
            c.blendingEnabled, (unsigned long)c.rgbBlendOperation, (unsigned long)c.sourceRGBBlendFactor, (unsigned long)c.destinationRGBBlendFactor,
            (unsigned long)c.alphaBlendOperation, (unsigned long)c.sourceAlphaBlendFactor, (unsigned long)c.destinationAlphaBlendFactor, (unsigned long)c.writeMask];
    }
    if (d.depthAttachmentPixelFormat) [l appendFormat:@"depth %lu\n", (unsigned long)d.depthAttachmentPixelFormat];
    if (d.stencilAttachmentPixelFormat) [l appendFormat:@"stencil %lu\n", (unsigned long)d.stencilAttachmentPixelFormat];
    MTLVertexDescriptor *v = d.vertexDescriptor;
    for (int i = 0; v && i < 31; i++) {
        MTLVertexAttributeDescriptor *a = v.attributes[i];
        if (a.format != MTLVertexFormatInvalid) [l appendFormat:@"attribute %d format %lu offset %lu buffer %lu\n", i, (unsigned long)a.format, (unsigned long)a.offset, (unsigned long)a.bufferIndex];
    }
    for (int i = 0; v && i < 31; i++) {
        MTLVertexBufferLayoutDescriptor *b = v.layouts[i];
        if (b.stride) [l appendFormat:@"layout %d stride %lu step %lu rate %lu\n", i, (unsigned long)b.stride, (unsigned long)b.stepFunction, (unsigned long)b.stepRate];
    }
    return l;
}
static void notePipeline(id p, MTLRenderPipelineDescriptor *d) {
    if (!p) return;
    NSString *t = pipelineText(d);
    objc_setAssociatedObject(p, &kText, t, OBJC_ASSOCIATION_RETAIN);
    objc_setAssociatedObject(p, &kName, d.fragmentFunction.name ?: @"", OBJC_ASSOCIATION_RETAIN);
    appendTo(@"pipelines.txt", [NSString stringWithFormat:@"pipeline %p\n%@", p, t]);
}
static IMP orps1, orps2, orps3;
static id rps1(id s, SEL c, id d, NSError **e) { id p = ((id (*)(id, SEL, id, NSError **))orps1)(s, c, d, e); notePipeline(p, d); return p; }
static id rps2(id s, SEL c, id d, NSUInteger o, id *r, NSError **e) { id p = ((id (*)(id, SEL, id, NSUInteger, id *, NSError **))orps2)(s, c, d, o, r, e); notePipeline(p, d); return p; }
static void rps3(id s, SEL c, id d, void (^h)(id, NSError *)) {
    [d retain];
    ((void (*)(id, SEL, id, id))orps3)(s, c, d, ^(id p, NSError *e) { notePipeline(p, d); h(p, e); });
}

// ---- encoder state at a draw
static NSMutableDictionary *state(id enc) {
    NSMutableDictionary *d = objc_getAssociatedObject(enc, &kState);
    if (!d) { d = [NSMutableDictionary dictionary]; objc_setAssociatedObject(enc, &kState, d, OBJC_ASSOCIATION_RETAIN); }
    return d;
}
static IMP oPipe, oVBytes, oVBuf, oVOff, oFBytes, oFBuf, oFOff, oFTex, oFSamp, oFSampLod, oViewport, oScissor, oCull, oWinding,
    oFTexs, oFBufs, oVBufs, oFSamps, oDraw3, oDraw4, oDraw5, oIdx5, oIdx6, oIdx8, oEnd;
static void sPipe(id e, SEL c, id p) { state(e)[@"pipeline"] = p; ((void (*)(id, SEL, id))oPipe)(e, c, p); }
static void sVBytes(id e, SEL c, const void *b, NSUInteger n, NSUInteger i) {
    state(e)[[NSString stringWithFormat:@"vbytes %lu", (unsigned long)i]] = [NSData dataWithBytes:b length:n];
    ((void (*)(id, SEL, const void *, NSUInteger, NSUInteger))oVBytes)(e, c, b, n, i);
}
static void sFBytes(id e, SEL c, const void *b, NSUInteger n, NSUInteger i) {
    state(e)[[NSString stringWithFormat:@"fbytes %lu", (unsigned long)i]] = [NSData dataWithBytes:b length:n];
    ((void (*)(id, SEL, const void *, NSUInteger, NSUInteger))oFBytes)(e, c, b, n, i);
}
static void putBuffer(id e, NSString *stage, id b, NSUInteger o, NSUInteger i) {
    NSString *k = [NSString stringWithFormat:@"%@buffer %lu", stage, (unsigned long)i];
    if (b) state(e)[k] = @[ b, @(o) ]; else [state(e) removeObjectForKey:k];
}
static void sVBuf(id e, SEL c, id b, NSUInteger o, NSUInteger i) { putBuffer(e, @"v", b, o, i); ((void (*)(id, SEL, id, NSUInteger, NSUInteger))oVBuf)(e, c, b, o, i); }
static void sFBuf(id e, SEL c, id b, NSUInteger o, NSUInteger i) { putBuffer(e, @"f", b, o, i); ((void (*)(id, SEL, id, NSUInteger, NSUInteger))oFBuf)(e, c, b, o, i); }
static void offsetOnly(id e, NSString *stage, NSUInteger o, NSUInteger i) {
    NSString *k = [NSString stringWithFormat:@"%@buffer %lu", stage, (unsigned long)i];
    NSArray *a = state(e)[k]; if (a) state(e)[k] = @[ a[0], @(o) ];
}
static void sVOff(id e, SEL c, NSUInteger o, NSUInteger i) { offsetOnly(e, @"v", o, i); ((void (*)(id, SEL, NSUInteger, NSUInteger))oVOff)(e, c, o, i); }
static void sFOff(id e, SEL c, NSUInteger o, NSUInteger i) { offsetOnly(e, @"f", o, i); ((void (*)(id, SEL, NSUInteger, NSUInteger))oFOff)(e, c, o, i); }
static void sFTex(id e, SEL c, id t, NSUInteger i) {
    NSString *k = [NSString stringWithFormat:@"ftexture %lu", (unsigned long)i];
    if (t) state(e)[k] = t; else [state(e) removeObjectForKey:k];
    ((void (*)(id, SEL, id, NSUInteger))oFTex)(e, c, t, i);
}
static void sFSamp(id e, SEL c, id s, NSUInteger i) {
    NSString *k = [NSString stringWithFormat:@"fsampler %lu", (unsigned long)i];
    if (s) state(e)[k] = s; else [state(e) removeObjectForKey:k];
    ((void (*)(id, SEL, id, NSUInteger))oFSamp)(e, c, s, i);
}
static void sFSampLod(id e, SEL c, id s, float lo, float hi, NSUInteger i) {
    NSString *k = [NSString stringWithFormat:@"fsampler %lu", (unsigned long)i];
    if (s) state(e)[k] = s; else [state(e) removeObjectForKey:k];
    state(e)[[NSString stringWithFormat:@"fsamplerlod %lu", (unsigned long)i]] = [NSString stringWithFormat:@"%a %a", lo, hi];
    ((void (*)(id, SEL, id, float, float, NSUInteger))oFSampLod)(e, c, s, lo, hi, i);
}
static void sFTexs(id e, SEL c, const id *t, NSRange r) {
    for (NSUInteger j = 0; j < r.length; j++) {
        NSString *k = [NSString stringWithFormat:@"ftexture %lu", (unsigned long)(r.location + j)];
        if (t[j]) state(e)[k] = t[j]; else [state(e) removeObjectForKey:k];
    }
    ((void (*)(id, SEL, const id *, NSRange))oFTexs)(e, c, t, r);
}
static void sFSamps(id e, SEL c, const id *s, NSRange r) {
    for (NSUInteger j = 0; j < r.length; j++) {
        NSString *k = [NSString stringWithFormat:@"fsampler %lu", (unsigned long)(r.location + j)];
        if (s[j]) state(e)[k] = s[j]; else [state(e) removeObjectForKey:k];
    }
    ((void (*)(id, SEL, const id *, NSRange))oFSamps)(e, c, s, r);
}
static void sFBufs(id e, SEL c, const id *b, const NSUInteger *o, NSRange r) {
    for (NSUInteger j = 0; j < r.length; j++) putBuffer(e, @"f", b[j], o ? o[j] : 0, r.location + j);
    ((void (*)(id, SEL, const id *, const NSUInteger *, NSRange))oFBufs)(e, c, b, o, r);
}
static void sVBufs(id e, SEL c, const id *b, const NSUInteger *o, NSRange r) {
    for (NSUInteger j = 0; j < r.length; j++) putBuffer(e, @"v", b[j], o ? o[j] : 0, r.location + j);
    ((void (*)(id, SEL, const id *, const NSUInteger *, NSRange))oVBufs)(e, c, b, o, r);
}
static void sViewport(id e, SEL c, MTLViewport v) {
    state(e)[@"viewport"] = [NSString stringWithFormat:@"%a %a %a %a %a %a", v.originX, v.originY, v.width, v.height, v.znear, v.zfar];
    ((void (*)(id, SEL, MTLViewport))oViewport)(e, c, v);
}
static void sScissor(id e, SEL c, MTLScissorRect r) {
    state(e)[@"scissor"] = [NSString stringWithFormat:@"%lu %lu %lu %lu", (unsigned long)r.x, (unsigned long)r.y, (unsigned long)r.width, (unsigned long)r.height];
    ((void (*)(id, SEL, MTLScissorRect))oScissor)(e, c, r);
}
static IMP oDSS, oStencilRef;
static void sDSS(id e, SEL c, id d) { state(e)[@"depthStencil"] = d ? (objc_getAssociatedObject(d, &kText) ?: @"unknown") : @"none"; ((void (*)(id, SEL, id))oDSS)(e, c, d); }
static void sStencilRef(id e, SEL c, uint32_t v) { state(e)[@"stencilReference"] = @(v); ((void (*)(id, SEL, uint32_t))oStencilRef)(e, c, v); }
static void sCull(id e, SEL c, MTLCullMode m) { state(e)[@"cull"] = @(m); ((void (*)(id, SEL, MTLCullMode))oCull)(e, c, m); }
static void sWinding(id e, SEL c, MTLWinding w) { state(e)[@"winding"] = @(w); ((void (*)(id, SEL, MTLWinding))oWinding)(e, c, w); }

static NSUInteger bytesPerPixel(MTLPixelFormat f) {
    switch (f) {
        case MTLPixelFormatR8Unorm: case MTLPixelFormatA8Unorm: return 1;
        case MTLPixelFormatRG8Unorm: case MTLPixelFormatR16Float: case MTLPixelFormatR16Unorm: return 2;
        case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatRGBA8Unorm_sRGB: case MTLPixelFormatBGRA8Unorm_sRGB:
        case MTLPixelFormatR32Float: case MTLPixelFormatRG16Float: case MTLPixelFormatRG16Unorm: return 4;
        case MTLPixelFormatRGBA16Float: case MTLPixelFormatRG32Float: case MTLPixelFormatRGBA16Unorm: return 8;
        case MTLPixelFormatRGBA32Float: return 16;
        default: return 0;
    }
}
// copies of textures to read when the command buffer completes: [name, texture, buffer]
static void queueTexture(id enc, NSString *name, id<MTLTexture> t) {
    NSMutableArray *p = objc_getAssociatedObject(enc, &kPending);
    if (!p) { p = [NSMutableArray array]; objc_setAssociatedObject(enc, &kPending, p, OBJC_ASSOCIATION_RETAIN); }
    [p addObject:@[ name, t ]];
}
static char kCB;
static IMP ocommit;
static void commit(id cb, SEL c) {
    for (NSArray *q in objc_getAssociatedObject(cb, &kPending)) {
        id<MTLBuffer> b = q[1];
        [[NSData dataWithBytes:(const char *)b.contents + [q[2] unsignedLongValue] length:[q[3] unsignedLongValue]]
            writeToFile:[dir() stringByAppendingPathComponent:q[0]] atomically:NO];
    }
    ((void (*)(id, SEL))ocommit)(cb, c);
}
static void hookCommit(id cb) { swizzle(object_getClass(cb), @selector(commit), (IMP)commit, &ocommit); }
static void drawn(id e, NSString *call) {
    NSMutableDictionary *s = state(e);
    id p = s[@"pipeline"];
    NSString *fs = p ? objc_getAssociatedObject(p, &kName) : nil;
    const char *want = getenv("DRAWCAP_FS");
    int max = getenv("DRAWCAP_MAX") ? atoi(getenv("DRAWCAP_MAX")) : 2;
    if (getenv("DRAWCAP_PASS")) {
        if (!p || e != passEncoder || draws >= max) return;
    } else if (!fs || !want || ![fs containsString:[NSString stringWithUTF8String:want]] || draws >= max) return;
    int k = draws++;
    NSString *pre = [NSString stringWithFormat:@"draw-%d", k];
    NSMutableString *t = [NSMutableString stringWithFormat:@"%@\npipeline %p\n%@", call, p, objc_getAssociatedObject(p, &kText)];
    for (NSString *key in [s.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        id v = s[key];
        if ([key isEqualToString:@"pipeline"]) continue;
        if ([v isKindOfClass:[NSData class]]) {
            NSString *f = [NSString stringWithFormat:@"%@-%@.bin", pre, [key stringByReplacingOccurrencesOfString:@" " withString:@""]];
            [v writeToFile:[dir() stringByAppendingPathComponent:f] atomically:NO];
            [t appendFormat:@"%@ %@ %lu\n", key, f, (unsigned long)[v length]];
        } else if ([v isKindOfClass:[NSArray class]]) {
            id<MTLBuffer> b = v[0]; NSUInteger o = [v[1] unsignedLongValue];
            NSString *f = [NSString stringWithFormat:@"%@-%@.bin", pre, [key stringByReplacingOccurrencesOfString:@" " withString:@""]];
            if (b.storageMode == MTLStorageModeShared && o < b.length) {
                // (its contents as they are when the command buffer is committed: RenderBox fills them after encoding)
                NSUInteger n = MIN(b.length - o, (NSUInteger)(4 << 20));
                [t appendFormat:@"%@ %@ %lu (buffer length %lu offset %lu)\n", key, f, (unsigned long)n, (unsigned long)b.length, (unsigned long)o];
                id<MTLCommandBuffer> cb = objc_getAssociatedObject(e, &kCB);
                NSMutableArray *at = objc_getAssociatedObject(cb, &kPending);
                if (!at) { at = [NSMutableArray array]; objc_setAssociatedObject(cb, &kPending, at, OBJC_ASSOCIATION_RETAIN); }
                [at addObject:@[ f, b, @(o), @(n) ]];
                hookCommit(cb);
            } else [t appendFormat:@"%@ unreadable storage %lu length %lu offset %lu\n", key, (unsigned long)b.storageMode, (unsigned long)b.length, (unsigned long)o];
        } else if ([v conformsToProtocol:@protocol(MTLTexture)]) {
            id<MTLTexture> x = v;
            NSString *f = [NSString stringWithFormat:@"%@-tex%@.raw", pre, [key substringFromIndex:9]];
            [t appendFormat:@"%@ %@ format %lu %lux%lu type %lu mips %lu storage %lu usage %lu swizzle %d,%d,%d,%d\n", key, f, (unsigned long)x.pixelFormat,
                (unsigned long)x.width, (unsigned long)x.height, (unsigned long)x.textureType, (unsigned long)x.mipmapLevelCount,
                (unsigned long)x.storageMode, (unsigned long)x.usage, x.swizzle.red, x.swizzle.green, x.swizzle.blue, x.swizzle.alpha];
            queueTexture(e, f, x);
        } else if ([key hasPrefix:@"fsampler "]) {
            [t appendFormat:@"%@ %@\n", key, objc_getAssociatedObject(v, &kText) ?: @"(constant or unknown)"];
        } else [t appendFormat:@"%@ %@\n", key, v];
    }
    MTLRenderPassDescriptor *pd = objc_getAssociatedObject(e, &kText);
    for (int a = 0; pd && a < 8; a++) {
        id<MTLTexture> x = pd.colorAttachments[a].texture;
        if (!x) continue;
        MTLClearColor cc = pd.colorAttachments[a].clearColor;
        [t appendFormat:@"attachment %d out %@-out%d.raw format %lu %lux%lu samples %lu load %lu store %lu clear %a %a %a %a level %lu slice %lu\n", a, pre, a,
            (unsigned long)x.pixelFormat, (unsigned long)x.width, (unsigned long)x.height, (unsigned long)x.sampleCount,
            (unsigned long)pd.colorAttachments[a].loadAction, (unsigned long)pd.colorAttachments[a].storeAction, cc.red, cc.green, cc.blue, cc.alpha,
            (unsigned long)pd.colorAttachments[a].level, (unsigned long)pd.colorAttachments[a].slice];
        queueTexture(e, [NSString stringWithFormat:@"%@-out%d.raw", pre, a], x);
    }
    id<MTLTexture> ds = pd.depthAttachment.texture ?: pd.stencilAttachment.texture;
    if (ds)
        [t appendFormat:@"dsattachment format %lu %lux%lu depthLoad %lu clearDepth %a stencilLoad %lu clearStencil %u\n", (unsigned long)ds.pixelFormat,
            (unsigned long)ds.width, (unsigned long)ds.height, (unsigned long)pd.depthAttachment.loadAction, pd.depthAttachment.clearDepth,
            (unsigned long)pd.stencilAttachment.loadAction, pd.stencilAttachment.clearStencil];
    [t writeToFile:[dir() stringByAppendingPathComponent:[pre stringByAppendingString:@".txt"]] atomically:NO encoding:NSUTF8StringEncoding error:nil];
}
static void d3(id e, SEL c, MTLPrimitiveType t, NSUInteger s, NSUInteger n) {
    ((void (*)(id, SEL, MTLPrimitiveType, NSUInteger, NSUInteger))oDraw3)(e, c, t, s, n);
    drawn(e, [NSString stringWithFormat:@"draw primitive %lu start %lu count %lu instances 1", (unsigned long)t, (unsigned long)s, (unsigned long)n]);
}
static void d4(id e, SEL c, MTLPrimitiveType t, NSUInteger s, NSUInteger n, NSUInteger i) {
    ((void (*)(id, SEL, MTLPrimitiveType, NSUInteger, NSUInteger, NSUInteger))oDraw4)(e, c, t, s, n, i);
    drawn(e, [NSString stringWithFormat:@"draw primitive %lu start %lu count %lu instances %lu", (unsigned long)t, (unsigned long)s, (unsigned long)n, (unsigned long)i]);
}
static void d5(id e, SEL c, MTLPrimitiveType t, NSUInteger s, NSUInteger n, NSUInteger i, NSUInteger b) {
    ((void (*)(id, SEL, MTLPrimitiveType, NSUInteger, NSUInteger, NSUInteger, NSUInteger))oDraw5)(e, c, t, s, n, i, b);
    drawn(e, [NSString stringWithFormat:@"draw primitive %lu start %lu count %lu instances %lu base %lu", (unsigned long)t, (unsigned long)s, (unsigned long)n, (unsigned long)i, (unsigned long)b]);
}
static void indexed(id e, MTLPrimitiveType t, NSUInteger n, MTLIndexType it, id<MTLBuffer> ib, NSUInteger io, NSUInteger inst, NSInteger bv, NSUInteger bi) {
    NSUInteger size = it == MTLIndexTypeUInt16 ? 2 : 4;
    if (ib.storageMode == MTLStorageModeShared) state(e)[@"index"] = @[ ib, @(io) ];
    drawn(e, [NSString stringWithFormat:@"drawIndexed primitive %lu count %lu indexType %lu instances %lu baseVertex %ld baseInstance %lu",
        (unsigned long)t, (unsigned long)n, (unsigned long)it, (unsigned long)inst, (long)bv, (unsigned long)bi]);
    [state(e) removeObjectForKey:@"index"];
}
static void i5(id e, SEL c, MTLPrimitiveType t, NSUInteger n, MTLIndexType it, id ib, NSUInteger io) {
    ((void (*)(id, SEL, MTLPrimitiveType, NSUInteger, MTLIndexType, id, NSUInteger))oIdx5)(e, c, t, n, it, ib, io);
    indexed(e, t, n, it, ib, io, 1, 0, 0);
}
static void i6(id e, SEL c, MTLPrimitiveType t, NSUInteger n, MTLIndexType it, id ib, NSUInteger io, NSUInteger inst) {
    ((void (*)(id, SEL, MTLPrimitiveType, NSUInteger, MTLIndexType, id, NSUInteger, NSUInteger))oIdx6)(e, c, t, n, it, ib, io, inst);
    indexed(e, t, n, it, ib, io, inst, 0, 0);
}
static void i8(id e, SEL c, MTLPrimitiveType t, NSUInteger n, MTLIndexType it, id ib, NSUInteger io, NSUInteger inst, NSInteger bv, NSUInteger bi) {
    ((void (*)(id, SEL, MTLPrimitiveType, NSUInteger, MTLIndexType, id, NSUInteger, NSUInteger, NSInteger, NSUInteger))oIdx8)(e, c, t, n, it, ib, io, inst, bv, bi);
    indexed(e, t, n, it, ib, io, inst, bv, bi);
}
// after the pass: copy what was queued, write it when the command buffer completes
static void endEnc(id e, SEL c) {
    ((void (*)(id, SEL))oEnd)(e, c);
    if (passEncoder && e == passEncoder) passEncoder = (id)(uintptr_t)1;   /* done: never another encoder at its address */
    NSArray *p = objc_getAssociatedObject(e, &kPending);
    id<MTLCommandBuffer> cb = objc_getAssociatedObject(e, &kCB);
    if (!p.count || !cb) return;
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    NSMutableArray *out = [NSMutableArray array];
    for (NSArray *q in p) {
        id<MTLTexture> t = q[1];
        if (t.sampleCount > 1 || t.storageMode == MTLStorageModeMemoryless) continue;
        NSUInteger bpp = bytesPerPixel(t.pixelFormat);
        if (!bpp) { appendTo(@"skipped.txt", [NSString stringWithFormat:@"%@ format %lu", q[0], (unsigned long)t.pixelFormat]); continue; }
        NSUInteger rb = t.width * bpp;
        id<MTLBuffer> b = [[cb.device newBufferWithLength:rb * t.height options:MTLResourceStorageModeShared] autorelease];
        [blit copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(t.width, t.height, 1)
                     toBuffer:b destinationOffset:0 destinationBytesPerRow:rb destinationBytesPerImage:rb * t.height];
        [out addObject:@[ q[0], b ]];
    }
    [blit endEncoding];
    [out retain];
    [cb addCompletedHandler:^(id<MTLCommandBuffer> x) {
        for (NSArray *q in out) {
            id<MTLBuffer> b = q[1];
            [[NSData dataWithBytesNoCopy:b.contents length:b.length freeWhenDone:NO] writeToFile:[dir() stringByAppendingPathComponent:q[0]] atomically:NO];
        }
    }];
}
static void hookEncoder(id enc) {
    Class k = object_getClass(enc);
    if (objc_getAssociatedObject(k, &kHooked)) return;
    objc_setAssociatedObject(k, &kHooked, @1, OBJC_ASSOCIATION_RETAIN);
    appendTo(@"log.txt", [NSString stringWithFormat:@"encoder class %s", class_getName(k)]);
    swizzle(k, @selector(setRenderPipelineState:), (IMP)sPipe, &oPipe);
    swizzle(k, @selector(setVertexBytes:length:atIndex:), (IMP)sVBytes, &oVBytes);
    swizzle(k, @selector(setVertexBuffer:offset:atIndex:), (IMP)sVBuf, &oVBuf);
    swizzle(k, @selector(setVertexBufferOffset:atIndex:), (IMP)sVOff, &oVOff);
    swizzle(k, @selector(setVertexBuffers:offsets:withRange:), (IMP)sVBufs, &oVBufs);
    swizzle(k, @selector(setFragmentBytes:length:atIndex:), (IMP)sFBytes, &oFBytes);
    swizzle(k, @selector(setFragmentBuffer:offset:atIndex:), (IMP)sFBuf, &oFBuf);
    swizzle(k, @selector(setFragmentBufferOffset:atIndex:), (IMP)sFOff, &oFOff);
    swizzle(k, @selector(setFragmentBuffers:offsets:withRange:), (IMP)sFBufs, &oFBufs);
    swizzle(k, @selector(setFragmentTexture:atIndex:), (IMP)sFTex, &oFTex);
    swizzle(k, @selector(setFragmentTextures:withRange:), (IMP)sFTexs, &oFTexs);
    swizzle(k, @selector(setFragmentSamplerState:atIndex:), (IMP)sFSamp, &oFSamp);
    swizzle(k, @selector(setFragmentSamplerState:lodMinClamp:lodMaxClamp:atIndex:), (IMP)sFSampLod, &oFSampLod);
    swizzle(k, @selector(setFragmentSamplerStates:withRange:), (IMP)sFSamps, &oFSamps);
    swizzle(k, @selector(setViewport:), (IMP)sViewport, &oViewport);
    swizzle(k, @selector(setScissorRect:), (IMP)sScissor, &oScissor);
    swizzle(k, @selector(setCullMode:), (IMP)sCull, &oCull);
    swizzle(k, @selector(setDepthStencilState:), (IMP)sDSS, &oDSS);
    swizzle(k, @selector(setStencilReferenceValue:), (IMP)sStencilRef, &oStencilRef);
    swizzle(k, @selector(setFrontFacingWinding:), (IMP)sWinding, &oWinding);
    swizzle(k, @selector(drawPrimitives:vertexStart:vertexCount:), (IMP)d3, &oDraw3);
    swizzle(k, @selector(drawPrimitives:vertexStart:vertexCount:instanceCount:), (IMP)d4, &oDraw4);
    swizzle(k, @selector(drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:), (IMP)d5, &oDraw5);
    swizzle(k, @selector(drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:), (IMP)i5, &oIdx5);
    swizzle(k, @selector(drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:), (IMP)i6, &oIdx6);
    swizzle(k, @selector(drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:baseVertex:baseInstance:), (IMP)i8, &oIdx8);
    swizzle(k, @selector(endEncoding), (IMP)endEnc, &oEnd);
}
static IMP orced, ocb1, ocb2, ocb3, oq1;
static id rced(id cb, SEL c, MTLRenderPassDescriptor *d) {
    id enc = ((id (*)(id, SEL, id))orced)(cb, c, d);
    if (enc) {
        hookEncoder(enc);
        objc_setAssociatedObject(enc, &kCB, cb, OBJC_ASSOCIATION_ASSIGN);
        objc_setAssociatedObject(enc, &kText, [[d copy] autorelease], OBJC_ASSOCIATION_RETAIN);
        // ($DRAWCAP_PASS: the first pass of that size is the one whose draws are all recorded)
        const char *want = getenv("DRAWCAP_PASS");
        id<MTLTexture> c0 = d.colorAttachments[0].texture;
        if (want && !passEncoder && c0 &&
            [[NSString stringWithFormat:@"%lux%lu", (unsigned long)c0.width, (unsigned long)c0.height] isEqualToString:[NSString stringWithUTF8String:want]]) {
            passEncoder = enc;
            appendTo(@"log.txt", [NSString stringWithFormat:@"pass %s: encoder %p", want, enc]);
        }
    }
    return enc;
}
static void hookCB(id cb) {
    if (!cb) return;
    swizzle(object_getClass(cb), @selector(renderCommandEncoderWithDescriptor:), (IMP)rced, &orced);
}
static id cb1(id s, SEL c) { id cb = ((id (*)(id, SEL))ocb1)(s, c); hookCB(cb); return cb; }
static id cb2(id s, SEL c) { id cb = ((id (*)(id, SEL))ocb2)(s, c); hookCB(cb); return cb; }
static id cb3(id s, SEL c, id d) { id cb = ((id (*)(id, SEL, id))ocb3)(s, c, d); hookCB(cb); return cb; }
static id q1(id s, SEL c) {
    id q = ((id (*)(id, SEL))oq1)(s, c);
    Class k = object_getClass(q);
    swizzle(k, @selector(commandBuffer), (IMP)cb1, &ocb1);
    swizzle(k, @selector(commandBufferWithUnretainedReferences), (IMP)cb2, &ocb2);
    swizzle(k, @selector(commandBufferWithDescriptor:), (IMP)cb3, &ocb3);
    return q;
}
static void hookDevice(id d) {
    static int done;
    if (done || !d) return;
    done = 1;
    Class c = object_getClass(d);
    swizzle(c, @selector(newCommandQueue), (IMP)q1, &oq1);
    // (constant values are instances of a private subclass that overrides the setters, when the system has one)
    Class cv = NSClassFromString(@"MTLFunctionConstantValuesInternal") ?: [MTLFunctionConstantValues class];
    swizzle(cv, @selector(setConstantValue:type:atIndex:), (IMP)cvIdx, &ocvIdx);
    swizzle(cv, @selector(setConstantValue:type:withName:), (IMP)cvName, &ocvName);
    swizzle(cv, @selector(setConstantValues:type:withRange:), (IMP)cvRange, &ocvRange);
    swizzle(c, @selector(newLibraryWithSource:options:error:), (IMP)libSrc, &olibsrc);
    swizzle(c, @selector(newLibraryWithSource:options:completionHandler:), (IMP)libSrcAsync, &olibsrcasync);
    swizzle(c, @selector(newSamplerStateWithDescriptor:), (IMP)samp, &osamp);
    swizzle(c, @selector(newDepthStencilStateWithDescriptor:), (IMP)dss, &ods);
    swizzle(c, @selector(newLibraryWithData:error:), (IMP)libData, &olibdata2);
    swizzle(c, @selector(newLibraryWithURL:error:), (IMP)libURL, &olibURL);
    swizzle(c, @selector(newLibraryWithFile:error:), (IMP)libFile, &olibFile);
    swizzle(c, @selector(newDefaultLibraryWithBundle:error:), (IMP)libBundle, &olibBundle);
    swizzle(c, @selector(newDefaultLibrary), (IMP)libDefault, &olibDefault);
    swizzle(c, @selector(newLibraryWithStitchedDescriptor:error:), (IMP)libStitched, &olibStitched);
    swizzle(c, @selector(newRenderPipelineStateWithDescriptor:error:), (IMP)rps1, &orps1);
    swizzle(c, @selector(newRenderPipelineStateWithDescriptor:options:reflection:error:), (IMP)rps2, &orps2);
    swizzle(c, @selector(newRenderPipelineStateWithDescriptor:completionHandler:), (IMP)rps3, &orps3);
    // the device's libraries' class: made once to find it
    id<MTLLibrary> probe = [((id<MTLDevice>)d) newLibraryWithSource:@"kernel void drawcapture_probe() {}" options:nil error:nil];
    if (probe) {
        Class l = object_getClass(probe);
        swizzle(l, @selector(newFunctionWithName:), (IMP)fnName, &ofn);
        swizzle(l, @selector(newFunctionWithName:constantValues:error:), (IMP)fnNameCV, &ofncv);
        swizzle(l, @selector(newFunctionWithDescriptor:error:), (IMP)fnDesc, &ofndesc);
        [probe release];
    }
    appendTo(@"log.txt", [NSString stringWithFormat:@"device %s %@", class_getName(c), [d name]]);
}
static id<MTLDevice> my_create(void) NS_RETURNS_RETAINED;
static id<MTLDevice> my_create(void) { id<MTLDevice> d = MTLCreateSystemDefaultDevice(); hookDevice(d); return d; }
static NSArray *my_copyall(void) NS_RETURNS_RETAINED;
static NSArray *my_copyall(void) { NSArray *a = MTLCopyAllDevices(); for (id d in a) hookDevice(d); return a; }
__attribute__((used)) static struct { const void *n, *o; } interposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)my_create, (const void *)MTLCreateSystemDefaultDevice },
    { (const void *)my_copyall, (const void *)MTLCopyAllDevices },
};
__attribute__((constructor)) static void install(void) {
    if (!getenv("DRAWCAP_DIR")) return;
    appendTo(@"log.txt", [NSString stringWithFormat:@"start %s pid %d", getprogname(), getpid()]);
}
