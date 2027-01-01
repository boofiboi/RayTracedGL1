// Copyright (c) 2022 Sultim Tsyrendashiev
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

#ifndef LIGHT_H_
#define LIGHT_H_

struct DirectionalLight
{
    vec3 direction;
    float angularRadius;
    vec3 color;
};

struct SphereLight
{
    vec3 center;
    float radius;
    vec3 color;
};

struct TriangleLight
{
    vec3 position[3];
    vec3 normal;
    float area;
    vec3 color;
};

struct SpotLight
{
    vec3 center;
    float radius;
    vec3 direction;
    float cosAngleInner;
    vec3 color;
    float cosAngleOuter;
};

struct CapsuleLight
{
    vec3 start;
    float radius;
    vec3 end;
    float segLength;
    vec3 color;
};

DirectionalLight decodeAsDirectionalLight(const ShLightEncoded encoded)
{
    DirectionalLight l;
    l.direction = encoded.data_0.xyz;
    l.angularRadius = encoded.data_0.w;
    l.color = encoded.color;

    return l;
}

SphereLight decodeAsSphereLight(const ShLightEncoded encoded)
{
    SphereLight l;
    l.center = encoded.data_0.xyz;
    l.radius = encoded.data_0.w;
    l.color = encoded.color;

    return l;
}

TriangleLight decodeAsTriangleLight(const ShLightEncoded encoded)
{
    TriangleLight l;
    l.position[0] = encoded.data_0.xyz;
    l.position[1] = encoded.data_1.xyz;
    l.position[2] = encoded.data_2.xyz;
    l.color = encoded.color;

    l.normal = vec3(
        encoded.data_0.w, 
        encoded.data_1.w, 
        encoded.data_2.w
    );
    // len is guaranteed to be > 0.0
    float len = length(l.normal);
    l.normal /= len;
    l.area = len * 0.5;

    return l;
}

SpotLight decodeAsSpotLight(const ShLightEncoded encoded)
{
    SpotLight l;
    l.center = encoded.data_0.xyz;
    l.radius = encoded.data_0.w;
    l.direction = encoded.data_1.xyz;
    l.color = encoded.color;
    l.cosAngleInner = encoded.data_2.x;
    l.cosAngleOuter = encoded.data_2.y;
    
    return l;
}

CapsuleLight decodeAsCapsuleLight(const ShLightEncoded encoded)
{
    CapsuleLight l;
    l.start = encoded.data_0.xyz;
    l.radius = encoded.data_0.w;
    l.end = encoded.data_1.xyz;
    l.segLength = encoded.data_1.w;
    l.color = encoded.color;

    return l;
}

float getPolySpotFactor(const vec3 lightNormal, const vec3 lightToSurf)
{
    float ll = max(dot(lightNormal, lightToSurf), 0.0);
    return pow(ll, globalUniform.polyLightSpotlightFactor);
}

float getSpotFactor(float cosA, float cosAInner, float cosAOuter)
{
    return square(smoothstep(cosAOuter, cosAInner, cosA));
}

float isSphereInFront(const vec3 planeNormal, const vec3 planePos, const vec3 sphereCenter, float sphereRadius)
{
    return float(dot(planeNormal, sphereCenter - planePos) > -sphereRadius);
}



// Veach, E. Robust Monte Carlo Methods for Light Transport Simulation
// The change of variables from solid angle measure to area integration measure
// Note: but without |dot(surfNormal, surfaceToLight)|
float getGeometryFactor(const vec3 lightNormal, const vec3 lightToSurface, float surfaceToLightDistance)
{
    return abs(dot(lightNormal, lightToSurface)) / square(surfaceToLightDistance);
}
float getGeometryFactorClamped(const vec3 lightNormal, const vec3 lightToSurface, float surfaceToLightDistance)
{
    return max(0.0, dot(lightNormal, lightToSurface)) * safePositiveRcp(square(surfaceToLightDistance));
}

float safeSolidAngle(float a)
{
    return a > 0.0 && !isnan(a) && !isinf(a) ? clamp(a, 0.0, 4.0 * M_PI) : 0.0;
}

