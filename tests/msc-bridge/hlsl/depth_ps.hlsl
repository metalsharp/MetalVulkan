struct PSOut { float4 color : SV_Target0; float depth : SV_Depth; };
[RootSignature("")]
PSOut main(float4 pos : SV_Position) { PSOut o; o.color = float4(0, 1, 0, 1); o.depth = 0.25; return o; }
