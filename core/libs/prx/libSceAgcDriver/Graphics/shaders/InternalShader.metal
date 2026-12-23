#include <metal_stdlib>
using namespace metal;

#define SET_PARAMETER(set) constant ulong* aps5_set##set [[buffer(set)]]
#define PUSH_PARAMETER constant uint* aps5_push [[buffer(8)]]
#define SET_BUFFER(type, set, binding) (reinterpret_cast<device type*>(aps5_set##set[APS5_SLOT_##set##_##binding]))
#define PUSH_UINT(dword) (aps5_push[dword])