float calcSolidAngleForSphere(float sphereRadius, float distanceToSphereCenter)
{
    // solid angle here is the spherical cap area on a unit sphere
    float sinTheta = sphereRadius / max(sphereRadius, distanceToSphereCenter);
    float cosTheta = sqrt(1.0 - sinTheta * sinTheta);
    return safeSolidAngle(2 * M_PI * (1.0 - cosTheta));
}

float calcSolidAngleForArea(float area, const vec3 areaPosition, const vec3 areaNormal, const vec3 surfPosition)
{
    const DirectionAndLength areaLightToSurf = calcDirectionAndLength(areaPosition, surfPosition);
    // from area measure to solid angle measure
    return safeSolidAngle(area * getGeometryFactor(areaNormal, areaLightToSurf.dir, areaLightToSurf.len));
}



float getLightColorWeight(const vec3 color)
{
    return clamp(getLuminance(color) * 0.1 + 0.9, 1.0, 10.0);
}

float getDirectionalLightWeight(const DirectionalLight l, const vec3 cellCenter, float cellRadius)
{
    return 
        getLightColorWeight(l.color);
}

float getSphereLightWeight(const SphereLight l, const vec3 cellCenter, float cellRadius)
{
    return 
        getLightColorWeight(l.color) * 
        calcSolidAngleForSphere(l.radius, max(length(l.center - cellCenter), cellRadius));
}

float getTriangleLightWeight(const TriangleLight l, const vec3 cellCenter, float cellRadius)
{
    const vec3 triCenter = 
        l.position[0] / 3.0 +
        l.position[1] / 3.0 +
        l.position[2] / 3.0;

    const float aprxTriRadius = 
        length(l.position[0] - triCenter) / 3.0 +
        length(l.position[1] - triCenter) / 3.0 +
        length(l.position[2] - triCenter) / 3.0;

    return 
        getLightColorWeight(l.color) * 
        calcSolidAngleForSphere(aprxTriRadius, max(length(triCenter - cellCenter), cellRadius)) *
        isSphereInFront(l.normal, triCenter, cellCenter, cellRadius);
}

float getSpotLightWeight(const SpotLight l, const vec3 cellCenter, float cellRadius)
{
    const DirectionAndLength toCell = calcDirectionAndLengthSafe(l.center, cellCenter);
    const float cosCenter = dot(l.direction, toCell.dir);
    const float sinAlpha = clamp(cellRadius * safePositiveRcp(toCell.len), 0.0, 1.0);
    const float cosAlpha = sqrt(max(0.0, 1.0 - sinAlpha * sinAlpha));
    const float sinTheta = sqrt(max(0.0, 1.0 - cosCenter * cosCenter));
    const float cosMinAngle = toCell.len <= cellRadius || cosCenter >= cosAlpha
        ? 1.0
        : cosCenter * cosAlpha + sinTheta * sinAlpha;

    return 
        getLightColorWeight(l.color) * 
        calcSolidAngleForSphere(l.radius, max(toCell.len, cellRadius)) *
        getSpotFactor(cosMinAngle, l.cosAngleInner, l.cosAngleOuter) *
        isSphereInFront(l.direction, l.center, cellCenter, cellRadius);
}

float calcCapsuleSolidAngle(const vec3 start, const vec3 end, float segLen, float radius, const vec3 origin, float minDist, out vec3 axis, out float s0, out float h, out float deltaTheta)
{
    vec3 seg = end - start;
    axis = segLen > 1e-5 ? (seg / segLen) : vec3(0.0, 0.0, 1.0);
    vec3 startToOrigin = start - origin;
    s0 = dot(startToOrigin, axis);
    float s1 = s0 + segLen;
    vec3 perp = startToOrigin - s0 * axis;
    h = sqrt(max(dot(perp, perp), max(radius, minDist) * max(radius, minDist)));
    float theta0 = atan(s0, h);
    float theta1 = atan(s1, h);
    deltaTheta = max(theta1 - theta0, 0.0);
    float tClosest = segLen > 1e-5 ? clamp(-s0 / segLen, 0.0, 1.0) : 0.5;
    vec3 closest = start + seg * tClosest;
    float dist = max(length(closest - origin), max(radius, minDist));
    float dwSeg = (2.0 * radius * deltaTheta) / dist;
    float dwCap = calcSolidAngleForSphere(radius, dist);
    return safeSolidAngle(dwSeg + dwCap);
}

