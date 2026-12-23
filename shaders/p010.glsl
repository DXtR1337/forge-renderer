// SPDX-License-Identifier: MIT
// Little-endian P010. One thread is one 2x2 footprint, two words of luma,
// one of centred chroma. Read graded half floats directly to avoid an 8-bit stage.
layout(local_size_x=8,local_size_y=8) in;
layout(rgba16f,binding=0) readonly uniform image2D graded;
layout(r32ui,binding=1) writeonly uniform uimage2D packedVideo;
layout(r32ui,binding=4) uniform uimage2D failedVideo;
vec3 loadRGB(ivec2 p) {
    vec4 c=imageLoad(graded,p);
    if(c.a < .99 || any(isnan(c)) || any(isinf(c))) imageAtomicAdd(failedVideo,ivec2(0),1u);
    return clamp(c.rgb,0.,1.);
}
float Y(vec3 a) { return dot(a,vec3(.2126,.7152,.0722)); }
uint two(float a,float b) {return (uint(a+.5)<<6u)|(uint(b+.5)<<22u);}
uint yy(vec3 a,vec3 b) {return two(64.+876.*Y(a),64.+876.*Y(b));}
void main() {
    ivec2 cell=ivec2(gl_GlobalInvocationID.xy);
    ivec2 p=cell*2,size=imageSize(graded);
    if(any(greaterThanEqual(p,size)))return;
    vec3 a=loadRGB(p),b=loadRGB(p+ivec2(1,0)),c=loadRGB(p+ivec2(0,1)),d=loadRGB(p+ivec2(1,1));
    vec3 rgb=(a+b+c+d)*.25;
    float y=Y(rgb);
    imageStore(packedVideo, ivec2(cell.x,p.y),uvec4(yy(a,b)));
    imageStore(packedVideo, ivec2(cell.x,p.y+1),uvec4(yy(c,d)));
    imageStore(packedVideo, ivec2(cell.x,size.y+cell.y),uvec4(two(512.+448.*(rgb.b-y)/.9278,512.+448.*(rgb.r-y)/.7874)));
}
