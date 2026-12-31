cbuffer P { column_major float4x4 m; };
struct O { float4 p:SV_Position; float3 c:COLOR; };
O vs(float3 p:POSITION,float3 c:COLOR){O o;o.p=mul(m,float4(p,1));o.c=c;return o;}
float4 ps(O i):SV_Target{return float4(i.c,1);}
