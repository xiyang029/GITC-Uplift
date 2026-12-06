#include "decode_common.hlsli"

Texture2D<float4> final_frame : register(t5);
Texture2D<float4> hud_opacity : register(t6);
cbuffer HudDecodeConstants : register(b1) {
  uint alpha_channel;
};

struct Outputs {
  float4 nr : SV_Target0;
  float4 final : SV_Target1;
};

Outputs main(float4 position : SV_Position) {
  const uint2 pixel = uint2(position.xy);
  const int3 texel = int3(pixel, 0);
  Outputs output;
  output.nr = DecodePixel(pixel);
  // Match the separate composition draw reading N after FP16 RTV conversion.
  const float3 stored = f16tof32(f32tof16(output.nr.rgb));
  const float4 original = source_texture.Load(texel);
  const float4 final_value = final_frame.Load(texel);
  const float4 opacity_value = hud_opacity.Load(texel);
  const float alpha = alpha_channel == 3u ? opacity_value.a : opacity_value.r;
  output.final = final_value;
  output.final.rgb = final_value.rgb + (1.f - alpha) * (stored - original.rgb);
  return output;
}
