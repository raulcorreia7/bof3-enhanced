struct ClearFragIn
{
    [[vk::location(0)]] float4 clearColor : COLOR0;
};

[shader("fragment")]
float4 main(ClearFragIn input) : SV_Target0
{
    return input.clearColor;
}
