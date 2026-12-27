#ifndef NRD_COMMON_H_
#define NRD_COMMON_H_

#define NRD_EPS_VAL 1e-6
#define NRD_FP16_MAX_VAL 65504.0
#define NRD_RELAX_MAX_RADIANCE 250.0
#define NRD_MATERIAL_ID_DEFAULT 0.0
#define NRD_MATERIAL_ID_METAL 1.0
#define NRD_MATERIAL_ID_FIRST_PERSON 2.0

float getNrdMaterialId(float metallic, uint instCustomIndex)
{
    if ((instCustomIndex & INSTANCE_CUSTOM_INDEX_FLAG_FIRST_PERSON) != 0)
    {
        return NRD_MATERIAL_ID_FIRST_PERSON;
    }
    return metallic > 0.5 ? NRD_MATERIAL_ID_METAL : NRD_MATERIAL_ID_DEFAULT;
}

float alphaToNrdLinearRoughness(float alphaRoughness)
{
    return sqrt(clamp(alphaRoughness, 0.0, 1.0));
}

vec3 encodeNrdNormalRoughness101010(vec3 n, float linearRoughness)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);

    vec3 r;
    r.y = n.y * 0.5 + 0.5;
    r.x = n.x * 0.5 + r.y;
    r.y -= n.x * 0.5;

    linearRoughness = max(linearRoughness, 1.5 / 512.0);
    float s = n.z < 0.0 ? -linearRoughness : linearRoughness;
    r.z = s * 0.5 + 0.5;

    return r;
}

vec4 packNrdNormalRoughness(vec3 n, float alphaRoughness, float materialId)
{
    float linearRoughness = alphaToNrdLinearRoughness(alphaRoughness);
    return vec4(encodeNrdNormalRoughness101010(n, linearRoughness), clamp(materialId / 3.0, 0.0, 1.0));
}

vec3 nrdLinearToYCoCg(vec3 c)
{
    float Y = dot(c, vec3(0.25, 0.5, 0.25));
    float Co = dot(c, vec3(0.5, 0.0, -0.5));
    float Cg = dot(c, vec3(-0.25, 0.5, -0.25));
    return vec3(Y, Co, Cg);
}

vec3 nrdYCoCgToLinear(vec3 c)
{
    float t = c.x - c.z;
    float r = t + c.y;
    float g = c.x + c.z;
    float b = t - c.y;
    return max(vec3(r, g, b), vec3(0.0));
}

float nrdGetReblurNormHitDist(float hitDist, float viewZ, vec3 hitDistParams, float linearRoughness)
{
    float r = clamp(linearRoughness, 0.0, 1.0);
    float smc = (1.0 - exp2(-200.0 * r * r)) * sqrt(r);
    float f = (hitDistParams.x + abs(viewZ) * hitDistParams.y) * mix(hitDistParams.z, 1.0, smc);
    return max(clamp(hitDist / max(f, NRD_EPS_VAL), 0.0, 1.0), NRD_EPS_VAL);
}

vec3 nrdEnvironmentTermRtg(vec3 Rf0, float NoV, float linearRoughness)
{
    float m = clamp(linearRoughness * linearRoughness, 0.0, 1.0);

    vec4 X;
    X.x = 1.0;
    X.y = NoV;
    X.z = NoV * NoV;
    X.w = NoV * X.z;

    vec4 Y;
    Y.x = 1.0;
    Y.y = m;
    Y.z = m * m;
    Y.w = m * Y.z;

    vec2 m1x = vec2(dot(vec2(0.99044, -1.28514), X.xy), dot(vec2(1.29678, -0.755907), X.xy));
    vec3 m2x = vec3(
        dot(vec3(1.0, 2.92338, 59.4188), X.xyw),
        dot(vec3(20.3225, -27.0302, 222.592), X.xyw),
        dot(vec3(121.563, 626.13, 316.627), X.xyw));

    vec2 m3x = vec2(dot(vec2(0.0365463, 3.32707), X.xy), dot(vec2(9.0632, -9.04756), X.xy));
    vec3 m4x = vec3(
        dot(vec3(1.0, 3.59685, -1.36772), X.xzw),
        dot(vec3(9.04401, -16.3174, 9.22949), X.xzw),
        dot(vec3(5.56589, 19.7886, -20.2123), X.xzw));

    float bias = dot(m1x, Y.xy) / max(dot(m2x, Y.xyw), NRD_EPS_VAL);
    float scale = dot(m3x, Y.xy) / max(dot(m4x, Y.xyw), NRD_EPS_VAL);

    return clamp(Rf0 * scale + bias, vec3(0.0), vec3(1.0));
}

void nrdMaterialFactors(
    vec3 N,
    vec3 V,
    vec3 albedo,
    float metallic,
    float alphaRoughness,
    out vec3 diffFactor,
    out vec3 specFactor,
    out vec3 ro_d)
{
    float NoV = abs(dot(N, V));
    float linearRoughness = alphaToNrdLinearRoughness(alphaRoughness);
    vec3 Rf0 = getSpecularColor(albedo, metallic);
    vec3 Fenv = nrdEnvironmentTermRtg(Rf0, NoV, linearRoughness);

    ro_d = albedo * (1.0 - metallic);
    diffFactor = mix(vec3(0.02), vec3(1.0), ro_d);

    vec3 sf = Fenv * mix(vec3(0.1), vec3(1.0), linearRoughness);
    specFactor = mix(vec3(0.02), vec3(1.0), sf);
}

#endif
