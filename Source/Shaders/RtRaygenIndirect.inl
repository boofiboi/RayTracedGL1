// Copyright (c) 2021-2022 Sultim Tsyrendashiev
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

layout (constant_id = 0) const uint maxAlbedoLayerCount = 0;
layout (constant_id = 1) const uint lightmapLayerIndex = 3;
#define MATERIAL_MAX_ALBEDO_LAYERS maxAlbedoLayerCount
#define MATERIAL_LIGHTMAP_LAYER_INDEX lightmapLayerIndex

//#define FORCE_EVALBRDF_GGX_LOOSE

#define DESC_SET_TLAS 0
#define DESC_SET_FRAMEBUFFERS 1
#define DESC_SET_GLOBAL_UNIFORM 2
#define DESC_SET_VERTEX_DATA 3
#define DESC_SET_TEXTURES 4
#define DESC_SET_RANDOM 5
#define DESC_SET_LIGHT_SOURCES 6
#define DESC_SET_CUBEMAPS 7
#define DESC_SET_RENDER_CUBEMAP 8
#define DESC_SET_RESTIR_INDIRECT 10
#define LIGHT_SAMPLE_METHOD (LIGHT_SAMPLE_METHOD_INDIR)
#include "RaygenCommon.h"
#include "ReservoirIndirect.h"

vec3 getSpecularBounce(const uint seed, uint bounceIndex,
                       const vec3 n, const float roughness, const vec3 surfSpecularColor,
                       const vec3 v, 
                       out float oneOverSourcePdf)
{
    const vec2 u = rndBlueNoise8( seed, RANDOM_SALT_SPEC_BOUNCE( bounceIndex ) ).xy;
    return sampleSmithGGX( n, v, roughness, u[ 0 ], u[ 1 ], oneOverSourcePdf );
}

// n -- surface normal
vec3 getDiffuseBounce(const uint seed, uint bounceIndex, const vec3 n, out float oneOverSourcePdf)
{
    const vec2 u = rndBlueNoise8( seed, RANDOM_SALT_DIFF_BOUNCE( bounceIndex ) ).xy;
    return sampleLambertian( n, u[ 0 ], u[ 1 ], oneOverSourcePdf );
}


#define FIRST_BOUNCE_MIP_BIAS 0
#define SECOND_BOUNCE_MIP_BIAS 32

Surface traceBounce(const vec3 originPosition, float originRoughness, uint originInstCustomIndex,
                    const vec3 bounceDir, float bounceMipBias, out vec3 out_emission)
{
    const ShPayload p = traceIndirectRay(originInstCustomIndex, originPosition, bounceDir); 

    if (!doesPayloadContainHitInfo(p))
    {
        Surface s;
        s.isSky = true;
        return s;
    }

    return hitInfoToSurface_Indirect(
        getHitInfoBounce(p, originPosition, originRoughness, bounceMipBias, out_emission), 
        bounceDir);
}

vec3 processSecondDiffuseBounce(const uint seed, const Surface surf, const vec3 bounceDir, float oneOverPdf)
{
    vec3 emis;
    const Surface hitSurf = traceBounce(surf.position + surf.normal * 0.02,
                                        surf.roughness,
                                        surf.instCustomIndex,
                                        bounceDir,
                                        SECOND_BOUNCE_MIP_BIAS,
                                        emis);
    emis *= globalUniform.emissionMapBoost;

    const float brdfWeight = max(dot(surf.normal, bounceDir), 0.0) * evalBRDFLambertian(1.0) * min(oneOverPdf, 10.0);

    if (hitSurf.isSky)
    {
        return getSky(bounceDir) * brdfWeight;
    }

    const vec3 diffuse = processDirectIllumination(seed, hitSurf, 2);

    return (emis + diffuse) * hitSurf.albedo * brdfWeight;
}

float evalPdfLambertian(const vec3 n, const vec3 l)
{
    return max(dot(n, l), 0.0) / M_PI;
}

float evalPdfSmithGGX(const vec3 n, const vec3 v, const vec3 l, float alpha)
{
    alpha = max(alpha, MIN_GGX_ROUGHNESS);

    const float nv = max(dot(n, v), 0.0);
    const float nl = max(dot(n, l), 0.0);
    if (nv <= 0.0 || nl <= 0.0)
    {
        return 0.0;
    }

    const vec3 h = safeNormalize(v + l);
    const float nh = max(dot(n, h), 0.0);
    const float D = D_GGX(nh, alpha);
    const float G1 = G1_GGX(nv, alpha);

    return (G1 * D) / (4.0 * nv);
}

