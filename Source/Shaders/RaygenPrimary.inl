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



// This file was originally a raygen shader. But G-buffer decals are drawn
// on primary surfaces, but not in perfect reflections/refractions. Because
// 

// Must be defined:
// - either RAYGEN_PRIMARY_SHADER or RAYGEN_REFL_REFR_SHADER
// - MATERIAL_MAX_ALBEDO_LAYERS

#if defined(RAYGEN_PRIMARY_SHADER) && defined(RAYGEN_REFL_REFR_SHADER)
    #error Only one of RAYGEN_PRIMARY_SHADER and RAYGEN_REFL_REFR_SHADER must be defined
#endif
#if !defined(RAYGEN_PRIMARY_SHADER) && !defined(RAYGEN_REFL_REFR_SHADER)
    #error RAYGEN_PRIMARY_SHADER or RAYGEN_REFL_REFR_SHADER must be defined
#endif
#ifndef MATERIAL_MAX_ALBEDO_LAYERS
    #error MATERIAL_MAX_ALBEDO_LAYERS is not defined
#endif 
#ifndef MATERIAL_LIGHTMAP_LAYER_INDEX
    #error MATERIAL_LIGHTMAP_LAYER_INDEX is not defined
#endif 


#define HITINFO_INL_CLASSIC_SHADING
bool classicShading_PRIM();


#define DESC_SET_TLAS 0
#define DESC_SET_FRAMEBUFFERS 1
#define DESC_SET_GLOBAL_UNIFORM 2
#define DESC_SET_VERTEX_DATA 3
#define DESC_SET_TEXTURES 4
#define DESC_SET_RANDOM 5
#define DESC_SET_LIGHT_SOURCES 6
#define DESC_SET_CUBEMAPS 7
#define DESC_SET_RENDER_CUBEMAP 8
#define DESC_SET_PORTALS 9
#ifdef RAYGEN_REFL_REFR_SHADER
    #define LIGHT_SAMPLE_METHOD (LIGHT_SAMPLE_METHOD_INDIR)
#else
    #define LIGHT_SAMPLE_METHOD (LIGHT_SAMPLE_METHOD_NONE)
#endif
#include "RaygenCommon.h"
#include "NrdCommon.h"

vec2 getMotionVectorForUpscaler(const vec2 motionCurToPrev)
{
    if (any(isnan(motionCurToPrev)) || any(isinf(motionCurToPrev)))
    {
        return vec2(2.0);
    }
    return clamp(motionCurToPrev, vec2(-4.0), vec2(4.0));
}

#define UPSCALER_REACTIVITY_REFLREFR 0.8

vec2 getMotionForInfinitePoint(const ivec2 regularPix)
{
    const vec2 pixelCenterUV = (vec2(regularPix) + vec2(0.5)) / vec2(globalUniform.renderWidth, globalUniform.renderHeight);
    vec3 rayDir = getRayDir(pixelCenterUV);

    vec4 viewSpacePosCur   = vec4(mat3(globalUniform.view)     * rayDir, 0.0);
    vec4 viewSpacePosPrev  = vec4(mat3(globalUniform.viewPrev) * rayDir, 0.0);

    vec4 clipSpacePosCur   = globalUniform.projection     * viewSpacePosCur;
    vec4 clipSpacePosPrev  = globalUniform.projectionPrev * viewSpacePosPrev;

    if (clipSpacePosCur.w <= 1e-4 || clipSpacePosPrev.w <= 1e-4)
    {
        return vec2(2.0);
    }

    vec2 ndcCur            = clipSpacePosCur.xy  / clipSpacePosCur.w;
    vec2 ndcPrev           = clipSpacePosPrev.xy / clipSpacePosPrev.w;

    vec2 screenSpaceCur    = ndcCur  * 0.5 + 0.5;
    vec2 screenSpacePrev   = ndcPrev * 0.5 + 0.5;

    return screenSpacePrev - screenSpaceCur;
}

void storeSky(
    const ivec2 pix, const vec3 rayDir, bool calculateSkyAndStoreToAlbedo, const vec3 throughput, const vec3 mediaFog,
#ifdef RAYGEN_PRIMARY_SHADER
    float firstHitDepthNDC )
#else
    bool wasSplit, bool isFirstPerson )
