// SPDX-License-Identifier: MIT
// One invocation writes two 4-pixel Y rows and two centre-sited UV pairs.
// R32UI -> little-endian bytes. The film grade is the same RGBA8 as the PNG.
layout(local_size_x=8,local_size_y=8) in;
layout(rgba8,binding=0) readonly uniform image2D graded;
layout(r32ui,binding=1) writeonly uniform uimage2D packedVideo;
layout(r32ui,binding=4) uniform uimage2D failedVideo;
ivec3 loadRGB(ivec2 p) {
    vec4 c=imageLoad(graded,p);
    if(c.a < .99) imageAtomicAdd(failedVideo,ivec2(0),1u);
    return ivec3(c.rgb*255.+.5);
}
uint yCode(ivec3 s) {
    return 16u+uint((11966*s.r+40254*s.g+4064*s.b+32768)>>16);
}
uint chroma(ivec3 s) {
    // s is a sum, not a rounded average. Preserve the two fractional bits.
    int u=(128<<18)+(1<<17)-6596*s.r-22188*s.g+28784*s.b;
    int v=(128<<18)+(1<<17)+28784*s.r-26145*s.g-2639*s.b;
    return uint(u>>18)|(uint(v>>18)<<8u);
}
uint four(ivec3 a,ivec3 b,ivec3 c,ivec3 d) {
    return yCode(a)|(yCode(b)<<8u)|(yCode(c)<<16u)|(yCode(d)<<24u);
}
void main() {
    ivec2 cell=ivec2(gl_GlobalInvocationID.xy);
    ivec2 p=cell*ivec2(4,2),size=imageSize(graded);
    if(any(greaterThanEqual(p,size))) return;
    ivec3 a=loadRGB(p), b=loadRGB(p+ivec2(1,0)), c=loadRGB(p+ivec2(2,0)), d=loadRGB(p+ivec2(3,0));
    ivec3 e=loadRGB(p+ivec2(0,1)), f=loadRGB(p+ivec2(1,1)), g=loadRGB(p+ivec2(2,1)), h=loadRGB(p+ivec2(3,1));
    imageStore(packedVideo, ivec2(cell.x,p.y),uvec4(four(a,b,c,d)));
    imageStore(packedVideo, ivec2(cell.x,p.y+1),uvec4(four(e,f,g,h)));
    imageStore(packedVideo, ivec2(cell.x,size.y+cell.y),uvec4(chroma(a+b+e+f)|(chroma(c+d+g+h)<<16u)));
}
