// The Direct3D 9 layer counts occlusion queries in a ring of visibility
// results 256 KB long (kVisSize, platform/win32/d3d9_metal.mm): Metal writes
// no result at an offset of 256 KB or more on Apple GPUs (an M5 reads 0
// there), and a larger ring made AC1 hide its world. Checks that a draw is
// counted at the first and the last counter of the ring.
#import <Metal/Metal.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>

int main() {
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) return std::printf("no Metal device: skipped\n"), 0;
        NSError* err = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\n"
                                                        "vertex float4 vs(uint v [[vertex_id]]) {\n"
                                                        "    float2 p[3] = {{-1, -1}, {3, -1}, {-1, 3}};\n"
                                                        "    return float4(p[v], 0, 1);\n}\n"
                                                        "fragment float4 fs() { return float4(1); }\n"
                                               options:nil error:&err];
        MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
        pd.vertexFunction = [lib newFunctionWithName:@"vs"];
        pd.fragmentFunction = [lib newFunctionWithName:@"fs"];
        pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        id<MTLRenderPipelineState> ps = [dev newRenderPipelineStateWithDescriptor:pd error:&err];
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                     width:64 height:64 mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        id<MTLTexture> rt = [dev newTextureWithDescriptor:td];
        const NSUInteger ring = 256u << 10;
        id<MTLBuffer> vis = [dev newBufferWithLength:ring options:MTLResourceStorageModeShared];
        id<MTLCommandQueue> q = [dev newCommandQueue];
        int failures = 0;
        for (NSUInteger off : {(NSUInteger)0, ring - 8}) {
            std::memset(vis.contents, 0, ring);
            id<MTLCommandBuffer> cb = [q commandBuffer];
            MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
            rp.colorAttachments[0].texture = rt;
            rp.colorAttachments[0].loadAction = MTLLoadActionClear;
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            rp.visibilityResultBuffer = vis;
            id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
            [e setRenderPipelineState:ps];
            [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:off];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [e endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            const uint64_t n = *(const uint64_t*)((const char*)vis.contents + off);
            std::printf("offset %lu: %llu samples\n", (unsigned long)off, (unsigned long long)n);
            if (n != 64 * 64) failures++;
        }
        return failures ? 1 : 0;
    }
}
