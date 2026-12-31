// SPDX-License-Identifier: GPL-3.0-or-later
#include "coreml.h"
#include "npu.h"

extern void* class_getClassMethod(Class, SEL);
extern void* method_setImplementation(void*, void*);
extern void* malloc(Count);
extern void free(void*);
extern void dispatch_async(void*, void (^)(void));
extern void* dispatch_get_global_queue(long, unsigned long);

static id (*loadDefault)(id, SEL, NSURL*, id*);
static id (*loadConfigured)(id, SEL, NSURL*, MLModelConfiguration*, id*);
static void (*loadAsync)(id, SEL, NSURL*, MLModelConfiguration*, LoadCompletion);
static NSDictionary* catalog;

static MLMultiArrayDataType precision(NSString* name) {
    return [name isEqual:@"fp16"] ? MLMultiArrayDataTypeFloat16 : MLMultiArrayDataTypeFloat32;
}

// Only borrow contiguous inputs for the duration of the synchronous Mach call.
static _Bool contiguous(MLMultiArray* array, NSArray* shape, Count bytes) {
    if (!array || !array.dataPointer || ![array.shape isEqual:shape] ||
        array.count != bytes / sizeof(float)) return 0;
    NSArray* strides = array.strides;
    if (strides.count != shape.count) return 0;
    Count expected = 1;
    for (Count i = shape.count; i; --i) {
        if ([strides[i-1] unsignedLongValue] != expected) return 0;
        expected *= [shape[i-1] unsignedLongValue];
    }
    return expected == array.count;
}

@interface IUWPCoreMLModel : MLModel {
@public
    NSURL* source;
    MLModelConfiguration* config;
    NSDictionary* spec;
    uint16_t slot;
    IuwpNpuInfo sizes;
}
@end

@implementation IUWPCoreMLModel
- (void)dealloc {
    [source release];
    [config release];
    [spec release];
    [super dealloc];
}
- (MLModelConfiguration*)configuration { return config; }
- (MLModel*)original:(id*)error {
    return loadConfigured([MLModel class], @selector(modelWithContentsOfURL:configuration:error:),
                          source, config, error);
}
- (id)modelDescription { return [[self original:0] modelDescription]; }
- (id<MLFeatureProvider>)accelerate:(id<MLFeatureProvider>)features {
    MLMultiArray* input = [[features featureValueForName:spec[@"input"]] multiArrayValue];
    if (!contiguous(input, spec[@"inputShape"], sizes.inputBytes) ||
        input.dataType != precision(spec[@"inputType"])) return 0;
    MLMultiArray* output = [[[MLMultiArray alloc] initWithShape:spec[@"outputShape"]
                                    dataType:precision(spec[@"outputType"]) error:0] autorelease];
    if (!contiguous(output, spec[@"outputShape"], sizes.outputBytes)) return 0;

    float* in = input.dataPointer;
    float* out = output.dataPointer;
    float* src = 0;
    float* dst = 0;
    if (input.dataType == MLMultiArrayDataTypeFloat16) {
        src = malloc(sizes.inputBytes);
        if (!src) return 0;
        const _Float16* half = input.dataPointer;
        for (Count i = 0; i < sizes.inputBytes / sizeof(float); ++i) src[i] = half[i];
        in = src;
    }
    if (output.dataType == MLMultiArrayDataTypeFloat16) {
        dst = malloc(sizes.outputBytes);
        if (!dst) { free(src); return 0; }
        out = dst;
    }
    int status = iuwp_npu_model_infer(slot, in, out, sizes);
    if (!status && dst) {
        _Float16* half = output.dataPointer;
        for (Count i = 0; i < sizes.outputBytes / sizeof(float); ++i) half[i] = dst[i];
    }
    free(src);
    free(dst);
    if (status) return 0;
    MLFeatureValue* value = [MLFeatureValue featureValueWithMultiArray:output];
    if (!value) return 0;
    NSDictionary* values = [NSDictionary dictionaryWithObject:value forKey:spec[@"output"]];
    return [[[MLDictionaryFeatureProvider alloc] initWithDictionary:values error:0] autorelease];
}
- (id<MLFeatureProvider>)predictionFromFeatures:(id<MLFeatureProvider>)input error:(id*)error {
    return [self accelerate:input] ?: [[self original:error] predictionFromFeatures:input error:error];
}
- (id<MLFeatureProvider>)predictionFromFeatures:(id<MLFeatureProvider>)input options:(MLPredictionOptions*)options error:(id*)error {
    if (!options.usesCPUOnly && !([options respondsToSelector:@selector(outputBackings)] && options.outputBackings.count)) {
        id result = [self accelerate:input];
        if (result) return result;
    }
    return [[self original:error] predictionFromFeatures:input options:options error:error];
}
- (void)predictionFromFeatures:(id<MLFeatureProvider>)input completionHandler:(PredictionCompletion)completion {
    [self predictionFromFeatures:input options:0 completionHandler:completion];
}
- (void)predictionFromFeatures:(id<MLFeatureProvider>)input options:(MLPredictionOptions*)options
             completionHandler:(PredictionCompletion)completion {
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
        @autoreleasepool {
            id error = 0;
            id output = options ? [self predictionFromFeatures:input options:options error:&error]
                                : [self predictionFromFeatures:input error:&error];
            completion(output, error);
        }
    });
}
- (id<MLBatchProvider>)predictionsFromBatch:(id<MLBatchProvider>)batch error:(id*)error {
    return [self predictionsFromBatch:batch options:0 error:error];
}
- (id<MLBatchProvider>)predictionsFromBatch:(id<MLBatchProvider>)batch options:(MLPredictionOptions*)options
                                     error:(id*)error {
    Count count = [batch count];
    NSMutableArray* outputs = [NSMutableArray arrayWithCapacity:count];
    for (Count i = 0; i < count; ++i) {
        id features = [batch featuresAtIndex:i];
        id result = options ? [self predictionFromFeatures:features options:options error:error]
                            : [self predictionFromFeatures:features error:error];
        if (!result) return 0;
        [outputs addObject:result];
    }
    return [[[MLArrayBatchProvider alloc] initWithFeatureProviderArray:outputs] autorelease];
}
@end

