#define FRAME_INPUT(binding) (SET_TEXTURE(texture2d<float>, 0, binding))
#define FRAME_SAMPLER(binding) (SET_COMBINED_SAMPLER(0, binding))
#define FRAME_OUTPUT (SET_TEXTURE(FrameOutput, 0, 3))

using FrameOutput = texture2d<float, access::write>;

inline float luma(float3 color) {
    return dot(color, float3(0.299f, 0.587f, 0.114f));
}

inline float4 texelAt(texture2d<float> image, int2 at) {
    return image.read(uint2(at), 0);
}

inline float blockDifference(texture2d<float> previous, texture2d<float> current, int2 origin, int2 motion, int block, int2 last) {
    float sum = 0.0f;
    for (int y = 0; y < block; ++y) {
        for (int x = 0; x < block; ++x) {
            const int2 at = clamp(origin + int2(x, y), int2(0), last);
            const int2 from = clamp(at - motion, int2(0), last);
            sum += abs(texelAt(current, at).r - texelAt(previous, from).r);
        }
    }
    return sum;
}

struct BestMotion {
    constant texture2d<float>& previous;
    constant texture2d<float>& current;
    int2 origin;
    int block;
    int2 last;
    float perTexel;
    int2 motion;
    float cost;

    void start() {
        motion = int2(0);
        cost = blockDifference(previous, current, origin, motion, block, last);
    }

    void consider(int2 candidate) {
        const float candidateCost = blockDifference(previous, current, origin, candidate, block, last) + perTexel * float(abs(candidate.x) + abs(candidate.y));
        if (candidateCost < cost) {
            cost = candidateCost;
            motion = candidate;
        }
    }
};