#endif
{
    imageStore( framebufIsSky, pix, ivec4( 1 ) );

    {
        vec3 skyColor =
            calculateSkyAndStoreToAlbedo
                ? getSkyAlbedo( rayDir )
                : imageLoad( framebufAlbedo, getRegularPixFromCheckerboardPix( pix ) ).rgb;
                
        if( !classicShading_PRIM() )
        {
            skyColor = adjustSky( skyColor );
        }

        imageStore(
            framebufAlbedo, getRegularPixFromCheckerboardPix( pix ), vec4( skyColor, 0.0 ) );
    }

    vec2 m = getMotionForInfinitePoint(getRegularPixFromCheckerboardPix(pix));

    imageStoreNormal(                       pix, vec3(0.0));
    imageStore(framebufMetallicRoughness,   pix, vec4(0.0));
    imageStore(framebufDepthWorld,          pix, vec4(MAX_RAY_LENGTH * 2.0));
#ifdef RAYGEN_PRIMARY_SHADER
    imageStore(framebufMotion,              pix, vec4(m, 0.0, 0.0));
#else
    if (!isFirstPerson)
    {
        imageStore(framebufMotion,          pix, vec4(m, 0.0, 0.0));
        imageStore(framebufMotionDlss,      getRegularPixFromCheckerboardPix(pix), vec4(getMotionVectorForUpscaler(m), 0.0, 0.0));
    }
#endif
    imageStore(framebufSurfacePosition,     pix, vec4(SURFACE_POSITION_INCORRECT));
    imageStore(framebufVisibilityBuffer,    pix, vec4(UINT32_MAX));
    imageStore(framebufViewDirection,       pix, vec4(rayDir, 0.0));
    imageStore(framebufScreenEmisRT,        getRegularPixFromCheckerboardPix( pix ), vec4( 0.0 ) );
    imageStore(framebufAcidFogRT,           getRegularPixFromCheckerboardPix( pix ), vec4( mediaFog, 0.0 ) );
#ifdef RAYGEN_PRIMARY_SHADER
    imageStore(framebufPrimaryToReflRefr,   pix, uvec4(0, 0, PORTAL_INDEX_NONE, 0));
    imageStore(framebufDepthGrad,           pix, vec4(0.0));
    imageStore(framebufDepthNdc,            getRegularPixFromCheckerboardPix(pix), vec4(isnan(firstHitDepthNDC) ? 1.0 : clamp(firstHitDepthNDC, 0.0, 1.0)));
    imageStore(framebufMotionDlss,          getRegularPixFromCheckerboardPix(pix), vec4(getMotionVectorForUpscaler(m), 0.0, 0.0));
    imageStore(framebufThroughput,          pix, vec4(throughput, 0.0));
    imageStore(framebufGlassReflection,     getRegularPixFromCheckerboardPix(pix), vec4(0.0));
    imageStore(framebufGlassReflWeight,     getRegularPixFromCheckerboardPix(pix), vec4(0.0));
    imageStore(framebufReactivity,          getRegularPixFromCheckerboardPix(pix), vec4(0.0));
#else
    imageStore(framebufThroughput,          pix, vec4(throughput, wasSplit ? 1.0 : -1.0));
    imageStore(framebufReactivity,          getRegularPixFromCheckerboardPix(pix), vec4(UPSCALER_REACTIVITY_REFLREFR));
#endif
}

uint getNewRayMedia(int i, uint prevMedia, uint geometryInstanceFlags, float roughness)
{
    const uint hitMedia = getMediaTypeFromFlags(geometryInstanceFlags, roughness);

    // if camera is inside some media, and the first hit is the surface
    // of the same media, then the ray exits it to vacuum
    // (e.g. looking at the water surface from underwater)
    if (prevMedia != MEDIA_TYPE_VACUUM && hitMedia == prevMedia)
    {
       return MEDIA_TYPE_VACUUM;
    }

    return hitMedia;
}

vec3 getWaterNormal(const RayCone rayCone, const vec3 rayDir, const vec3 baseNormal, const vec3 position, bool wasPortal)
{
    const mat3 basis = getONB(baseNormal);
    const vec2 baseUV = vec2(dot(position, basis[0]), dot(position, basis[1])); 


    // how much vertical flow to apply
    float verticality = 1.0 - abs(dot(baseNormal, globalUniform.worldUpVector.xyz));

    // project basis[0] and basis[1] on up vector
    vec2 flowSpeedVertical = 10 * vec2(dot(basis[0], globalUniform.worldUpVector.xyz), 
                                       dot(basis[1], globalUniform.worldUpVector.xyz));

    vec2 flowSpeedHorizontal = vec2(1.0);


    const float uvScale = 0.05 / globalUniform.waterTextureAreaScale;
    vec2 speed0 = uvScale * mix(flowSpeedHorizontal, flowSpeedVertical, verticality) * globalUniform.waterWaveSpeed;
    vec2 speed1 = -0.9 * speed0 * mix(1.0, -0.1, verticality);


    // for texture sampling
    float derivU = globalUniform.waterTextureDerivativesMultiplier * 0.5 * uvScale * getWaterDerivU(rayCone, rayDir, baseNormal);

    // make water sharper if visible through the portal
    if (wasPortal)
    {
        derivU *= 0.1;
    }


    vec2 uv0 = uvScale * baseUV + globalUniform.time * speed0;
    vec3 n0 = getTextureSampleDerivU(globalUniform.waterNormalTextureIndex, uv0, derivU).xyz;
    n0.xy = n0.xy * 2.0 - vec2(1.0);


    vec2 uv1 = 0.8 * uvScale * baseUV + globalUniform.time * speed1;
    vec3 n1 = getTextureSampleDerivU(globalUniform.waterNormalTextureIndex, uv1, derivU).xyz;
    n1.xy = n1.xy * 2.0 - vec2(1.0);


    vec2 uv2 = 0.1 * (uvScale * baseUV + speed0 * sin(globalUniform.time * 0.5));
    vec3 n2 = getTextureSampleDerivU(globalUniform.waterNormalTextureIndex, uv2, derivU).xyz;
    n2.xy = n2.xy * 2.0 - vec2(1.0);


    const float strength = globalUniform.waterWaveStrength;

    const vec3 n = normalize(vec3(0, 0, 1) + strength * (0.25 * n0 + 0.2 * n1 + 0.1 * n2));
    return basis * n;   
}

