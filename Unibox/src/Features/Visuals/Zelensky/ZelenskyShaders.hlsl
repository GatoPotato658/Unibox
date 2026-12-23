#ifdef VERTEX_SHADER
float4 g_ViewProjection[4] : register(c0);
float4 g_EyePos : register(c4);
float4 g_Palette[216] : register(c8);

struct VSInput
{
	float3 position : POSITION0;
	float3 normal : NORMAL0;
	float4 tangent : TANGENT0;
	float2 uv : TEXCOORD0;
	float4 weights : BLENDWEIGHT0;
	float4 indices : BLENDINDICES0;
};

struct VSOutput
{
	float4 position : POSITION;
	float2 uv : TEXCOORD0;
	float3 worldNormal : TEXCOORD1;
	float4 worldTangent : TEXCOORD2;
	float3 eyeDir : TEXCOORD3;
};

VSOutput VS_Skinned(VSInput input)
{
	int4 slots = clamp((int4)(input.indices + 0.5), 0, 71) * 3;
	float4 w = input.weights;
	float wSum = w.x + w.y + w.z + w.w;
	w = (wSum > 1e-5) ? (w / wSum) : float4(1.0, 0.0, 0.0, 0.0);

	float4 row0 = g_Palette[slots.x] * w.x + g_Palette[slots.y] * w.y + g_Palette[slots.z] * w.z + g_Palette[slots.w] * w.w;
	float4 row1 = g_Palette[slots.x + 1] * w.x + g_Palette[slots.y + 1] * w.y + g_Palette[slots.z + 1] * w.z + g_Palette[slots.w + 1] * w.w;
	float4 row2 = g_Palette[slots.x + 2] * w.x + g_Palette[slots.y + 2] * w.y + g_Palette[slots.z + 2] * w.z + g_Palette[slots.w + 2] * w.w;

	float4 localPos = float4(input.position, 1.0);
	float4 worldPos = float4(dot(row0, localPos), dot(row1, localPos), dot(row2, localPos), 1.0);

	VSOutput output;
	output.position = float4(
		dot(g_ViewProjection[0], worldPos),
		dot(g_ViewProjection[1], worldPos),
		dot(g_ViewProjection[2], worldPos),
		dot(g_ViewProjection[3], worldPos));
	output.uv = input.uv;
	output.worldNormal = normalize(float3(dot(row0.xyz, input.normal), dot(row1.xyz, input.normal), dot(row2.xyz, input.normal)));
	output.worldTangent = float4(
		normalize(float3(dot(row0.xyz, input.tangent.xyz), dot(row1.xyz, input.tangent.xyz), dot(row2.xyz, input.tangent.xyz))),
		input.tangent.w);
	output.eyeDir = g_EyePos.xyz - worldPos.xyz;
	return output;
}
#else
sampler g_DiffuseMap : register(s0);
sampler g_NormalMap : register(s1);

float4 g_AmbientLight : register(c0);   // rgb = map ambient, a = entity alpha
float4 g_SunColor : register(c1);       // rgb = key light color, a = specular strength
float4 g_SunDir : register(c2);         // xyz = key light dir, w = hasNormalMap
float4 g_MaterialParams : register(c3); // x = alphaCutoff, y = alphaTestEnabled, z = rimStrength, w = unused

struct PSInput
{
	float2 uv : TEXCOORD0;
	float3 worldNormal : TEXCOORD1;
	float4 worldTangent : TEXCOORD2;
	float3 eyeDir : TEXCOORD3;
};

float4 PS_Lit(PSInput input, float vFace : VFACE) : COLOR0
{
	float4 albedo = tex2D(g_DiffuseMap, input.uv);
	if (g_MaterialParams.y > 0.5)
		clip(albedo.a - g_MaterialParams.x);

	float3 N = normalize(input.worldNormal);
	if (vFace < 0.0)
		N = -N;

	if (g_SunDir.w > 0.5)
	{
		float3 T = normalize(input.worldTangent.xyz - N * dot(input.worldTangent.xyz, N));
		float3 B = normalize(cross(N, T)) * input.worldTangent.w;
		float3 mapN = tex2D(g_NormalMap, input.uv).xyz * 2.0 - 1.0;
		mapN.xy *= 0.85;
		N = normalize(T * mapN.x + B * mapN.y + N * max(mapN.z, 0.1));
	}

	float3 V = normalize(input.eyeDir);
	float3 L = normalize(g_SunDir.xyz);

	// Valve-style Half-Lambert diffuse + hemisphere sky/ground ambient
	float ndl = dot(N, L);
	float halfLambert = ndl * 0.5 + 0.5;
	halfLambert = halfLambert * halfLambert;

	float hemi = N.z * 0.5 + 0.5;
	float3 ambient = g_AmbientLight.rgb * lerp(float3(0.55, 0.55, 0.60), float3(1.10, 1.12, 1.16), hemi);
	float3 diffuse = g_SunColor.rgb * halfLambert;

	// Subtle Blinn-Phong specular + TF2-style rim light
	float3 H = normalize(L + V);
	float spec = pow(saturate(dot(N, H)), 28.0) * g_SunColor.a * saturate(ndl + 0.25);
	float rim = pow(1.0 - saturate(dot(N, V)), 3.5) * g_MaterialParams.z * (0.4 + 0.6 * hemi);

	float3 color = albedo.rgb * (ambient + diffuse) + (g_SunColor.rgb * spec) + (g_AmbientLight.rgb * rim);
	return float4(saturate(color), g_AmbientLight.a * albedo.a);
}
#endif