float getCapsuleLightWeight(const CapsuleLight l, const vec3 cellCenter, float cellRadius)
{
    vec3 axis;
    float s0;
    float h;
    float deltaTheta;
    float dw = calcCapsuleSolidAngle(l.start, l.end, l.segLength, l.radius, cellCenter, cellRadius, axis, s0, h, deltaTheta);
    return getLightColorWeight(l.color) * dw;
}




struct LightSample
{
    vec3 position;
    vec3 color;
    float dw;
};

LightSample emptyLightSample()
{
    LightSample r;
    r.position = vec3(0);
    r.color = vec3(0);
    r.dw = 0;
    return r;
}

LightSample sampleDirectionalLight(const DirectionalLight l, const vec3 surfPosition, const vec2 pointRnd)
{
    vec3 lightNormal;
    {
        const float diskRadiusAtUnit = sin(max(1e-4, l.angularRadius));
        const vec2 disk = sampleDisk(diskRadiusAtUnit, pointRnd.x, pointRnd.y);
        const mat3 basis = getONB(l.direction);

        lightNormal = normalize(l.direction + basis[0] * disk.x + basis[1] * disk.y);
    }

    LightSample r;
    r.position = surfPosition - lightNormal * MAX_RAY_LENGTH;
    r.color = l.color;
    r.dw = 1.0;
    
    return r;
}

LightSample sampleSphereLight(const SphereLight l, const vec3 surfPosition, const vec2 pointRnd)
{
    const DirectionAndLength toLightCenter = calcDirectionAndLength(surfPosition, l.center);

    // sample hemisphere visible to the surface point
    float ltHsOneOverPdf;
    const vec3 lightNormal = sampleOrientedHemisphere(-toLightCenter.dir, pointRnd.x, pointRnd.y, ltHsOneOverPdf);

    LightSample r;
    r.position = l.center + lightNormal * l.radius;
    r.color = l.color;
    r.dw = calcSolidAngleForSphere(l.radius, toLightCenter.len);

    return r;
}

LightSample sampleTriangleLight(const TriangleLight l, const vec3 surfPosition, const vec2 pointRnd)
{
    LightSample r;
    r.position = sampleTriangle(l.position[0], l.position[1], l.position[2], pointRnd.x, pointRnd.y);
    r.color = l.color * getPolySpotFactor(l.normal, normalize(surfPosition - r.position));
    r.dw = calcSolidAngleForArea(l.area, r.position, l.normal, surfPosition);

    return r;
}

LightSample sampleSpotLight(const SpotLight l, const vec3 surfPosition, const vec2 pointRnd)
{
    LightSample r;
    {
        const vec2 disk = sampleDisk(l.radius, pointRnd.x, pointRnd.y);
        const mat3 basis = getONB(l.direction);

        r.position = l.center + basis[0] * disk.x + basis[1] * disk.y;
    }

    const DirectionAndLength toLightCenter = calcDirectionAndLength(surfPosition, l.center);
    const float cosA = max(dot(l.direction, -toLightCenter.dir), 0.0);
    
    r.color = l.color * getSpotFactor(cosA, l.cosAngleInner, l.cosAngleOuter);
    r.dw = calcSolidAngleForSphere(l.radius, toLightCenter.len);

    return r;
}

LightSample sampleCapsuleLight(const CapsuleLight l, const vec3 surfPosition, const vec2 pointRnd)
{
    vec3 seg = l.end - l.start;
    vec3 axis = l.segLength > 1e-5 ? (seg / l.segLength) : vec3(0.0, 0.0, 1.0);
    vec3 startToSurf = l.start - surfPosition;
    float s0 = dot(startToSurf, axis);
    float s1 = s0 + l.segLength;
    vec3 perp = startToSurf - s0 * axis;
    float h = sqrt(max(dot(perp, perp), l.radius * l.radius));
    float theta0 = atan(s0, h);
    float theta1 = atan(s1, h);
    float deltaTheta = max(theta1 - theta0, 0.0);
    float theta = clamp(mix(theta0, theta1, pointRnd.x), -1.5707, 1.5707);
    float s = h * tan(theta);
    float t = l.segLength > 1e-5 ? clamp((s - s0) / l.segLength, 0.0, 1.0) : 0.5;
    vec3 segPoint = l.start + seg * t;

    const DirectionAndLength toPoint = calcDirectionAndLengthSafe(surfPosition, segPoint);
    vec3 side = cross(axis, toPoint.dir);
    if (dot(side, side) < 1e-6)
    {
        side = getONB(axis)[0];
    }
    else
    {
        side = normalize(side);
    }

    LightSample r;
    r.position = segPoint + side * (l.radius * (pointRnd.y * 2.0 - 1.0));
    float dist = max(toPoint.len, l.radius);
    float dwSeg = (2.0 * l.radius * deltaTheta) / dist;
    float dwCap = calcSolidAngleForSphere(l.radius, dist);
    r.dw = safeSolidAngle(dwSeg + dwCap);
    r.color = l.color;

    return r;
}



