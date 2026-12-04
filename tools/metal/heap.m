// what a Metal heap is asked for and what comes back, for the heap RenderBox cannot make
#import <Metal/Metal.h>
static void try(id<MTLDevice> dev, const char* label, NSUInteger size, MTLStorageMode storage, MTLHeapType type, MTLHazardTrackingMode hazard) {
	MTLHeapDescriptor* d = [MTLHeapDescriptor new];
	d.size = size; d.storageMode = storage; d.type = type; d.hazardTrackingMode = hazard;
	id<MTLHeap> h = [dev newHeapWithDescriptor:d];
	printf("%s (size %lu storage %lu type %ld hazard %lu): %s", label, (unsigned long) size, (unsigned long) storage, (long) type, (unsigned long) hazard, h ? "made" : "NIL");
	if (h) printf(", size %lu, max available %lu", (unsigned long) h.size, (unsigned long) [h maxAvailableSizeWithAlignment:16]);
	if (h && type == MTLHeapTypeAutomatic) {
		MTLTextureDescriptor* t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:64 height:64 mipmapped:NO];
		t.storageMode = storage; t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		id<MTLTexture> x = [h newTextureWithDescriptor:t];
		id<MTLBuffer> b = [h newBufferWithLength:4096 options:(storage << MTLResourceStorageModeShift)];
		printf("; texture %s, buffer %s", x ? "made" : "NIL", b ? "made" : "NIL");
	}
	printf("\n");
}
int main(void) { setvbuf(stdout, NULL, _IONBF, 0);
	id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
	printf("device %s; maxBufferLength %lu; hasUnifiedMemory %d; recommendedMaxWorkingSetSize %llu; currentAllocatedSize %lu\n", dev.name.UTF8String, (unsigned long) dev.maxBufferLength, dev.hasUnifiedMemory, dev.recommendedMaxWorkingSetSize, (unsigned long) dev.currentAllocatedSize);
	printf("sparseTileSizeInBytes %lu; supportsFamily Apple7 %d Mac2 %d Metal3 %d\n", (unsigned long) dev.sparseTileSizeInBytes, [dev supportsFamily:MTLGPUFamilyApple7], [dev supportsFamily:MTLGPUFamilyMac2], [dev supportsFamily:MTLGPUFamilyMetal3]);
	MTLTextureDescriptor* t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1024 height:1024 mipmapped:NO];
	t.storageMode = MTLStorageModePrivate; t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	MTLSizeAndAlign sa = [dev heapTextureSizeAndAlignWithDescriptor:t];
	printf("heapTextureSizeAndAlign RGBA8 1024 private: size %lu align %lu\n", (unsigned long) sa.size, (unsigned long) sa.align);
	t.pixelFormat = MTLPixelFormatStencil8; sa = [dev heapTextureSizeAndAlignWithDescriptor:t];
	printf("heapTextureSizeAndAlign Stencil8 1024 private: size %lu align %lu\n", (unsigned long) sa.size, (unsigned long) sa.align);
	t.pixelFormat = MTLPixelFormatRGBA16Float; t.sampleCount = 4; t.textureType = MTLTextureType2DMultisample; sa = [dev heapTextureSizeAndAlignWithDescriptor:t];
	printf("heapTextureSizeAndAlign RGBA16F 1024 4x private: size %lu align %lu\n", (unsigned long) sa.size, (unsigned long) sa.align);
	sa = [dev heapBufferSizeAndAlignWithLength:65536 options:MTLResourceStorageModePrivate];
	printf("heapBufferSizeAndAlign 65536 private: size %lu align %lu\n", (unsigned long) sa.size, (unsigned long) sa.align);
	sa = [dev heapBufferSizeAndAlignWithLength:65536 options:MTLResourceStorageModeShared];
	printf("heapBufferSizeAndAlign 65536 shared: size %lu align %lu\n", (unsigned long) sa.size, (unsigned long) sa.align);
	try(dev, "private automatic", 1 << 20, MTLStorageModePrivate, MTLHeapTypeAutomatic, MTLHazardTrackingModeDefault);
	try(dev, "private automatic untracked", 1 << 20, MTLStorageModePrivate, MTLHeapTypeAutomatic, MTLHazardTrackingModeUntracked);
	try(dev, "private automatic tracked", 1 << 20, MTLStorageModePrivate, MTLHeapTypeAutomatic, MTLHazardTrackingModeTracked);
	try(dev, "shared automatic", 1 << 20, MTLStorageModeShared, MTLHeapTypeAutomatic, MTLHazardTrackingModeDefault);
	
	
	try(dev, "memoryless", 1 << 20, MTLStorageModeMemoryless, MTLHeapTypeAutomatic, MTLHazardTrackingModeDefault);
	try(dev, "private automatic 256MB", 256 << 20, MTLStorageModePrivate, MTLHeapTypeAutomatic, MTLHazardTrackingModeDefault);
	try(dev, "zero", 0, MTLStorageModePrivate, MTLHeapTypeAutomatic, MTLHazardTrackingModeDefault);
	return 0;
}
