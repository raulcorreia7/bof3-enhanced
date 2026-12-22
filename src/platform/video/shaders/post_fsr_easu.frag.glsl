#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"

float FsrLuma(vec3 c)
{
    return 0.5 * c.g + 0.25 * (c.r + c.b);
}

void AccumDir(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE)
{
    float dc = max(abs(lD - lC), abs(lC - lB));
    float dirX = lD - lB;
    dir.x += dirX * w;
    float lenX = clamp(abs(dirX) / max(dc, 1e-4), 0.0, 1.0);
    len += lenX * lenX * w;

    float dV = max(abs(lE - lC), abs(lC - lA));
    float dirY = lE - lA;
    dir.y += dirY * w;
    float lenY = clamp(abs(dirY) / max(dV, 1e-4), 0.0, 1.0);
    len += lenY * lenY * w;
}

void FsrTap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 dirOrtho, vec2 len, float lob, float clp, vec3 c)
{
    vec2 v = vec2(dot(off, dir), dot(off, dirOrtho)) * len;
    float d2 = min(dot(v, v), clp);
    float wB = 0.4 * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB = (25.0 / 16.0) * (wB * wB) - (25.0 / 16.0 - 1.0);
    float w = wB * (wA * wA);
    aC += c * w;
    aW += w;
}

void main()
{
    PostBounds b = ComputePostBounds();
    vec2 pp = b.pos - 0.5;
    vec2 fp = floor(pp);
    vec2 f = pp - fp;
    vec2 base = fp + 0.5;

    vec3 b0 = SampleClampedPos(b, base + vec2( 0.0, -1.0));
    vec3 c  = SampleClampedPos(b, base + vec2( 1.0, -1.0));
    vec3 e  = SampleClampedPos(b, base + vec2(-1.0,  0.0));
    vec3 f0 = SampleClampedPos(b, base);
    vec3 g  = SampleClampedPos(b, base + vec2( 1.0,  0.0));
    vec3 h  = SampleClampedPos(b, base + vec2( 2.0,  0.0));
    vec3 i  = SampleClampedPos(b, base + vec2(-1.0,  1.0));
    vec3 j  = SampleClampedPos(b, base + vec2( 0.0,  1.0));
    vec3 k  = SampleClampedPos(b, base + vec2( 1.0,  1.0));
    vec3 l  = SampleClampedPos(b, base + vec2( 2.0,  1.0));
    vec3 n  = SampleClampedPos(b, base + vec2( 0.0,  2.0));
    vec3 o  = SampleClampedPos(b, base + vec2( 1.0,  2.0));

    float lb = FsrLuma(b0); float lc = FsrLuma(c);
    float le = FsrLuma(e); float lf = FsrLuma(f0); float lg = FsrLuma(g); float lh = FsrLuma(h);
    float li = FsrLuma(i); float lj = FsrLuma(j);  float lk = FsrLuma(k); float ll = FsrLuma(l);
    float ln = FsrLuma(n); float lo = FsrLuma(o);

    vec2 dir = vec2(0.0);
    float len = 0.0;
    AccumDir(dir, len, (1.0 - f.x) * (1.0 - f.y), lb, le, lf, lg, lj);
    AccumDir(dir, len, f.x * (1.0 - f.y), lc, lf, lg, lh, lk);
    AccumDir(dir, len, (1.0 - f.x) * f.y, lf, li, lj, lk, ln);
    AccumDir(dir, len, f.x * f.y, lg, lj, lk, ll, lo);

    float dirLen2 = dot(dir, dir);
    dir = dirLen2 < 1e-6 ? vec2(1.0, 0.0) : (dir * inversesqrt(dirLen2));
    vec2 dirOrtho = vec2(-dir.y, dir.x);

    len *= 0.5;
    len *= len;
    float stretch = 1.0 / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;

    vec3 min4 = min(min(f0, g), min(j, k));
    vec3 max4 = max(max(f0, g), max(j, k));

    vec3 aC = vec3(0.0);
    float aW = 0.0;
    FsrTap(aC, aW, vec2( 0.0, -1.0) - f, dir, dirOrtho, len2, lob, clp, b0);
    FsrTap(aC, aW, vec2( 1.0, -1.0) - f, dir, dirOrtho, len2, lob, clp, c);
    FsrTap(aC, aW, vec2(-1.0,  0.0) - f, dir, dirOrtho, len2, lob, clp, e);
    FsrTap(aC, aW, -f,                   dir, dirOrtho, len2, lob, clp, f0);
    FsrTap(aC, aW, vec2( 1.0,  0.0) - f, dir, dirOrtho, len2, lob, clp, g);
    FsrTap(aC, aW, vec2( 2.0,  0.0) - f, dir, dirOrtho, len2, lob, clp, h);
    FsrTap(aC, aW, vec2(-1.0,  1.0) - f, dir, dirOrtho, len2, lob, clp, i);
    FsrTap(aC, aW, vec2( 0.0,  1.0) - f, dir, dirOrtho, len2, lob, clp, j);
    FsrTap(aC, aW, vec2( 1.0,  1.0) - f, dir, dirOrtho, len2, lob, clp, k);
    FsrTap(aC, aW, vec2( 2.0,  1.0) - f, dir, dirOrtho, len2, lob, clp, l);
    FsrTap(aC, aW, vec2( 0.0,  2.0) - f, dir, dirOrtho, len2, lob, clp, n);
    FsrTap(aC, aW, vec2( 1.0,  2.0) - f, dir, dirOrtho, len2, lob, clp, o);

    FragColor = vec4(clamp(aC / max(aW, 1e-5), min4, max4), 1.0);
}