float getLightWeight(const ShLightEncoded encoded, const vec3 cellCenter, float cellRadius)
{
    switch (encoded.lightType)
    {
        case LIGHT_TYPE_DIRECTIONAL:    return getDirectionalLightWeight(decodeAsDirectionalLight   (encoded), cellCenter, cellRadius);
        case LIGHT_TYPE_SPHERE:         return getSphereLightWeight     (decodeAsSphereLight        (encoded), cellCenter, cellRadius);
        case LIGHT_TYPE_TRIANGLE:       return getTriangleLightWeight   (decodeAsTriangleLight      (encoded), cellCenter, cellRadius);
        case LIGHT_TYPE_SPOT:           return getSpotLightWeight       (decodeAsSpotLight          (encoded), cellCenter, cellRadius);
        case LIGHT_TYPE_CAPSULE:        return getCapsuleLightWeight    (decodeAsCapsuleLight       (encoded), cellCenter, cellRadius);
        default:                        return 0.0;
    }
}

LightSample sampleLight(const ShLightEncoded encoded, const vec3 surfPosition, const vec2 pointRnd)
{
    switch (encoded.lightType)
    {
        case LIGHT_TYPE_DIRECTIONAL:    return sampleDirectionalLight   (decodeAsDirectionalLight   (encoded), surfPosition, pointRnd);
        case LIGHT_TYPE_SPHERE:         return sampleSphereLight        (decodeAsSphereLight        (encoded), surfPosition, pointRnd);
        case LIGHT_TYPE_TRIANGLE:       return sampleTriangleLight      (decodeAsTriangleLight      (encoded), surfPosition, pointRnd);
        case LIGHT_TYPE_SPOT:           return sampleSpotLight          (decodeAsSpotLight          (encoded), surfPosition, pointRnd);
        case LIGHT_TYPE_CAPSULE:        return sampleCapsuleLight       (decodeAsCapsuleLight       (encoded), surfPosition, pointRnd);
        default:                        return emptyLightSample();
    }
}