mat3 lookAt(const vec3 forward, const vec3 worldUp)
{
    vec3 right = cross(forward, worldUp);
    vec3 up = cross(right, forward);

    return mat3(right, up, forward);
}

vec3 getPortalNormal(const vec3 baseNormal, const vec3 inWorldOffset)
{
    if (globalUniform.twirlPortalNormal == 0)
    {
        return -baseNormal;
    }

    float phaseScale = 3;
    float timeScale = 3;
    float waveScale = 0.01;
    float tm = mod(timeScale * globalUniform.time, M_PI * 2);

    const mat3 inLookAt_Plain = lookAt(-baseNormal, globalUniform.worldUpVector.xyz);
    const vec2 localOffset_Plain = vec2(dot(inWorldOffset, inLookAt_Plain[0]), 
                                        dot(inWorldOffset, inLookAt_Plain[1]));

    float distance = length(localOffset_Plain);
    float angle = atan(localOffset_Plain.y, localOffset_Plain.x);

    float phase = sin(phaseScale * sqrt(distance) + angle + tm) + 1.0;
    phase *= waveScale;
    // less weight around center
    phase *= clamp(distance / 20, 0, 1); 

    vec3 localN = { phase, phase, 1.0 };

    return inLookAt_Plain * normalize(localN);
}

bool isBackface( const vec3 normal, const vec3 rayDir )
{
    return dot( normal, -rayDir ) < 0.0;
}

vec3 getNormal( const vec3    position,
                vec3          normal,
                const RayCone rayCone,
                const vec3    rayDir,
                bool          isWater,
                bool          wasPortal )
{
    if( isWater )
    {
        if( isBackface( normal, rayDir ) )
        {
            normal *= -1;
        }

        return getWaterNormal( rayCone, rayDir, normal, position, wasPortal );
    }
    else
    {
        if( isBackface( normal, rayDir ) )
        {
            normal *= -1;
        }

        return normalize( normal );
    }
}

bool classicShading_PRIM()
{
    const ivec2 regularPix = ivec2( gl_LaunchIDEXT.xy );
    return classicShading( regularPix );
}

