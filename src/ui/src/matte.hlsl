// SPDX-License-Identifier: GPL-2.0-or-later
struct Vertex {
    float4 position : SV_Position;
};

Vertex cover(uint index : SV_VertexID)
{
    Vertex v;
    float2 uv = float2((index << 1) & 2, index & 2);
    v.position = float4(uv * float2(2,-2) + float2(-1,1), 0, 1);
    return v;
}

cbuffer MatteParams : register(b0)
{
    float4 ink;
};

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
    float noiseValue = (5.8 * grain(pixel) + 1.4 * grain(pixel / 2u + 937u)) / 255.0;
    return float4(saturate(ink.rgb + noiseValue), 1);
}