#if defined(DESC_SET_GLOBAL_UNIFORM) && defined(DESC_SET_LIGHT_SOURCES)
bool getLightDirectionAndIrradiance(
    const ShLightEncoded encoded,
    const vec3 surfPos,
    const vec3 surfNormal,
    out vec3 outLightDir,
    out vec3 outIrradiance)
{
    outLightDir = vec3(0.0);
    outIrradiance = vec3(0.0);

    vec3 lightColor;
    float dw;

    switch (encoded.lightType)
    {
        case LIGHT_TYPE_SPOT:
        {
            const SpotLight l = decodeAsSpotLight(encoded);
            const DirectionAndLength toLight = calcDirectionAndLengthSafe(surfPos, l.center);
            const float cosA = max(dot(l.direction, -toLight.dir), 0.0);
            outLightDir = toLight.dir;
            lightColor = l.color * getSpotFactor(cosA, l.cosAngleInner, l.cosAngleOuter);
            dw = calcSolidAngleForSphere(l.radius, toLight.len);
            break;
        }
        case LIGHT_TYPE_SPHERE:
        {
            const SphereLight l = decodeAsSphereLight(encoded);
            const DirectionAndLength toLight = calcDirectionAndLengthSafe(surfPos, l.center);
            outLightDir = toLight.dir;
            lightColor = l.color;
            dw = calcSolidAngleForSphere(l.radius, toLight.len);
            break;
        }
        case LIGHT_TYPE_TRIANGLE:
        {
            const TriangleLight l = decodeAsTriangleLight(encoded);
            const vec3 triCenter = (l.position[0] + l.position[1] + l.position[2]) / 3.0;
            const DirectionAndLength toLight = calcDirectionAndLengthSafe(surfPos, triCenter);
            outLightDir = toLight.dir;
            lightColor = l.color * getPolySpotFactor(l.normal, -toLight.dir);
            dw = calcSolidAngleForArea(l.area, triCenter, l.normal, surfPos);
            break;
        }
        case LIGHT_TYPE_DIRECTIONAL:
        {
            const DirectionalLight l = decodeAsDirectionalLight(encoded);
            outLightDir = -l.direction;
            lightColor = l.color;
            dw = 1.0;
            break;
        }
        case LIGHT_TYPE_CAPSULE:
        {
            const CapsuleLight l = decodeAsCapsuleLight(encoded);
            vec3 axis;
            float s0;
            float h;
            float deltaTheta;
            dw = calcCapsuleSolidAngle(l.start, l.end, l.segLength, l.radius, surfPos, 0.0, axis, s0, h, deltaTheta);
            float tClosest = l.segLength > 1e-5 ? clamp(-s0 / l.segLength, 0.0, 1.0) : 0.5;
            vec3 closest = l.start + (l.end - l.start) * tClosest;
            const DirectionAndLength toLight = calcDirectionAndLengthSafe(surfPos, closest);
            outLightDir = toLight.dir;
            lightColor = l.color;
            break;
        }
        default:
        {
            return false;
        }
    }

    const float nl = max(dot(surfNormal, outLightDir), 0.0);
    if (nl <= 0.0 || dw <= 0.0)
    {
        return false;
    }

    outIrradiance = dw * nl * lightColor;
    return true;
}

bool isChangedLightsDeltaSignificant(const vec3 surfPos, const vec3 surfNormal, float refLum)
{
    const uint countCur = min(globalUniform.changedLightCountCur, MAX_CHANGED_LIGHTS_COUNT);
    const uint countPrev = min(globalUniform.changedLightCountPrev, MAX_CHANGED_LIGHTS_COUNT);
    if (globalUniform.frameId == 0 || (countCur == 0 && countPrev == 0))
    {
        return false;
    }

    float diffDelta = 0.0;
    float diffMax = 0.0;

    for (uint i = 0; i < countCur; i++)
    {
        const uint curIdx = globalUniform.changedLightIndicesCur[i >> 2][i & 3];
        const uint prevIdx = lightSources_Index_CurToPrev[curIdx];

        vec3 d;
        vec3 irrCur;
        float lCur = 0.0;
        if (getLightDirectionAndIrradiance(lightSources[curIdx], surfPos, surfNormal, d, irrCur))
        {
            lCur = max(0.0, getLuminance(irrCur) / M_PI);
        }

        float lPrev = 0.0;
        if (prevIdx != UINT32_MAX)
        {
            vec3 irrPrev;
            if (getLightDirectionAndIrradiance(lightSources_Prev[prevIdx], surfPos, surfNormal, d, irrPrev))
            {
                lPrev = max(0.0, getLuminance(irrPrev) / M_PI);
            }
        }

        diffDelta += abs(lCur - lPrev);
        diffMax += max(lCur, lPrev);
    }

    for (uint i = 0; i < countPrev; i++)
    {
        const uint prevIdx = globalUniform.changedLightIndicesPrev[i >> 2][i & 3];
        if (lightSources_Index_PrevToCur[prevIdx] == UINT32_MAX)
        {
            vec3 d;
            vec3 irrPrev;
            if (getLightDirectionAndIrradiance(lightSources_Prev[prevIdx], surfPos, surfNormal, d, irrPrev))
            {
                const float lPrev = max(0.0, getLuminance(irrPrev) / M_PI);
                diffDelta += lPrev;
                diffMax += lPrev;
            }
        }
    }

    const float denom = max(diffMax, refLum * 0.25) + 1e-6;
    return (diffDelta / denom) > 0.15;
}
#endif

#endif // LIGHT_H_
