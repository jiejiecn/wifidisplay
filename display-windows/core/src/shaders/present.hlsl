// SPDX-License-Identifier: GPL-3.0-only
// NV12 (BT.709 limited range) to RGB, and the premultiplied overlay.

cbuffer Params : register(b0) {
  float chromaShift;  // H.264 chroma is co-sited with the left luma column
  float3 pad;
};

Texture2D lumaTex : register(t0);    // also the overlay bitmap
Texture2D chromaTex : register(t1);
SamplerState linearClamp : register(s0);

struct Vertex {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

// One triangle covering the viewport. The corner index comes from a vertex buffer (no SV_VertexID on 9.1).
Vertex vsQuad(float2 corner : POSITION) {
  Vertex v;
  v.uv = corner;
  v.position = float4(corner.x * 2.0 - 1.0, 1.0 - corner.y * 2.0, 0.0, 1.0);
  return v;
}

float4 psVideo(Vertex v) : SV_Target {
  float y = lumaTex.Sample(linearClamp, v.uv).r;
  float2 c = chromaTex.Sample(linearClamp, v.uv + float2(chromaShift, 0.0)).rg;
  y = (y - 16.0 / 255.0) * (255.0 / 219.0);
  c = (c - 128.0 / 255.0) * (255.0 / 224.0);
  float3 rgb = float3(y + 1.5748 * c.y,
                      y - 0.187324 * c.x - 0.468124 * c.y,
                      y + 1.8556 * c.x);
  return float4(saturate(rgb), 1.0);
}

float4 psOverlay(Vertex v) : SV_Target {
  return lumaTex.Sample(linearClamp, v.uv);
}
