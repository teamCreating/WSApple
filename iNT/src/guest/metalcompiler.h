// SPDX-License-Identifier: GPL-3.0-or-later
// Optional in-process compiler for the 32023 GPUCompiler ABI. Keep the
// implementation resident because LLVM registers process-wide callbacks.
extern void *dlopen(const char *, int), *dlsym(void *, const char *);
extern void dispatch_once_f(long *, void *, void (*)(void *));
extern id dispatch_data_create(const void *, size_t, void *, void (^)(void));
static struct {
    void *(*LLVMContextCreate)(void);
    void (*LLVMContextDispose)(void *);
    const char *(*LLVMGetBufferStart)(void *);
    size_t (*LLVMGetBufferSize)(void *);
    void (*LLVMDisposeMemoryBuffer)(void *);
    void (*LLVMDisposeMessage)(char *);
    void *(*MTLGPUCompilerCreate)(int);
    void (*MTLGPUCompilerDestroy)(void *);
    void (*MTLGPUCompilerSetTargetTriple)(void *, const char *);
    int (*MTLGPUCompilerBuildFromSourceToBuffer)(void *, void *, const char *, const char **,
                                                const char **, unsigned, const char *, char **, void **);
    _Bool ready;
} cc;

static void loadCompiler(void *unused) {
    (void)unused;
#define LIBS "/System/Library/PrivateFrameworks/GPUCompiler.framework/Versions/32023/Libraries/"
    enum { now = 2, local = 4, global = 8 };
    void *llvm = dlopen(LIBS "libLLVM.dylib", now | local);
    void *gpu = dlopen(LIBS "libGPUCompiler.dylib", now | local);
    // The frontend is resolved lazily via the default symbol namespace.
    void *impl = dlopen(LIBS "libGPUCompilerImplLazy.dylib", now | global);
    if (!gpu || !llvm || !impl || !dlsym(impl, "__clang_metalfe_GPUCompiler_compileFromSourceWrapper")) return;
#undef LIBS
#define RESOLVE(lib, fn) if (!(cc.fn = dlsym(lib, #fn))) return
    RESOLVE(llvm, LLVMContextCreate);
    RESOLVE(llvm, LLVMContextDispose);
    RESOLVE(llvm, LLVMGetBufferStart);
    RESOLVE(llvm, LLVMGetBufferSize);
    RESOLVE(llvm, LLVMDisposeMemoryBuffer);
    RESOLVE(llvm, LLVMDisposeMessage);
    RESOLVE(gpu, MTLGPUCompilerCreate);
    RESOLVE(gpu, MTLGPUCompilerDestroy);
    RESOLVE(gpu, MTLGPUCompilerSetTargetTriple);
    RESOLVE(gpu, MTLGPUCompilerBuildFromSourceToBuffer);
#undef RESOLVE
    cc.ready = 1;
}
static _Bool hasCompiler(void) {
    static long once;
    dispatch_once_f(&once, 0, loadCompiler);
    return cc.ready;
}

// The cache ships the frontend without SDK headers. Provide vector aliases
// using the frontend's native types and diagnose unavailable declarations.
#define VECTOR(t, n) "typedef " #t " " #t #n " __attribute__((ext_vector_type(" #n ")));\n"
#define VECTORS(t) VECTOR(t, 2) VECTOR(t, 3) VECTOR(t, 4)
static const char metalTypes[] =
    "#pragma once\n"
    "typedef unsigned int uint32_t; typedef int int32_t;\n"
    "typedef unsigned short uint16_t; typedef short int16_t;\n"
    "typedef unsigned char uint8_t; typedef signed char int8_t;\n"
    "namespace metal {\n"
    "typedef unsigned int uint; typedef unsigned short ushort; typedef unsigned char uchar;\n"
    VECTORS(bool) VECTORS(char) VECTORS(uchar) VECTORS(short) VECTORS(ushort)
    VECTORS(int) VECTORS(uint) VECTORS(half) VECTORS(float) "}\n";
#undef VECTORS
#undef VECTOR

// Map the sample-only 2D overload to the frontend's native texture operation.
static const char metalTexture[] =
    "#pragma once\n#include <metal_types>\nnamespace metal {\n"
    "enum class access { sample };\n"
    "struct sampler { __metal_sampler_t handle; };\n"
    "template<class T, access A = access::sample> struct texture2d {\n"
    "  __metal_texture_2d_t handle;\n"
    "  typedef T pixel_type __attribute__((ext_vector_type(4)));\n"
    "  pixel_type sample(sampler s, float2 uv) const {\n"
    "    return __metal_sample_texture_2d_t(handle, s.handle, uv, false, int2(0),\n"
    "        false, 0.0f, 0.0f, 0, nullptr, pixel_type(0));\n"
    "  }\n};\n}\n";

