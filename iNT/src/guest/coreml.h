// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal iOS SDK declarations for the freestanding Darwin build.
#pragma once
#include <stdint.h>
typedef unsigned long Count;
typedef enum : long {
    MLComputeUnitsCPUOnly, MLComputeUnitsCPUAndGPU, MLComputeUnitsAll, MLComputeUnitsCPUAndNeuralEngine
} MLComputeUnits;
typedef enum : long {
    MLMultiArrayDataTypeFloat16 = 0x10010, MLMultiArrayDataTypeFloat32 = 0x10020
} MLMultiArrayDataType;

__attribute__((objc_root_class))
@interface NSObject { Class isa; }
+ (instancetype)alloc;
+ (instancetype)new;
+ (Class)class;
- (instancetype)init;
- (id)copy;
- (id)retain;
- (instancetype)autorelease;
- (void)release;
- (void)dealloc;
- (_Bool)isEqual:(id)other;
- (_Bool)respondsToSelector:(SEL)selector;
@end
@interface NSString : NSObject
- (NSString*)stringByStandardizingPath;
@end
@interface NSURL : NSObject
+ (instancetype)fileURLWithPath:(NSString*)path;
- (_Bool)isFileURL;
- (NSString*)path;
@end
@interface NSNumber : NSObject
+ (instancetype)numberWithInt:(int)value;
- (Count)unsignedLongValue;
@end
@interface NSArray : NSObject
+ (instancetype)arrayWithObjects:(const id*)values count:(Count)count;
- (Count)count;
- (id)objectAtIndexedSubscript:(Count)index;
@end
@interface NSMutableArray : NSArray
+ (instancetype)arrayWithCapacity:(Count)size;
- (void)addObject:(id)object;
@end
@interface NSDictionary : NSObject
- (Count)count;
+ (instancetype)dictionaryWithContentsOfFile:(NSString*)path;
+ (instancetype)dictionaryWithObject:(id)value forKey:(id)key;
- (id)objectForKeyedSubscript:(id)key;
@end
@interface NSMutableDictionary : NSDictionary
+ (instancetype)dictionaryWithCapacity:(Count)capacity;
- (void)setObject:(id)value forKeyedSubscript:(id)key;
@end
@interface MLModelConfiguration : NSObject
@property MLComputeUnits computeUnits;
- (NSString*)functionName;
@end
@interface MLPredictionOptions : NSObject
@property _Bool usesCPUOnly;
- (NSDictionary*)outputBackings;
@end
@interface MLMultiArray : NSObject
- (instancetype)initWithShape:(NSArray*)shape dataType:(MLMultiArrayDataType)type error:(id*)error;
- (MLMultiArrayDataType)dataType;
- (void*)dataPointer;
- (Count)count;
- (NSArray*)shape;
- (NSArray*)strides;
@end
@interface MLFeatureValue : NSObject
+ (instancetype)featureValueWithMultiArray:(MLMultiArray*)array;
- (MLMultiArray*)multiArrayValue;
- (void*)imageBufferValue;
@end
@protocol MLFeatureProvider
- (MLFeatureValue*)featureValueForName:(NSString*)name;
@end
@interface MLDictionaryFeatureProvider : NSObject <MLFeatureProvider>
- (instancetype)initWithDictionary:(NSDictionary*)dictionary error:(id*)error;
@end
@protocol MLBatchProvider
- (Count)count;
- (id<MLFeatureProvider>)featuresAtIndex:(Count)index;
@end
@interface MLArrayBatchProvider : NSObject <MLBatchProvider>
- (instancetype)initWithFeatureProviderArray:(NSArray*)features;
@end
@class MLModel;
typedef void (^LoadCompletion)(MLModel*, id);
typedef void (^PredictionCompletion)(id<MLFeatureProvider>, id);
@interface MLModel : NSObject
+ (void)loadContentsOfURL:(NSURL*)url configuration:(MLModelConfiguration*)config completionHandler:(LoadCompletion)completion;
+ (instancetype)modelWithContentsOfURL:(NSURL*)url error:(id*)error;
+ (instancetype)modelWithContentsOfURL:(NSURL*)url configuration:(MLModelConfiguration*)configuration error:(id*)error;
- (id<MLFeatureProvider>)predictionFromFeatures:(id<MLFeatureProvider>)input error:(id*)error;
- (id<MLFeatureProvider>)predictionFromFeatures:(id<MLFeatureProvider>)input options:(MLPredictionOptions*)options error:(id*)error;
- (void)predictionFromFeatures:(id<MLFeatureProvider>)input completionHandler:(PredictionCompletion)completion;
- (void)predictionFromFeatures:(id<MLFeatureProvider>)input options:(MLPredictionOptions*)options completionHandler:(PredictionCompletion)completion;
- (id<MLBatchProvider>)predictionsFromBatch:(id<MLBatchProvider>)batch error:(id*)error;
- (id<MLBatchProvider>)predictionsFromBatch:(id<MLBatchProvider>)batch options:(MLPredictionOptions*)options error:(id*)error;
- (id)modelDescription;
- (MLModelConfiguration*)configuration;
@end
