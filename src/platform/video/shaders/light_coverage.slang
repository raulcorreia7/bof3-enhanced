module light_coverage;

// See the reserved LightMask coverage codes in light_mask.frag.slang.
public bool weightedEmission(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    return (code >= 26 && code < 64) || (code >= 184 && code <= 206) || code == 241 ||
           code == 253 || code == 254;
}

public float actorHeight(float tag)
{
    int code = int(tag * 255.0 + 0.5);
    if (code < 64)
        return float(code - 26);
    if (code >= 184 && code <= 206)
        return float(code - 184 + 38);
    return tag * 128.0 - 32.0;
}