#ifdef RAYGEN_PRIMARY_SHADER
void main() 
{
    const ivec2 regularPix = ivec2(gl_LaunchIDEXT.xy);
    const ivec2 pix = getCheckerboardPix(regularPix);
    const vec2 inUV = getPixelUVWithJitter(regularPix);

    const vec3 cameraOrigin = globalUniform.cameraPosition.xyz;
    const vec3 cameraRayDir = getRayDir(inUV);
    const vec3 cameraRayDirAX = getRayDirAX(inUV);
    const vec3 cameraRayDirAY = getRayDirAY(inUV);

    const uint randomSeed = getRandomSeed(pix, globalUniform.frameId);
    
    
    const ShPayload primaryPayload = tracePrimaryRay(cameraOrigin, cameraRayDir);


    const uint currentRayMedia = globalUniform.cameraMediaType;


    // resolve properties of the water the camera is submerged in.
    // Global params by default, but if the surface of the water body above the camera
    // carries per-material params (e.g. waterColor / waterDensity from the texture JSON),
    // they take precedence
    vec3  cameraWaterColor   = globalUniform.waterColorAndDensity.rgb;
    float cameraWaterDensity = globalUniform.waterColorAndDensity.a;
    if( currentRayMedia == MEDIA_TYPE_WATER && globalUniform.cameraWaterParamsFromEngine == 0 )
    {
        const ShPayload upProbe = traceWaterProbeRay( cameraOrigin, globalUniform.worldUpVector.xyz );
        if( doesPayloadContainHitInfo( upProbe ) )
        {
            int instId, instCustomIndex;
            unpackInstanceIdAndCustomIndex( upProbe.instIdAndIndex, instId, instCustomIndex );
            int geomIndex, primIndex;
            unpackGeometryAndPrimitiveIndex( upProbe.geomAndPrimIndex, geomIndex, primIndex );
            const ShTriangle tr = getTriangle( instId, instCustomIndex, geomIndex, primIndex );
            if( ( tr.geometryInstanceFlags & GEOM_INST_FLAG_MEDIA_TYPE_WATER ) != 0 )
            {
                cameraWaterColor   = resolveWaterColor( tr.waterColor );
                cameraWaterDensity = resolveWaterDensity( tr.waterDensity );
            }
        }
    }


    // was no hit
    if (!doesPayloadContainHitInfo(primaryPayload))
    {
        vec3 throughput = getMediaTransmittance( currentRayMedia, getMediaSkyDistance( cameraRayDir ), cameraWaterColor, cameraWaterDensity );
        vec3 mediaFog = getWaterVolumetricFog( currentRayMedia, cameraWaterColor, throughput );

        // if sky is a rasterized geometry, it was already rendered to albedo framebuf 
        storeSky(pix, cameraRayDir, globalUniform.skyType != SKY_TYPE_RASTERIZED_GEOMETRY, throughput, mediaFog, MAX_RAY_LENGTH * 2.0);
        return;
    }


    vec2 motionCurToPrev;
    float motionDepthLinearCurToPrev;
    float motionViewZ;
    vec2 gradDepth;
    float firstHitDepthNDC;
    float firstHitDepthLinear;
    vec3 screenEmission;
    const ShHitInfo h = getHitInfoPrimaryRay(primaryPayload, cameraOrigin, cameraRayDirAX, cameraRayDirAY, motionCurToPrev, motionDepthLinearCurToPrev, motionViewZ, gradDepth, firstHitDepthNDC, firstHitDepthLinear, screenEmission);


    vec3 throughput = vec3(1.0);
    vec3 mediaFog = vec3(0.0);
    if( currentRayMedia == MEDIA_TYPE_WATER )
    {
        const vec3 trans = getMediaTransmittance( currentRayMedia, firstHitDepthLinear, cameraWaterColor, cameraWaterDensity );
        throughput *= trans;
        mediaFog += getWaterVolumetricFog( currentRayMedia, cameraWaterColor, trans );
    }
    else
    {
        throughput *= getMediaTransmittance( currentRayMedia, firstHitDepthLinear );
    }


    imageStore(framebufIsSky,               pix, ivec4(0));
    imageStore(framebufAlbedo,              getRegularPixFromCheckerboardPix(pix), vec4(h.albedo, 0.0));
    imageStore(framebufScreenEmisRT,        getRegularPixFromCheckerboardPix(pix), vec4(screenEmission * throughput , 0.0));
    imageStore(framebufAcidFogRT,           getRegularPixFromCheckerboardPix(pix), vec4(getGlowingMediaFog(currentRayMedia, firstHitDepthLinear) + mediaFog, 0));
    imageStoreNormal(                       pix, h.normal);
    imageStore(framebufMetallicRoughness,   pix, vec4(h.metallic, h.roughness, 0, 0));
    imageStore(framebufDepthWorld,          pix, vec4(firstHitDepthLinear));
    // depth gradients is not 2d, to remove vertical/horizontal artifacts
    imageStore(framebufDepthGrad,           pix, vec4(length(gradDepth)));
    imageStore(framebufMotion,              pix, vec4(motionCurToPrev, motionDepthLinearCurToPrev, 0.0));
    imageStore(framebufSurfacePosition,     pix, vec4(h.hitPosition, uintBitsToFloat(h.instCustomIndex)));
    imageStore(framebufVisibilityBuffer,    pix, packVisibilityBuffer(primaryPayload));
    imageStore(framebufViewDirection,       pix, vec4(cameraRayDir, 0.0));
    imageStore(framebufThroughput,          pix, vec4(throughput, 0.0));

    // save some info for refl/refr shader:
    // water params of the media the camera is in (already resolved),
    // per-material water params of the primary hit are re-fetched there from the visibility buffer
    imageStore(framebufPrimaryToReflRefr,   pix, uvec4(h.geometryInstanceFlags, primaryPayload.instIdAndIndex, h.portalIndex, 0));
    imageStore(framebufWaterParams,         getRegularPixFromCheckerboardPix(pix), vec4(cameraWaterColor, cameraWaterDensity));
    imageStore(framebufGlassReflection,     getRegularPixFromCheckerboardPix(pix), vec4(0.0));
    imageStore(framebufGlassReflWeight,     getRegularPixFromCheckerboardPix(pix), vec4(0.0));

    // save info for rasterization and upscalers (FSR/DLSS), but only about primary surface,
    // as reflections/refraction only may be losely represented via rasterization
    imageStore(framebufDepthNdc,            getRegularPixFromCheckerboardPix(pix), vec4(isnan(firstHitDepthNDC) ? 1.0 : clamp(firstHitDepthNDC, 0.0, 1.0)));
    imageStore(framebufMotionDlss,          getRegularPixFromCheckerboardPix(pix), vec4(getMotionVectorForUpscaler(motionCurToPrev), clamp(motionViewZ, -65000.0, 65000.0), 0.0));
    imageStore(framebufReactivity,          getRegularPixFromCheckerboardPix(pix), vec4(0.0));
}
#endif