// This frontend exposes scalar fused arithmetic and elementwise extrema.
// Use explicit vector overloads so scalar arguments can be broadcast by MSL.
#define MATH_COMMON(t) \
    "inline " #t " abs(" #t " x){return __builtin_elementwise_abs(x);}\n" \
    "inline " #t " min(" #t " x," #t " y){return __builtin_elementwise_min(x,y);}\n" \
    "inline " #t " max(" #t " x," #t " y){return __builtin_elementwise_max(x,y);}\n" \
    "inline " #t " clamp(" #t " x," #t " lo," #t " hi){return min(max(x,lo),hi);}\n"
#define MATH_VECTOR(t, n) MATH_COMMON(t##n) \
    "inline " #t #n " fma(" #t #n " x," #t #n " y," #t #n " z){" \
    "for(int i=0;i<" #n ";++i)x[i]=fma(x[i],y[i],z[i]);return x;}\n" \
    "inline " #t #n " sqrt(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=sqrt(x[i]);return x;}\n" \
    "inline " #t #n " rsqrt(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=rsqrt(x[i]);return x;}\n" \
    "inline " #t #n " log2(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=log2(x[i]);return x;}\n" \
    "inline " #t #n " sin(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=sin(x[i]);return x;}\n" \
    "inline " #t #n " fract(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=fract(x[i]);return x;}\n" \
    "inline " #t #n " rint(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=rint(x[i]);return x;}\n" \
    "inline " #t #n " exp2(" #t #n " x){for(int i=0;i<" #n ";++i)x[i]=exp2(x[i]);return x;}\n" \
    "inline " #t " dot(" #t #n " x," #t #n " y){" #t " d=x[0]*y[0];" \
    "for(int i=1;i<" #n ";++i)d+=x[i]*y[i];return d;}\n"
#define MATH_FLOAT(t) MATH_COMMON(t) \
    "inline " #t " fma(" #t " x," #t " y," #t " z){return " #t "(__builtin_fmaf(x,y,z));}\n" \
    "inline " #t " sqrt(" #t " x){return " #t "(__builtin_sqrtf(x));}\n" \
    "inline " #t " rsqrt(" #t " x){return " #t "(1.0f/__builtin_sqrtf(x));}\n" \
    "inline " #t " log2(" #t " x){return " #t "(__builtin_log2f(x));}\n" \
    "inline " #t " sin(" #t " x){return " #t "(__builtin_sinf(x));}\n" \
    "inline " #t " fract(" #t " x){return min(" #t "(x-__builtin_floorf(x))," \
    #t "(sizeof(" #t ")==2 ? 0x1.ffcp-1f : 0x1.fffffep-1f));}\n" \
    "inline " #t " rint(" #t " x){return " #t "(roundEvenFloat(x));}\n" \
    "inline " #t " exp2(" #t " x){return " #t "(__builtin_exp2f(x));}\n" \
    MATH_VECTOR(t, 2) MATH_VECTOR(t, 3) MATH_VECTOR(t, 4)
static const char metalMath[] =
    "#pragma once\n#include <metal_types>\nnamespace metal {\n"
    // The frontend emits an unsupported LLVM intrinsic for __builtin_rintf.
    // At 2^23 and up every finite float is integral. Preserve the sign of zero.
    "inline float roundEvenFloat(float x){\n"
    "  uint bits=__builtin_bit_cast(uint,x); uint mag=bits & 0x7fffffffu;\n"
    "  if(mag>=0x4b000000u)return x;\n"
    "  float a=__builtin_bit_cast(float,mag); uint n=uint(a); float rem=a-float(n);\n"
    "  if(rem>0.5f || (rem==0.5f && (n&1u))) ++n;\n"
    "  return __builtin_bit_cast(float,__builtin_bit_cast(uint,float(n))|(bits&0x80000000u));\n}\n"
    MATH_FLOAT(float) MATH_FLOAT(half) "}\n";
#undef MATH_FLOAT
#undef MATH_VECTOR
#undef MATH_COMMON

// MSL select chooses the second argument for true lanes. Use scalar
// conditionals to avoid integer mask conventions and floating-point mixing.
#define SELECT_VECTOR(t, n) \
    "inline " #t #n " select(" #t #n " a," #t #n " b,bool" #n " mask){" \
    "for(int i=0;i<" #n ";++i)a[i]=mask[i]?b[i]:a[i];return a;}\n"
#define SELECT_TYPE(t) \
    "inline " #t " select(" #t " a," #t " b,bool mask){return mask?b:a;}\n" \
    SELECT_VECTOR(t, 2) SELECT_VECTOR(t, 3) SELECT_VECTOR(t, 4)
static const char metalRelational[] =
    "#pragma once\n#include <metal_types>\nnamespace metal {\n"
    SELECT_TYPE(float) SELECT_TYPE(half) SELECT_TYPE(int) SELECT_TYPE(uint)
    SELECT_TYPE(short) SELECT_TYPE(ushort) SELECT_TYPE(char) SELECT_TYPE(uchar) "}\n";
#undef SELECT_TYPE
#undef SELECT_VECTOR