static id accelerated(NSURL* url, MLModelConfiguration* config) {
    if (![url isFileURL] || (config.computeUnits != MLComputeUnitsAll &&
        config.computeUnits != MLComputeUnitsCPUAndNeuralEngine)) return 0;
    if ([config respondsToSelector:@selector(functionName)] && config.functionName &&
        ![config.functionName isEqual:@"main"]) return 0;
    NSDictionary* spec = catalog[url.path.stringByStandardizingPath];
    if (!spec) return 0;
    uint16_t slot = [spec[@"slot"] unsignedLongValue];
    IuwpNpuInfo sizes;
    if (!slot || iuwp_npu_model_info(slot, &sizes)) return 0;
    IUWPCoreMLModel* model = [[[IUWPCoreMLModel alloc] init] autorelease];
    if (!model) return 0;
    model->source = [url retain];
    model->config = [config copy];
    model->spec = [spec retain];
    model->slot = slot;
    model->sizes = sizes;
    return model;
}

static id configured(id cls, SEL sel, NSURL* url, MLModelConfiguration* config, id* error) {
    if (cls == [MLModel class]) {
        id model = accelerated(url, config);
        if (model) return model;
    }
    return loadConfigured(cls, sel, url, config, error);
}
static id standard(id cls, SEL sel, NSURL* url, id* error) {
    if (cls == [MLModel class]) {
        id model = accelerated(url, [[MLModelConfiguration new] autorelease]);
        if (model) return model;
    }
    return loadDefault(cls, sel, url, error);
}

static void asynchronous(id cls, SEL sel, NSURL* url, MLModelConfiguration* config, LoadCompletion completion) {
    if (cls != [MLModel class] || ![url isFileURL] || !catalog[url.path.stringByStandardizingPath]) {
        loadAsync(cls, sel, url, config, completion);
        return;
    }
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
        @autoreleasepool {
            id model = accelerated(url, config);
            if (model) completion(model, 0);
            else loadAsync(cls, sel, url, config, completion);
        }
    });
}

__attribute__((constructor)) static void install(void) {
    @autoreleasepool {
        catalog = [[NSDictionary dictionaryWithContentsOfFile:@"/Runtime/CoreML.plist"] retain];
        if (!catalog) return;
        Class cls = [MLModel class];
        void* basic = class_getClassMethod(cls, @selector(modelWithContentsOfURL:error:));
        void* configuredMethod = class_getClassMethod(cls, @selector(modelWithContentsOfURL:configuration:error:));
        if (!basic || !configuredMethod) return;
        loadConfigured = method_setImplementation(configuredMethod, configured);
        loadDefault = method_setImplementation(basic, standard);
        void* async = class_getClassMethod(cls, @selector(loadContentsOfURL:configuration:completionHandler:));
        if (async) loadAsync = method_setImplementation(async, asynchronous);
    }
}