SampleIndirect processIndirect( const uint seed, const Surface surf, out float oneOverSourcePdf )
{
    float unusedPdf;
    vec3 bounceDir;
    float pSpec = 0.0;
    if (surf.roughness < 0.7)
    {
        const float NoV = max(dot(surf.normal, surf.toViewerDir), 0.0);
        const vec3 F = getFresnelSchlickRoughness(NoV, surf.specularColor, surf.roughness);
        const float specWeight = max(getLuminance(F), 0.0);
        const float diffWeight = max(getLuminance(surf.albedo) * (1.0 - specWeight), 0.0);
        pSpec = clamp(specWeight / max(specWeight + diffWeight, 1e-4), 0.1, 0.9);
    }

    if (pSpec > 0.0 && rnd16(seed, RANDOM_SALT_RESAMPLE_INDIRECT_BASE) < pSpec)
    {
        bounceDir = getSpecularBounce(seed,
                                      1,
                                      surf.normal,
                                      surf.roughness,
                                      surf.specularColor,
                                      surf.toViewerDir,
                                      unusedPdf);
    }
    else
    {
        bounceDir = getDiffuseBounce(seed, 1, surf.normal, unusedPdf);
    }

    if (dot(surf.normal, bounceDir) <= 0.0)
    {
        oneOverSourcePdf = 0.0;
        return emptySampleIndirect();
    }

    const float pdfMix = pSpec > 0.0
        ? (pSpec * evalPdfSmithGGX(surf.normal, surf.toViewerDir, bounceDir, surf.roughness) +
           (1.0 - pSpec) * evalPdfLambertian(surf.normal, bounceDir))
        : evalPdfLambertian(surf.normal, bounceDir);
    oneOverSourcePdf = pdfMix > 1e-5 ? min(1.0 / pdfMix, 30.0) : 0.0;

    vec3 emis;
    const float firstBounceMipBias = mix(1.0, 4.0, surf.roughness);
    const Surface hitSurf = traceBounce(surf.position + surf.normal * 0.01, 
                                        surf.roughness, 
                                        surf.instCustomIndex, 
                                        bounceDir, 
                                        firstBounceMipBias,
                                        emis);
    emis *= globalUniform.emissionMapBoost;

    if (hitSurf.isSky)
    {
        SampleIndirect s;
        s.position  = surf.position + bounceDir * MAX_RAY_LENGTH;
        s.normal    = -bounceDir;
        s.radiance  = getSky(bounceDir);
        
        return s;
    }
    
    vec3 diffuse = processDirectIllumination(seed, hitSurf, 1);

    if (globalUniform.indirSecondBounce != 0)
    {
        const float rrSurvival = clamp(max(hitSurf.albedo.r, max(hitSurf.albedo.g, hitSurf.albedo.b)), 0.15, 1.0);
        if (rnd16(seed, RANDOM_SALT_DIFF_BOUNCE(2) + 3u) < rrSurvival)
        {
            float oneOverPdf_Second;
            const vec3 bounceDir_Second = getDiffuseBounce(seed, 2, hitSurf.normal, oneOverPdf_Second);
            diffuse += processSecondDiffuseBounce(seed,
                                                  hitSurf,
                                                  bounceDir_Second,
                                                  oneOverPdf_Second) / rrSurvival;
        }
    }

    SampleIndirect s;
    s.position  = hitSurf.position;
    s.normal    = hitSurf.normal;
    s.radiance  = (emis + diffuse) * hitSurf.albedo;

    return s;
}

#ifdef RT_RAYGEN_INDIRECT_INIT
void main()
{
    const ivec2 launch = ivec2(gl_LaunchIDEXT.xy);
    const uint phase = globalUniform.frameId & 3u;
    const int ox = int(phase & 1u);
    const int oy = int((phase >> 1u) & 1u);
    const ivec2 pix = ivec2(launch.x * 2 + ox, launch.y * 2 + oy);
    if (pix.x >= int(globalUniform.renderWidth) || pix.y >= int(globalUniform.renderHeight))
    {
        return;
    }

    const uint seed = getRandomSeed(pix, globalUniform.frameId);
    uint salt = RANDOM_SALT_RESAMPLE_INDIRECT_BASE;

    Surface surf = fetchGbufferSurface(pix);
    surf.position += surf.toViewerDir * RAY_ORIGIN_LEAK_BIAS;

    if (surf.isSky)
    {
        restirIndirect_StoreInitialSample( pix, emptySampleIndirect(), 0.0 );
        return;
    }

    float          oneOverSourcePdf;
    SampleIndirect initial = processIndirect( seed, surf, oneOverSourcePdf );

    restirIndirect_StoreInitialSample( pix, initial, oneOverSourcePdf );
}
#endif
