struct Inputs {
    float4 input0 [[attribute(0)]];
#if VERTEX_BUFFERS > 1
    float4 input1 [[attribute(1)]];
#endif
#if VERTEX_BUFFERS > 2
    float4 input2 [[attribute(2)]];
#endif
#if VERTEX_BUFFERS > 3
    float4 input3 [[attribute(3)]];
#endif
#if VERTEX_BUFFERS > 4
    float4 input4 [[attribute(4)]];
#endif
#if VERTEX_BUFFERS > 5
    float4 input5 [[attribute(5)]];
#endif
#if VERTEX_BUFFERS > 6
    float4 input6 [[attribute(6)]];
#endif
#if VERTEX_BUFFERS > 7
    float4 input7 [[attribute(7)]];
#endif
#if VERTEX_BUFFERS > 8
    float4 input8 [[attribute(8)]];
#endif
#if VERTEX_BUFFERS > 9
    float4 input9 [[attribute(9)]];
#endif
#if VERTEX_BUFFERS > 10
    float4 input10 [[attribute(10)]];
#endif
#if VERTEX_BUFFERS > 11
    float4 input11 [[attribute(11)]];
#endif
#if VERTEX_BUFFERS > 12
    float4 input12 [[attribute(12)]];
#endif
#if VERTEX_BUFFERS > 13
    float4 input13 [[attribute(13)]];
#endif
#if VERTEX_BUFFERS > 14
    float4 input14 [[attribute(14)]];
#endif
#if VERTEX_BUFFERS > 15
    float4 input15 [[attribute(15)]];
#endif
#if VERTEX_BUFFERS > 16
    float4 input16 [[attribute(16)]];
#endif
#if VERTEX_BUFFERS > 17
    float4 input17 [[attribute(17)]];
#endif
#if VERTEX_BUFFERS > 18
    float4 input18 [[attribute(18)]];
#endif
#if VERTEX_BUFFERS > 19
    float4 input19 [[attribute(19)]];
#endif
#if VERTEX_BUFFERS > 20
    float4 input20 [[attribute(20)]];
#endif
#if VERTEX_BUFFERS > 21
    float4 input21 [[attribute(21)]];
#endif
};

struct Corner {
    VERTEX_POSITION;
    float3 color [[user(locn0)]] [[flat]];
};

vertex Corner main0(Inputs inputs [[stage_in]], uint vertexIndex [[vertex_id]]) {
    const float2 corner(float((vertexIndex << 1) & 2u), float(vertexIndex & 2u));
    float3 color(0.0f);
    color.x += inputs.input0.x;
#if VERTEX_BUFFERS > 1
    color.x += inputs.input1.x * 2.0f;
#endif
#if VERTEX_BUFFERS > 2
    color.x += inputs.input2.x * 4.0f;
#endif
#if VERTEX_BUFFERS > 3
    color.x += inputs.input3.x * 8.0f;
#endif
#if VERTEX_BUFFERS > 4
    color.x += inputs.input4.x * 16.0f;
#endif
#if VERTEX_BUFFERS > 5
    color.x += inputs.input5.x * 32.0f;
#endif
#if VERTEX_BUFFERS > 6
    color.x += inputs.input6.x * 64.0f;
#endif
#if VERTEX_BUFFERS > 7
    color.x += inputs.input7.x * 128.0f;
#endif
#if VERTEX_BUFFERS > 8
    color.y += inputs.input8.x * 1.0f;
#endif
#if VERTEX_BUFFERS > 9
    color.y += inputs.input9.x * 2.0f;
#endif
#if VERTEX_BUFFERS > 10
    color.y += inputs.input10.x * 4.0f;
#endif
#if VERTEX_BUFFERS > 11
    color.y += inputs.input11.x * 8.0f;
#endif
#if VERTEX_BUFFERS > 12
    color.y += inputs.input12.x * 16.0f;
#endif
#if VERTEX_BUFFERS > 13
    color.y += inputs.input13.x * 32.0f;
#endif
#if VERTEX_BUFFERS > 14
    color.y += inputs.input14.x * 64.0f;
#endif
#if VERTEX_BUFFERS > 15
    color.y += inputs.input15.x * 128.0f;
#endif
#if VERTEX_BUFFERS > 16
    color.z += inputs.input16.x * 1.0f;
#endif
#if VERTEX_BUFFERS > 17
    color.z += inputs.input17.x * 2.0f;
#endif
#if VERTEX_BUFFERS > 18
    color.z += inputs.input18.x * 4.0f;
#endif
#if VERTEX_BUFFERS > 19
    color.z += inputs.input19.x * 8.0f;
#endif
#if VERTEX_BUFFERS > 20
    color.z += inputs.input20.x * 16.0f;
#endif
#if VERTEX_BUFFERS > 21
    color.z += inputs.input21.x * 32.0f;
#endif
    return {vertexPosition(float4(corner * 2.0f - 1.0f, 0.5f, 1.0f)), color / 255.0f};
}
