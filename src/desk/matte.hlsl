// SPDX-License-Identifier: GPL-2.0-or-later
struct Vertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

Vertex cover(uint index : SV_VertexID)
{
    Vertex v;
    v.uv = float2((index << 1) & 2, index & 2);
    v.position = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1);
    return v;
}

// Hash only the physical pixel, never time or the current swap-chain buffer.
float grain(uint2 p)
{
    uint v = p.x * 1597334677u ^ p.y * 3812015801u;
    v ^= v >> 16;
    v *= 2246822519u;
    v ^= v >> 13;
    v *= 3266489917u;
    v ^= v >> 16;
    return float(v & 65535u) / 65535.0 - .5;
}

float4 matte(Vertex v) : SV_Target
{
    uint2 pixel = uint2(v.position.xy);
    float2 cool = (v.uv - float2(.12,.22)) * float2(1.7,1.3);
    float2 warm = (v.uv - float2(.88,.78)) * float2(2.0,1.6);
    float3 ink = float3(17,17,17) + float3(10,10,9) * exp2(-4*dot(cool,cool))
               + float3(8,7,6) * exp2(-3*dot(warm,warm));
    float noiseValue = 5.8 * grain(pixel) + 1.4 * grain(pixel / 2u + 937u);
    return float4((ink + noiseValue) / 255.0, 1);
}