// Keep application values in the preprocessor, never in the option parser.
// Restore the source line numbers for diagnostics after the definitions.
static char *withDefines(NSDictionary *macros, const char *text, size_t length) {
    if (macros.count > 4096) return 0;
    NSMutableArray *keys = [macros allKeys];
    size_t budget = IUWP_GPU_LIBRARY_LIMIT - length;
    if (budget > 256 * 1024) budget = 256 * 1024;
    char *buffer = calloc(1, budget + length + 1);
    if (!buffer) return 0;
    size_t offset = 0;
    for (UInt i = 0; i < keys.count; ++i) {
        NSString *key = [keys objectAtIndex:i];
        NSString *value = [[macros objectForKey:key] description];
        const char *name = key.UTF8String, *body = value.UTF8String;
        if (!name || !*name || !body || strlen(name) != [key lengthOfBytesUsingEncoding:4] ||
            strlen(body) != [value lengthOfBytesUsingEncoding:4]) goto invalid;
        for (const char *p = name; *p; ++p)
            if (!(*p == '_' || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                  (p != name && *p >= '0' && *p <= '9'))) goto invalid;
        for (const char *p = body; *p; ++p)
            if (*p == '\n' || *p == '\r' || (*p == '\\' && !p[1])) goto invalid;
        int n = snprintf(buffer + offset, budget - offset, "#define %s %s\n", name, body);
        if (n < 0 || (size_t)n >= budget - offset) goto invalid;
        offset += (size_t)n;
    }
    static const char line[] = "#line 1\n";
    if (budget - offset < sizeof line - 1) goto invalid;
    memcpy(buffer + offset, line, sizeof line - 1);
    memcpy(buffer + offset + sizeof line - 1, text, length);
    return buffer;
invalid:
    free(buffer);
    return 0;
}

static id compileLibrary(id device, NSString *source, MTLCompileOptions *options, id *error) {
    const char *text = source.UTF8String;
    UInt size = [source lengthOfBytesUsingEncoding:4];
    UInt version = options.languageVersion;
    char flags[96];
    const char *math = !options || options.fastMathEnabled ? "-ffast-math" : "-fno-fast-math";
    if (version) snprintf(flags, sizeof flags, "-x metal -std=metal%lu.%lu %s", version >> 16, version & 65535, math);
    else snprintf(flags, sizeof flags, "-x metal %s", math);
    const char *names[] = {"metal_stdlib", "metal_types", "metal_texture", "metal_math", "metal_relational"};
    const char *headers[] = {
        "#pragma once\n#include <metal_texture>\n#include <metal_math>\n"
        "#include <metal_relational>\n"
        "namespace metal { inline void discard_fragment(){__metal_discard_fragment();} }\n",
        metalTypes, metalTexture, metalMath, metalRelational};
    const unsigned headerCount = sizeof names / sizeof names[0];
    char *log = 0;
    void *output = 0;
    id result = 0;
    NSDictionary *macros = options.preprocessorMacros;
    char *expanded = 0;
    if (!text || !size || size > IUWP_GPU_LIBRARY_LIMIT) text = 0;
    if (text) {
        // Some NSStrings include the final C terminator in the byte count.
        if (!text[size - 1]) --size;
        if (!size || strlen(text) != size) text = 0;
    }
    if (text && macros.count) text = expanded = withDefines(macros, text, size);
    if (text) {
        void *compiler = cc.MTLGPUCompilerCreate(0);
        void *context = cc.LLVMContextCreate();
        if (compiler && context) {
            cc.MTLGPUCompilerSetTargetTriple(compiler, "air64-apple-ios17.0");
            if (cc.MTLGPUCompilerBuildFromSourceToBuffer(compiler, context, text, headers, names, headerCount,
                                                         flags, &log, &output) && output) {
                size_t length = cc.LLVMGetBufferSize(output);
                if (length && length <= IUWP_GPU_LIBRARY_LIMIT) {
                    id data = dispatch_data_create(cc.LLVMGetBufferStart(output), length, 0, 0);
                    result = [device newLibraryWithData:data error:0];
                    [data release];
                }
            }
        }
        if (output) cc.LLVMDisposeMemoryBuffer(output);
        if (context) cc.LLVMContextDispose(context);
        if (compiler) cc.MTLGPUCompilerDestroy(compiler);
    }
    free(expanded);
    if (!result) {
        GPU_TRACE(16, "compile %s macros=%lu %.140s\n", flags, options.preprocessorMacros.count, log ?: "no output");
        if (error) {
            id message = log ? [NSString stringWithUTF8String:log] : 0;
            id info = message ? [NSDictionary dictionaryWithObject:message forKey:@"NSLocalizedDescription"] : 0;
            *error = [NSError errorWithDomain:@"MTLLibraryErrorDomain" code:3 userInfo:info];
        }
    }
    if (log) cc.LLVMDisposeMessage(log);
    return result;
}