#ifdef RAYGEN_REFL_REFR_SHADER
void main() 
{
    if (globalUniform.reflectRefractMaxDepth == 0)
    {
        return;
    }


    const ivec2 regularPix = ivec2(gl_LaunchIDEXT.xy);
    const ivec2 pix = getCheckerboardPix(regularPix);
    if (isSkyPix(pix))
    {
        return;
    }

    const uvec4 primaryToReflRefrBuf = texelFetch(framebufPrimaryToReflRefr_Sampler, pix, 0);
    const uint  primaryFlags         = primaryToReflRefrBuf.r;
    const uint  primaryPortalIndex   = primaryToReflRefrBuf.b;
    const uint  reflRefrMask         = GEOM_INST_FLAG_REFLECT | GEOM_INST_FLAG_REFRACT |
                                       GEOM_INST_FLAG_GLASS_IF_SMOOTH | GEOM_INST_FLAG_MIRROR_IF_SMOOTH;
    if ((primaryFlags & reflRefrMask) == 0 &&
        !(isPortalFromFlags(primaryFlags) && primaryPortalIndex != PORTAL_INDEX_NONE))
    {
        return;
    }

    const vec2 primaryMR = texelFetch(framebufMetallicRoughness_Sampler, pix, 0).rg;
    if (!isReflectFromFlags(primaryFlags, primaryMR.g) &&
        !isRefractFromFlags(primaryFlags, primaryMR.g) &&
        !(isPortalFromFlags(primaryFlags) && primaryPortalIndex != PORTAL_INDEX_NONE))
    {
        return;
    }

    const vec2 inUV = getPixelUVWithJitter(regularPix);
    const vec3 cameraRayDir = getRayDir(inUV);
    const uint randomSeed = getRandomSeed(pix, globalUniform.frameId);

    ShHitInfo h;
    h.albedo                                = texelFetch(framebufAlbedo_Sampler, getRegularPixFromCheckerboardPix(pix), 0).rgb;
    h.hitPosition                           = texelFetch(framebufSurfacePosition_Sampler, pix, 0).xyz;
    h.geometryInstanceFlags                 = primaryFlags;
    h.portalIndex                           = primaryPortalIndex;
    h.normal                                = texelFetchNormal(pix);
    h.metallic                              = primaryMR.r;
    h.roughness                             = primaryMR.g;
    {
        // per-material water params of the primary hit, straight from the geometry instance
        int instId, instCustomIndex, geomIndex, primIndex;
        vec2 bary;
        unpackVisibilityBuffer( texelFetch( framebufVisibilityBuffer_Sampler, pix, 0 ),
                                instId, instCustomIndex, geomIndex, primIndex, bary );
        const ShTriangle primaryTriangle = getTriangle( instId, instCustomIndex, geomIndex, primIndex );
        h.waterColor                    = primaryTriangle.waterColor;
        h.waterDensity                  = primaryTriangle.waterDensity;
        h.waterReflectivity             = primaryTriangle.waterReflectivity;
    }
    const vec3  motionBuf                   = texelFetch(framebufMotion_Sampler, pix, 0).rgb;
    vec2        motionCurToPrev             = motionBuf.rg;
    float       motionDepthLinearCurToPrev  = motionBuf.b;
    float       motionViewZ                 = 0.0;
    float       firstHitDepthLinear         = texelFetch(framebufDepthWorld_Sampler, pix, 0).r;
    vec3        screenEmission              = texelFetch(framebufScreenEmisRT_Sampler, getRegularPixFromCheckerboardPix(pix), 0).rgb;
    vec3        fogAccum                    = texelFetch(framebufAcidFogRT_Sampler, getRegularPixFromCheckerboardPix(pix), 0).rgb;
    vec3        throughput                  = texelFetch(framebufThroughput_Sampler, pix, 0).rgb;
    ShPayload currentPayload;
    currentPayload.instIdAndIndex           = primaryToReflRefrBuf.g;
    const bool isFirstPerson =
        ( unpackInstanceIdAndCustomIndex( primaryToReflRefrBuf.g ).y &
          INSTANCE_CUSTOM_INDEX_FLAG_FIRST_PERSON ) != 0;



    RayCone rayCone;
    rayCone.width = 0;
    rayCone.spreadAngle = globalUniform.cameraRayConeSpreadAngle;

    float fullPathLength = firstHitDepthLinear;
    bool wasSplit = false;
    bool wasPortal = false;
    vec3 virtualPos = h.hitPosition;
    mat3 mirrorMatrix = mat3(1.0);
    vec3 rayDir = cameraRayDir;
    uint currentRayMedia = globalUniform.cameraMediaType;
    bool hitInfoWasOverwritten = false;
    vec3 glassReflection = vec3(0.0);
    bool hasGlassRefl = false;
    vec3 glassReflRadiance = vec3(0.0);
    vec3 glassReflWeight = vec3(0.0);
    vec3 glassReflNormal = vec3(0.0, 0.0, 1.0);
    float glassReflViewZ = globalUniform.rayLength * 2.0;
    vec2 glassReflMotion = vec2(0.0);
    float glassReflHitDist = 0.0;


    propagateRayCone(rayCone, firstHitDepthLinear);



    // water params of the media the camera is in, resolved by the primary pass
    vec3 currentWaterColor;
    float currentWaterDensity;
    {
        const vec4 cameraWaterParams = texelFetch(framebufWaterParams_Sampler, getRegularPixFromCheckerboardPix(pix), 0);
        currentWaterColor   = cameraWaterParams.rgb;
        currentWaterDensity = cameraWaterParams.a;
    }

    for (int i = 0; i < globalUniform.reflectRefractMaxDepth; i++)
    {
        const uint instIndex = unpackInstanceIdAndCustomIndex(currentPayload.instIdAndIndex).y;


        bool isPixOdd = isCheckerboardPixOdd(pix) != 0;


        uint newRayMedia =
            getNewRayMedia( i, currentRayMedia, h.geometryInstanceFlags, h.roughness );

        bool isPortal =
            isPortalFromFlags( h.geometryInstanceFlags ) && h.portalIndex != PORTAL_INDEX_NONE;
        bool toRefract = isRefractFromFlags( h.geometryInstanceFlags, h.roughness );
        bool toReflect = isReflectFromFlags( h.geometryInstanceFlags, h.roughness );


        if (!toReflect && !toRefract && !isPortal)
        {
            break;
        }


        const float curIndexOfRefraction = getIndexOfRefraction(currentRayMedia);
        const float newIndexOfRefraction = getIndexOfRefraction(newRayMedia);

        const bool isWater =
            !isPortal && ( newRayMedia == MEDIA_TYPE_WATER || currentRayMedia == MEDIA_TYPE_WATER ||
                           newRayMedia == MEDIA_TYPE_ACID || currentRayMedia == MEDIA_TYPE_ACID );

        const bool isWaterStill = ( h.geometryInstanceFlags & GEOM_INST_FLAG_WATER_STILL ) != 0;
        const vec3 normal =
            getNormal( h.hitPosition, h.normal, rayCone, rayDir, isWater && !isWaterStill, wasPortal );

        vec3  rayOrigin = h.hitPosition;
        bool  doSplit   = false;
        bool  doRefraction;
        vec3  refractionDir;
        float F;

        if (toRefract && calcRefractionDirection(curIndexOfRefraction, newIndexOfRefraction, rayDir, normal, refractionDir))
        {
            doRefraction = true;
            float cosI = abs(dot(normal, rayDir));
            float cosT = abs(dot(normal, refractionDir));
            F = getFresnelDielectric(curIndexOfRefraction, newIndexOfRefraction, cosI, cosT);

            if( isWater )
            {
                F *= resolveWaterReflectivity( h.waterReflectivity );
            }
        }
        else
        {
            // total internal reflection
            doRefraction = false;
            doSplit = false;
            F = 1.0;
        }

        if (doRefraction)
        {
            if (F > 0.0001)
            {
                const vec3 reflDir = reflect( normalize( rayDir ), normal );
                const ShPayload reflPayload = traceReflectionRefractionRay(
                    rayOrigin, reflDir, instIndex, h.geometryInstanceFlags, false );

                if (!doesPayloadContainHitInfo(reflPayload))
                {
                    const vec3 reflTrans = getMediaTransmittance(currentRayMedia, getMediaSkyDistance(reflDir), currentWaterColor, currentWaterDensity);
                    fogAccum += throughput * F * getWaterVolumetricFog(currentRayMedia, currentWaterColor, reflTrans);
                    glassReflection += throughput * F * reflTrans * getSky(reflDir);
                }
                else
                {
                    vec3 reflVirtualPos = virtualPos;
                    float reflRayLen;
                    vec2 reflMotion;
                    float reflMotionDepth;
                    float reflMotionViewZ;
                    vec3 reflEmis;
                    const mat3 reflMirror = (mat3(1.0) - 2.0 * outerProduct(normal, normal)) * mirrorMatrix;
                    const ShHitInfo reflHit = getHitInfoWithRayCone_ReflectionRefraction(
                        reflPayload, rayCone,
                        rayOrigin, reflDir, cameraRayDir,
                        reflMirror,
                        reflVirtualPos,
                        reflRayLen,
                        reflMotion, reflMotionDepth, reflMotionViewZ,
                        reflEmis
                    );
                    const vec3 reflTrans = getMediaTransmittance(currentRayMedia, reflRayLen, currentWaterColor, currentWaterDensity);
                    const vec3 reflFactor = throughput * F * reflTrans;
                    fogAccum += throughput * F * getWaterVolumetricFog(currentRayMedia, currentWaterColor, reflTrans);
                    screenEmission += reflFactor * reflEmis;

                    const bool isInternalRefractiveHit =
                        currentRayMedia == MEDIA_TYPE_GLASS &&
                        isRefractFromFlags(reflHit.geometryInstanceFlags, reflHit.roughness);

                    if (!isInternalRefractiveHit)
                    {
                        if (!hasGlassRefl)
                        {
                            const Surface reflSurf = hitInfoToSurface_Indirect(reflHit, reflDir);
                            const vec3 reflDirect = processDirectIllumination(randomSeed, reflSurf, 1);
                            vec3 reflVirtualNormal = transpose(reflMirror) * reflHit.normal;
                            if (dot(reflVirtualNormal, reflVirtualNormal) < 1e-4)
                            {
                                reflVirtualNormal = vec3(0.0, 0.0, 1.0);
                            }
                            else
                            {
                                reflVirtualNormal = normalize(reflVirtualNormal);
                            }
                            hasGlassRefl = true;
                            glassReflRadiance = reflDirect;
                            glassReflWeight = reflFactor * reflHit.albedo;
                            glassReflNormal = reflVirtualNormal;
                            glassReflViewZ = max(abs((globalUniform.view * vec4(reflVirtualPos, 1.0)).z), 0.01);
                            glassReflMotion = getMotionVectorForUpscaler(reflMotion);
                            glassReflHitDist = clamp(reflRayLen, 0.01, globalUniform.rayLength);
                        }
                        else
                        {
                            vec3 reflRadiance = vec3(0.0);
                            bool usedPrevFrame = false;
                            if (globalUniform.frameId > 1)
                            {
                                const vec4 prevViewPos = globalUniform.viewPrev * vec4(reflHit.hitPosition, 1.0);
                                const vec4 prevClipPos = globalUniform.projectionPrev * prevViewPos;
                                if (prevClipPos.w > 1e-4)
                                {
                                    const vec2 prevUv = (prevClipPos.xy / prevClipPos.w) * 0.5 + 0.5;
                                    if (all(greaterThan(prevUv, vec2(0.0))) && all(lessThan(prevUv, vec2(1.0))))
                                    {
                                        const ivec2 prevRegPix = clamp(
                                            ivec2(prevUv * vec2(globalUniform.renderWidth, globalUniform.renderHeight)),
                                            ivec2(0),
                                            ivec2(int(globalUniform.renderWidth) - 1, int(globalUniform.renderHeight) - 1));
                                        const ivec2 prevCbp = getCheckerboardPix(prevRegPix);
                                        const float prevDepth = texelFetch(framebufDepthWorld_Prev_Sampler, prevCbp, 0).r;
                                        const float expectedDepth = length(prevViewPos.xyz);
                                        const vec3 prevNormal = texelFetchNormal_Prev(prevCbp);
                                        if (prevDepth > 0.0 &&
                                            prevDepth < MAX_RAY_LENGTH * 0.95 &&
                                            abs(prevDepth - expectedDepth) / max(expectedDepth, 1.0) < 0.1 &&
                                            dot(reflHit.normal, prevNormal) > 0.65)
                                        {
                                            vec3 prevColor = texelFetch(framebufPreFinal_Prev_Sampler, prevRegPix, 0).rgb;
                                            if (!any(isnan(prevColor)) && !any(isinf(prevColor)) &&
                                                all(greaterThanEqual(prevColor, vec3(0.0))))
                                            {
                                                reflRadiance = prevColor;
                                                usedPrevFrame = true;
                                            }
                                        }
                                    }
                                }
                            }
                            if (!usedPrevFrame)
                            {
                                const Surface reflSurf = hitInfoToSurface_Indirect(reflHit, reflDir);
                                const vec3 reflDirect = processDirectIllumination(randomSeed, reflSurf, 1);
                                reflRadiance = reflDirect * reflHit.albedo;
                            }
                            glassReflection += reflFactor * reflRadiance;
                        }
                    }
                }
            }

            rayDir = refractionDir;
            throughput *= (1 - F);

            if( ( h.geometryInstanceFlags & GEOM_INST_FLAG_THIN_MEDIA ) != 0 )
            {
                float len = globalUniform.thinMediaWidth / max( 0.001, -dot( normal, rayDir ) );

                rayOrigin += rayDir * len;
                virtualPos += cameraRayDir * len;
                throughput *= getMediaTransmittance( newRayMedia, len, h.waterColor, h.waterDensity );
                fullPathLength += len;
                
                // change media back
                if( calcRefractionDirection( newIndexOfRefraction,
                                             curIndexOfRefraction,
                                             rayDir,
                                             normal,
                                             refractionDir ) )
                {
                    rayDir = refractionDir;
                }
                newRayMedia = currentRayMedia;
            }

            // change media (for thin media, newRayMedia was reverted above - no change)
            if( newRayMedia != currentRayMedia )
            {
                currentRayMedia = newRayMedia;
                if( newRayMedia == MEDIA_TYPE_WATER )
                {
                    currentWaterColor = resolveWaterColor( h.waterColor );
                    currentWaterDensity = resolveWaterDensity( h.waterDensity );
                }
            }
        }
        else if (isPortal)
        {
            const ShPortalInstance portal = g_portals[h.portalIndex];

            const vec3 inCenter = portal.inPosition.xyz;
            const vec3 inWorldOffset = h.hitPosition - inCenter;

            mat3 inLookAt = lookAt(getPortalNormal(normal, inWorldOffset), globalUniform.worldUpVector.xyz);

            const vec3 outCenter = portal.outPosition.xyz;
            const mat3 outLookAt = lookAt(portal.outDirection.xyz, 
                                          portal.outUp.xyz);

            const mat3 portalRot = outLookAt * transpose(inLookAt);
            rayDir = portalRot * rayDir;
            mirrorMatrix = portalRot * mirrorMatrix;

            const vec2 localOffset = vec2(dot(inWorldOffset, inLookAt[0]), 
                                          dot(inWorldOffset, inLookAt[1]));

            rayOrigin = outCenter + localOffset.x * outLookAt[0] + localOffset.y * outLookAt[1];

            wasPortal = true;
        }
        else
        {
            rayDir = reflect( normalize( rayDir ), normal );
            mirrorMatrix = (mat3(1.0) - 2.0 * outerProduct(normal, normal)) * mirrorMatrix;

            if( !isWater )
            {
                throughput *= getFresnelSchlick( max( 0, dot( normal, rayDir ) ),
                                                 getSpecularColor( h.albedo, h.metallic ) );
            }
            else
            {
                throughput *= F;

    #if SHIPPING_HACK
                rayOrigin += rayDir * 0.005;
    #endif
            }
        }

        if (doSplit)
        {
            throughput *= 2;
            wasSplit = true;
        }


        currentPayload = traceReflectionRefractionRay(rayOrigin, rayDir, instIndex, h.geometryInstanceFlags, doRefraction);

        
        if (!doesPayloadContainHitInfo(currentPayload))
        {
            const vec3 trans = getMediaTransmittance(currentRayMedia, getMediaSkyDistance( rayDir ), currentWaterColor, currentWaterDensity);
            fogAccum += getWaterVolumetricFog(currentRayMedia, currentWaterColor, trans) * throughput;
            throughput *= trans;

            storeSky(pix, rayDir, true, throughput, fogAccum, wasSplit, isFirstPerson);
            imageStore(framebufScreenEmisRT, getRegularPixFromCheckerboardPix(pix), vec4(screenEmission, 0.0));
            const ivec2 glassRegPix = getRegularPixFromCheckerboardPix(pix);
            imageStore(framebufGlassReflection, glassRegPix, vec4(glassReflection, 0.0));
            if (hasGlassRefl)
            {
                imageStore(framebufGlassReflRadiance, glassRegPix, vec4(glassReflRadiance, glassReflHitDist));
                imageStore(framebufGlassReflWeight, glassRegPix, vec4(glassReflWeight, 1.0));
                imageStore(framebufGlassReflNormalRoughness, glassRegPix, packNrdNormalRoughness(glassReflNormal, 1.0, NRD_MATERIAL_ID_DEFAULT));
                imageStore(framebufGlassReflViewZ, glassRegPix, vec4(glassReflViewZ, 0.0, 0.0, 0.0));
                imageStore(framebufGlassReflMotion, glassRegPix, vec4(glassReflMotion, 0.0, 0.0));
            }
            return;  
        }

        float rayLen;
        vec3 scrEmis;

        h = getHitInfoWithRayCone_ReflectionRefraction(
            currentPayload, rayCone, 
            rayOrigin, rayDir, cameraRayDir, 
            mirrorMatrix,
            virtualPos, 
            rayLen, 
            motionCurToPrev, motionDepthLinearCurToPrev, motionViewZ,
            scrEmis
        );


        hitInfoWasOverwritten = true;
        vec3 trans = getMediaTransmittance(currentRayMedia, rayLen, currentWaterColor, currentWaterDensity);
        fogAccum += getWaterVolumetricFog(currentRayMedia, currentWaterColor, trans) * throughput;
        screenEmission += scrEmis * trans * throughput;
        throughput *= trans;
        propagateRayCone(rayCone, rayLen);
        fullPathLength += rayLen;
        fogAccum += getGlowingMediaFog(currentRayMedia, rayLen) * (doSplit ? 2.0 : 1.0);
    }


    if (!hitInfoWasOverwritten)
    {
        return;
    }


    imageStore(framebufIsSky,               pix, ivec4(0));
    imageStore(framebufAlbedo,              getRegularPixFromCheckerboardPix(pix), vec4(h.albedo, 0.0));
    imageStore(framebufScreenEmisRT,        getRegularPixFromCheckerboardPix(pix), vec4(screenEmission, 0.0));
    imageStore(framebufAcidFogRT,           getRegularPixFromCheckerboardPix(pix), vec4(fogAccum, 0));
    imageStoreNormal(                       pix, h.normal);
    imageStore(framebufMetallicRoughness,   pix, vec4(h.metallic, h.roughness, 0, 0));
    imageStore(framebufDepthWorld,          pix, vec4(fullPathLength));
    if (!isFirstPerson)
    {
        imageStore(framebufMotion,          pix, vec4(motionCurToPrev, motionDepthLinearCurToPrev, 0.0));
        imageStore(framebufMotionDlss,      regularPix, vec4(getMotionVectorForUpscaler(motionCurToPrev), clamp(motionViewZ, -65000.0, 65000.0), 0.0));
    }
    {
        vec3 virtualNormal = transpose(mirrorMatrix) * h.normal;
        if (dot(virtualNormal, virtualNormal) < 1e-4)
        {
            virtualNormal = vec3(0.0, 0.0, 1.0);
        }
        else
        {
            virtualNormal = normalize(virtualNormal);
        }
        const float psrMatId = getNrdMaterialId(h.metallic, h.instCustomIndex);
        imageStore(framebufNrdNormalRoughness, regularPix, packNrdNormalRoughness(virtualNormal, h.roughness, psrMatId));
        const float virtualViewZ = max(abs((globalUniform.view * vec4(virtualPos, 1.0)).z), 0.01);
        imageStore(framebufNrdViewZ, regularPix, vec4(virtualViewZ, 0.0, 0.0, 0.0));
    }
    imageStore(framebufSurfacePosition,     pix, vec4(h.hitPosition, uintBitsToFloat(h.instCustomIndex)));
    imageStore(framebufVisibilityBuffer,    pix, packVisibilityBuffer(currentPayload));
    imageStore(framebufViewDirection,       pix, vec4(rayDir, 0.0));
    imageStore(framebufThroughput,          pix, vec4(throughput, wasSplit ? 1.0 : -1.0));
    const ivec2 glassRegPix = getRegularPixFromCheckerboardPix(pix);
    imageStore(framebufGlassReflection,     glassRegPix, vec4(glassReflection, 0.0));
    if (hasGlassRefl)
    {
        imageStore(framebufGlassReflRadiance, glassRegPix, vec4(glassReflRadiance, glassReflHitDist));
        imageStore(framebufGlassReflWeight, glassRegPix, vec4(glassReflWeight, 1.0));
        imageStore(framebufGlassReflNormalRoughness, glassRegPix, packNrdNormalRoughness(glassReflNormal, 1.0, NRD_MATERIAL_ID_DEFAULT));
        imageStore(framebufGlassReflViewZ, glassRegPix, vec4(glassReflViewZ, 0.0, 0.0, 0.0));
        imageStore(framebufGlassReflMotion, glassRegPix, vec4(glassReflMotion, 0.0, 0.0));
    }
    imageStore(framebufReactivity,          glassRegPix, vec4(UPSCALER_REACTIVITY_REFLREFR));
}
#endif