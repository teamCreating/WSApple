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
    "#pragma once\nnamespace metal {\n"
    "typedef unsigned int uint; typedef unsigned short ushort; typedef unsigned char uchar;\n"
    VECTORS(bool) VECTORS(char) VECTORS(uchar) VECTORS(short) VECTORS(ushort)
    VECTORS(int) VECTORS(uint) VECTORS(half) VECTORS(float) "}\n";
#undef VECTORS
#undef VECTOR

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
    const char *names[] = {"metal_stdlib", "metal_types"};
    const char *headers[] = {"#include <metal_types>\n", metalTypes};
    char *log = 0;
    void *output = 0;
    id result = 0;
    NSDictionary *macros = options.preprocessorMacros;
    char *expanded = 0;
    if (!text || !size || size > IUWP_GPU_LIBRARY_LIMIT || strlen(text) != size) text = 0;
    if (text && macros.count) text = expanded = withDefines(macros, text, size);
    if (text) {
        void *compiler = cc.MTLGPUCompilerCreate(0);
        void *context = cc.LLVMContextCreate();
        if (compiler && context) {
            cc.MTLGPUCompilerSetTargetTriple(compiler, "air64-apple-ios17.0");
            if (cc.MTLGPUCompilerBuildFromSourceToBuffer(compiler, context, text, headers, names, 2,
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
