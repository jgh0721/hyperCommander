cbuffer Parameters : register(b0)
{
    float4 region; // top-left, width and height in normalized target coordinates
    float4 source; // valid UV range, clockwise quarter turns, transfer (0=SDR,1=PQ,2=HLG)
    float4 coeff; // Kr, Kb, black level, luma gain
    float4 chroma; // center, gain, BT.2020 primaries, planar input
    float4 fields; // backing height, field parity (fallback for unsupported processor formats)
};

struct Vertex
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD;
};

Vertex videoVS(uint id : SV_VertexID)
{
    float2 p = float2(id & 1, id >> 1);
    Vertex v;
    v.position = float4((region.xy + p * region.zw) * float2(2,-2) + float2(-1,1),0,1);
    if (source.z == 1) p = float2(p.y,1-p.x);
    if (source.z == 2) p = 1-p;
    if (source.z == 3) p = float2(1-p.y,p.x);
    v.uv = p * source.xy;
    return v;
}

Texture2D image : register(t0);
Texture2D uv : register(t1);
Texture2D planeV : register(t2);
SamplerState linearClamp : register(s0);

float3 nits(float3 code)
{
    code = saturate(code);
    if (source.w == 1)
    {
        float3 p = pow(code, 32.0/2523);
        return 10000 * pow(max(p-3424.0/4096,0)/(2413.0/128-2392.0/128*p),16384.0/2610);
    }
    float3 scene = lerp(code*code/3,(exp((code-0.55991073)/0.17883277)+0.28466892)/12,step(0.5,code));
    return 1000 * scene * pow(dot(scene,float3(0.2627,0.678,0.0593)),0.2);
}

float4 videoPS(Vertex v) : SV_TARGET
{
    float4 pixel = image.Sample(linearClamp,v.uv);
    if (fields.x > 0)
    {
        float row = (v.uv.y*fields.x - 0.5 - fields.y) * 0.5;
        float2 top = float2(v.uv.x,(floor(row)*2+0.5+fields.y)/fields.x);
        pixel = lerp(image.Sample(linearClamp,top),image.Sample(linearClamp,top+float2(0,2/fields.x)),frac(row));
    }
    if (chroma.w != 0)
    {
        float y = (pixel.r - coeff.z) * coeff.w;
        float2 cbcr = uv.Sample(linearClamp,v.uv).rg;
        if (chroma.w == 2) cbcr.y = planeV.Sample(linearClamp,v.uv).r;
        cbcr = (cbcr-chroma.x)*chroma.y;
        float r = y + 2*(1-coeff.x)*cbcr.y;
        float b = y + 2*(1-coeff.y)*cbcr.x;
        pixel = float4(r,(y-coeff.x*r-coeff.y*b)/(1-coeff.x-coeff.y),b,1);
    }
    if (source.w == 0) return pixel;
    float3 rgb = nits(pixel.rgb);
    float y = dot(rgb,float3(0.2627,0.678,0.0593));
    // A luminance shoulder preserves hue through diffuse white and compresses highlights.
    rgb /= (100+y);
    if (chroma.z != 0)
        rgb = mul(float3x3(1.66049,-0.58764,-0.07285,-0.12455,1.13290,-0.00835,-0.01815,-0.10058,1.11873),rgb);
    rgb = saturate(rgb);
    return float4(lerp(12.92*rgb,1.055*pow(rgb,1.0/2.4)-0.055,step(0.0031308,rgb)),1);
}
