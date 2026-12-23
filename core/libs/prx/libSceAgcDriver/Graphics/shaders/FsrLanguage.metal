inline float asfloat(uint value) { return as_type<float>(value); }
inline float2 asfloat(uint2 value) { return as_type<float2>(value); }
inline float3 asfloat(uint3 value) { return as_type<float3>(value); }
inline float4 asfloat(uint4 value) { return as_type<float4>(value); }
inline uint asuint(float value) { return as_type<uint>(value); }
inline uint2 asuint(float2 value) { return as_type<uint2>(value); }
inline uint3 asuint(float3 value) { return as_type<uint3>(value); }
inline uint4 asuint(float4 value) { return as_type<uint4>(value); }
inline uint f32tof16(float value) { return uint(as_type<ushort>(half(value))); }
inline float f16tof32(uint value) { return float(as_type<half>(ushort(value))); }
#define lerp mix
#define rcp(value) (1.0f / (value))
