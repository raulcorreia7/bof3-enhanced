#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

// Intel CMAA2-inspired edge classification pass (detects local-max horizontal/vertical edges).
void main()
{
    PostBounds b = ComputePostBounds();
    const float kEdgeThreshold = 0.0625;
    const float kLocalContrast = 1.5;

    float lC = luma709(SampleClamped(b, vec2(0.0)));
    float lR = luma709(SampleClamped(b, vec2(1.0, 0.0)));
    float lB = luma709(SampleClamped(b, vec2(0.0, 1.0)));
    float lL = luma709(SampleClamped(b, vec2(-1.0, 0.0)));
    float lT = luma709(SampleClamped(b, vec2(0.0, -1.0)));

    float dH = max(abs(lC - lR), abs(lC - lL));
    float dV = max(abs(lC - lB), abs(lC - lT));
    float eR = abs(lC - lR);
    float eB = abs(lC - lB);
    float maxAdj = max(max(dH, dV), 1e-4);

    float maskR = (eR >= kEdgeThreshold && eR * kLocalContrast >= maxAdj) ? 1.0 : 0.0;
    float maskB = (eB >= kEdgeThreshold && eB * kLocalContrast >= maxAdj) ? 1.0 : 0.0;
    float diag = abs(lR - lB) >= kEdgeThreshold ? 1.0 : 0.0;
    FragColor = vec4(maskR, maskB, diag, 1.0);
}
