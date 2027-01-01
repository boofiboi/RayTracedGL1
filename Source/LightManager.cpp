// Copyright (c) 2021 Sultim Tsyrendashiev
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

#include "LightManager.h"

#include <cmath>
#include <array>
#include <cstring>

#include "Generated/ShaderCommonC.h"
#include "CmdLabel.h"
#include "RgException.h"
#include "TextureManager.h"
#include "Utils.h"

namespace RTGL1
{
constexpr double RG_PI = 3.1415926535897932384626433;

constexpr float MIN_COLOR_SUM     = 0.0001f;
constexpr float MIN_SPHERE_RADIUS = 0.005f;

constexpr uint32_t LIGHT_ARRAY_MAX_SIZE = 4096;

constexpr VkDeviceSize GRID_LIGHTS_COUNT =
    LIGHT_GRID_CELL_SIZE * ( LIGHT_GRID_SIZE_X * LIGHT_GRID_SIZE_Y * LIGHT_GRID_SIZE_Z );

}

RTGL1::LightManager::LightManager( VkDevice                            _device,
                                   std::shared_ptr< MemoryAllocator >& _allocator,
                                   std::shared_ptr< TextureManager >   _textureManager )
    : device( _device )
    , textureManager( std::move( _textureManager ) )
    , regLightCount( 0 )
    , regLightCount_Prev( 0 )
    , dirLightCount( 0 )
    , dirLightCount_Prev( 0 )
    , descSetLayout( VK_NULL_HANDLE )
    , descPool( VK_NULL_HANDLE )
    , descSets{}
{
    lightsBuffer = std::make_shared< AutoBuffer >( _allocator );
    lightsBuffer->Create( sizeof( ShLightEncoded ) * LIGHT_ARRAY_MAX_SIZE,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          "Lights buffer" );

    lightsBuffer_Prev.Init( *_allocator,
                            sizeof( ShLightEncoded ) * LIGHT_ARRAY_MAX_SIZE,
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                            "Lights buffer - prev" );

    for( auto& buf : initialLightsGrid )
    {
        buf.Init( *_allocator,
                  sizeof( ShLightInCell ) * GRID_LIGHTS_COUNT,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                  "Lights grid" );
    }

    prevToCurIndex = std::make_shared< AutoBuffer >( _allocator );
    prevToCurIndex->Create( sizeof( uint32_t ) * LIGHT_ARRAY_MAX_SIZE,
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                            "Lights buffer - prev to cur" );

    curToPrevIndex = std::make_shared< AutoBuffer >( _allocator );
    curToPrevIndex->Create( sizeof( uint32_t ) * LIGHT_ARRAY_MAX_SIZE,
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                            "Lights buffer - cur to prev" );

    CreateDescriptors();
}

RTGL1::LightManager::~LightManager()
{
    vkDestroyDescriptorSetLayout( device, descSetLayout, nullptr );
    vkDestroyDescriptorPool( device, descPool, nullptr );
}

namespace
{

RTGL1::ShLightEncoded EncodeAsDirectionalLight( const RgDirectionalLightUploadInfo& info,
                                                float                               mult )
{
    RgFloat3D direction = info.direction;
    RTGL1::Utils::Normalize( direction.data );

    float angularRadius = 0.5f * RTGL1::Utils::DegToRad( info.angularDiameterDegrees );
    auto  fcolor        = RTGL1::Utils::UnpackColor4DPacked32< RgFloat3D >( info.color );


    RTGL1::ShLightEncoded lt = {};
    lt.lightType             = LIGHT_TYPE_DIRECTIONAL;

    lt.color[ 0 ] = fcolor.data[ 0 ] * info.intensity * mult;
    lt.color[ 1 ] = fcolor.data[ 1 ] * info.intensity * mult;
    lt.color[ 2 ] = fcolor.data[ 2 ] * info.intensity * mult;

    lt.data_0[ 0 ] = direction.data[ 0 ];
    lt.data_0[ 1 ] = direction.data[ 1 ];
    lt.data_0[ 2 ] = direction.data[ 2 ];

    lt.data_0[ 3 ] = angularRadius;

    return lt;
}

RTGL1::ShLightEncoded EncodeAsSphereLight( const RgSphericalLightUploadInfo& info, float mult )
{
    float radius = std::max( RTGL1::MIN_SPHERE_RADIUS, info.radius );
    // disk is visible from the point
    float area = float( RTGL1::RG_PI ) * radius * radius;

    auto fcolor = RTGL1::Utils::UnpackColor4DPacked32< RgFloat3D >( info.color );


    RTGL1::ShLightEncoded lt = {};
    lt.lightType             = LIGHT_TYPE_SPHERE;

    lt.color[ 0 ] = fcolor.data[ 0 ] * info.intensity / area * mult;
    lt.color[ 1 ] = fcolor.data[ 1 ] * info.intensity / area * mult;
    lt.color[ 2 ] = fcolor.data[ 2 ] * info.intensity / area * mult;

    lt.data_0[ 0 ] = info.position.data[ 0 ];
    lt.data_0[ 1 ] = info.position.data[ 1 ];
    lt.data_0[ 2 ] = info.position.data[ 2 ];

    lt.data_0[ 3 ] = radius;

    return lt;
}

RTGL1::ShLightEncoded EncodeAsTriangleLight( const RgPolygonalLightUploadInfo& info,
                                             const RgFloat3D&                  unnormalizedNormal,
                                             float                             mult )
{
    RgFloat3D n   = unnormalizedNormal;
    float     len = RTGL1::Utils::Length( n.data );
    n.data[ 0 ] /= len;
    n.data[ 1 ] /= len;
    n.data[ 2 ] /= len;

    float area = len * 0.5f;
    assert( area > 0.0f );

    auto fcolor = RTGL1::Utils::UnpackColor4DPacked32< RgFloat3D >( info.color );


    RTGL1::ShLightEncoded lt = {};
    lt.lightType             = LIGHT_TYPE_TRIANGLE;

    lt.color[ 0 ] = fcolor.data[ 0 ] * info.intensity / area * mult;
    lt.color[ 1 ] = fcolor.data[ 1 ] * info.intensity / area * mult;
    lt.color[ 2 ] = fcolor.data[ 2 ] * info.intensity / area * mult;

    lt.data_0[ 0 ] = info.positions[ 0 ].data[ 0 ];
    lt.data_0[ 1 ] = info.positions[ 0 ].data[ 1 ];
    lt.data_0[ 2 ] = info.positions[ 0 ].data[ 2 ];

    lt.data_1[ 0 ] = info.positions[ 1 ].data[ 0 ];
    lt.data_1[ 1 ] = info.positions[ 1 ].data[ 1 ];
    lt.data_1[ 2 ] = info.positions[ 1 ].data[ 2 ];

    lt.data_2[ 0 ] = info.positions[ 2 ].data[ 0 ];
    lt.data_2[ 1 ] = info.positions[ 2 ].data[ 1 ];
    lt.data_2[ 2 ] = info.positions[ 2 ].data[ 2 ];

    lt.data_0[ 3 ] = unnormalizedNormal.data[ 0 ];
    lt.data_1[ 3 ] = unnormalizedNormal.data[ 1 ];
    lt.data_2[ 3 ] = unnormalizedNormal.data[ 2 ];

    return lt;
}

RTGL1::ShLightEncoded EncodeAsSpotLight( const RgSpotLightUploadInfo& info, float mult )
{
    RgFloat3D direction = info.direction;
    RTGL1::Utils::Normalize( direction.data );

    float radius = std::max( RTGL1::MIN_SPHERE_RADIUS, info.radius );
    float area   = float( RTGL1::RG_PI ) * radius * radius;

    constexpr auto clampForCos = []( float a ) {
        return std::clamp( a, 0.0f, RTGL1::Utils::DegToRad( 89 ) );
    };

    float angleInner = std::min( info.angleInner, info.angleOuter - RTGL1::Utils::DegToRad( 1 ) );
    float angleOuter = info.angleOuter;

    float cosAngleInner = std::cos( clampForCos( angleInner ) );
    float cosAngleOuter = std::cos( clampForCos( angleOuter ) );

    auto fcolor = RTGL1::Utils::UnpackColor4DPacked32< RgFloat3D >( info.color );


    RTGL1::ShLightEncoded lt = {};
    lt.lightType             = LIGHT_TYPE_SPOT;

    lt.color[ 0 ] = fcolor.data[ 0 ] * info.intensity / area * mult;
    lt.color[ 1 ] = fcolor.data[ 1 ] * info.intensity / area * mult;
    lt.color[ 2 ] = fcolor.data[ 2 ] * info.intensity / area * mult;

    lt.data_0[ 0 ] = info.position.data[ 0 ];
    lt.data_0[ 1 ] = info.position.data[ 1 ];
    lt.data_0[ 2 ] = info.position.data[ 2 ];

    lt.data_0[ 3 ] = radius;

    lt.data_1[ 0 ] = direction.data[ 0 ];
    lt.data_1[ 1 ] = direction.data[ 1 ];
    lt.data_1[ 2 ] = direction.data[ 2 ];

    lt.data_2[ 0 ] = cosAngleInner;
    lt.data_2[ 1 ] = cosAngleOuter;

    return lt;
}

RTGL1::ShLightEncoded EncodeAsCapsuleLight( const RgCapsuleLightUploadInfo& info,
                                            const RgFloat3D&                texColor,
                                            float                           length,
                                            float                           mult )
{
    float radius = std::max( RTGL1::MIN_SPHERE_RADIUS, info.radius );
    float area   = 2.0f * radius * length + float( RTGL1::RG_PI ) * radius * radius;

    auto fcolor = RTGL1::Utils::UnpackColor4DPacked32< RgFloat3D >( info.color );

    RTGL1::ShLightEncoded lt = {};
    lt.lightType             = LIGHT_TYPE_CAPSULE;

    lt.color[ 0 ] = fcolor.data[ 0 ] * texColor.data[ 0 ] * info.intensity / area * mult;
    lt.color[ 1 ] = fcolor.data[ 1 ] * texColor.data[ 1 ] * info.intensity / area * mult;
    lt.color[ 2 ] = fcolor.data[ 2 ] * texColor.data[ 2 ] * info.intensity / area * mult;

    lt.data_0[ 0 ] = info.start.data[ 0 ];
    lt.data_0[ 1 ] = info.start.data[ 1 ];
    lt.data_0[ 2 ] = info.start.data[ 2 ];
    lt.data_0[ 3 ] = radius;

    lt.data_1[ 0 ] = info.end.data[ 0 ];
    lt.data_1[ 1 ] = info.end.data[ 1 ];
    lt.data_1[ 2 ] = info.end.data[ 2 ];
    lt.data_1[ 3 ] = length;

    return lt;
}

uint32_t GetLightArrayEnd( uint32_t regCount, uint32_t dirCount )
{
    // assuming that reg lights are always after directional ones
    return LIGHT_ARRAY_REGULAR_LIGHTS_OFFSET + regCount;
}

}

void RTGL1::LightManager::PrepareForFrame( VkCommandBuffer cmd, uint32_t frameIndex )
{
    regLightCount_Prev = regLightCount;
    dirLightCount_Prev = dirLightCount;

    regLightCount = 0;
    dirLightCount = 0;

    // TODO: similar system to just swap desc sets, instead of actual copying
    if( GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev ) > 0 )
    {
        VkDeviceSize prevCopySize = GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev ) *
                                    sizeof( ShLightEncoded );

        VkBufferCopy info = {
            .srcOffset = 0,
            .dstOffset = 0,
            .size      = prevCopySize,
        };

        vkCmdCopyBuffer(
            cmd, lightsBuffer->GetDeviceLocal(), lightsBuffer_Prev.GetBuffer(), 1, &info );

        VkBufferMemoryBarrier prevBarriers[ 2 ] = {
            {
                .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask       = VK_ACCESS_SHADER_READ_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer              = lightsBuffer_Prev.GetBuffer(),
                .offset              = 0,
                .size                = prevCopySize,
            },
            {
                .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .srcAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
                .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer              = lightsBuffer->GetDeviceLocal(),
                .offset              = 0,
                .size                = prevCopySize,
            },
        };

        vkCmdPipelineBarrier( cmd,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_TRANSFER_BIT |
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                              0,
                              0,
                              nullptr,
                              2,
                              prevBarriers,
                              0,
                              nullptr );
    }

    memset( prevToCurIndex->GetMapped( frameIndex ),
            0xFF,
            sizeof( uint32_t ) * GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev ) );
    // no need to clear curToPrevIndex, as it'll be filled in the cur frame

    uniqueIDToArrayIndex[ frameIndex ].clear();
}

void RTGL1::LightManager::Reset()
{
    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        memset( prevToCurIndex->GetMapped( i ),
                0xFF,
                sizeof( uint32_t ) *
                    std::max( GetLightArrayEnd( regLightCount, dirLightCount ),
                              GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev ) ) );
        memset( curToPrevIndex->GetMapped( i ),
                0xFF,
                sizeof( uint32_t ) *
                    std::max( GetLightArrayEnd( regLightCount, dirLightCount ),
                              GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev ) ) );

        uniqueIDToArrayIndex[ i ].clear();
    }

    regLightCount_Prev = regLightCount = 0;
    dirLightCount_Prev = dirLightCount = 0;
    dirLightDir[ 0 ]                   = 0.0f;
    dirLightDir[ 1 ]                   = -1.0f;
    dirLightDir[ 2 ]                   = 0.0f;
}

RTGL1::LightArrayIndex RTGL1::LightManager::GetIndex( const ShLightEncoded& encodedLight ) const
{
    switch( encodedLight.lightType )
    {
        case LIGHT_TYPE_DIRECTIONAL:
            return LightArrayIndex{ LIGHT_ARRAY_DIRECTIONAL_LIGHT_OFFSET + dirLightCount };
        case LIGHT_TYPE_SPHERE:
        case LIGHT_TYPE_TRIANGLE:
        case LIGHT_TYPE_SPOT:
        case LIGHT_TYPE_CAPSULE:
            return LightArrayIndex{ LIGHT_ARRAY_REGULAR_LIGHTS_OFFSET + regLightCount };
        default: assert( 0 ); return LightArrayIndex{ 0 };
    }
}

void RTGL1::LightManager::IncrementCount( const ShLightEncoded& encodedLight )
{
    switch( encodedLight.lightType )
    {
        case LIGHT_TYPE_DIRECTIONAL: dirLightCount++; break;
        case LIGHT_TYPE_SPHERE:
        case LIGHT_TYPE_TRIANGLE:
        case LIGHT_TYPE_SPOT:
        case LIGHT_TYPE_CAPSULE: regLightCount++; break;
        default: assert( 0 );
    }
}

void RTGL1::LightManager::AddInternal( uint32_t              frameIndex,
                                       uint64_t              uniqueId,
                                       const ShLightEncoded& encodedLight )
{
    if( GetLightArrayEnd( regLightCount, dirLightCount ) >= LIGHT_ARRAY_MAX_SIZE )
    {
        assert( 0 );
        return;
    }

    const LightArrayIndex index = GetIndex( encodedLight );
    IncrementCount( encodedLight );

    auto* dst = lightsBuffer->GetMappedAs< ShLightEncoded* >( frameIndex );
    memcpy( &dst[ index.GetArrayIndex() ], &encodedLight, sizeof( ShLightEncoded ) );


    FillMatchPrev( frameIndex, index, uniqueId );
    // must be unique
    assert( uniqueIDToArrayIndex[ frameIndex ].find( uniqueId ) ==
            uniqueIDToArrayIndex[ frameIndex ].end() );
    // save index for the next frame
    uniqueIDToArrayIndex[ frameIndex ][ uniqueId ] = index;
}

namespace
{

template< typename T >
bool IsLightColorTooDim( const T& l )
{
    if( l.intensity <= 0.00001f )
    {
        return true;
    }

    if( RTGL1::Utils::IsColor4DPacked32Zero< false >( l.color ) )
    {
        return true;
    }

    return false;
}

template< typename T >
float CalculateLightStyle( const T& l, std::span< const float > lightstyles )
{
    const RgLightExtraInfo& extra = l.extra;

    if( extra.exists )
    {
        if( extra.lightstyle >= 0 && size_t( extra.lightstyle ) < lightstyles.size() )
        {
            return lightstyles[ extra.lightstyle ];
        }
        else
        {
            assert( 0 );
        }
    }
    return 1.0f;
}

}

void RTGL1::LightManager::Add( uint32_t frameIndex, const RgSphericalLightUploadInfo& info )
{
    if( IsLightColorTooDim( info ) )
    {
        return;
    }

    float mult = CalculateLightStyle( info, lightstyles );
    if( mult <= 0.0f )
    {
        return;
    }

    AddInternal( frameIndex,
                 info.uniqueID,
                 EncodeAsSphereLight( info, mult ) );
}

void RTGL1::LightManager::Add( uint32_t frameIndex, const RgPolygonalLightUploadInfo& info )
{
    if( IsLightColorTooDim( info ) )
    {
        return;
    }

    float mult = CalculateLightStyle( info, lightstyles );
    if( mult <= 0.0f )
    {
        return;
    }

    RgFloat3D unnormalizedNormal = Utils::GetUnnormalizedNormal( info.positions );
    if( Utils::Dot( unnormalizedNormal.data, unnormalizedNormal.data ) <= 0.0f )
    {
        return;
    }

    AddInternal( frameIndex,
                 info.uniqueID,
                 EncodeAsTriangleLight( info, unnormalizedNormal, mult ) );
}

void RTGL1::LightManager::Add( uint32_t frameIndex, const RgSpotLightUploadInfo& info )
{
    if( IsLightColorTooDim( info ) || info.radius < 0.0f || info.angleOuter <= 0.0f )
    {
        return;
    }

    float mult = CalculateLightStyle( info, lightstyles );
    if( mult <= 0.0f )
    {
        return;
    }

    AddInternal( frameIndex,
                 info.uniqueID,
                 EncodeAsSpotLight( info, mult ) );
}

void RTGL1::LightManager::Add( uint32_t frameIndex, const RgDirectionalLightUploadInfo& info )
{
    if( dirLightCount > 0 )
    {
        static bool warnedOnce = false;
        if( !warnedOnce )
        {
            warnedOnce = true;
            debug::Warning( "Only one directional light is allowed" );
        }
        return;
    }

    if( IsLightColorTooDim( info ) || info.angularDiameterDegrees < 0.0f )
    {
        return;
    }

    float mult = CalculateLightStyle( info, lightstyles );
    if( mult <= 0.0f )
    {
        return;
    }

    ShLightEncoded encoded = EncodeAsDirectionalLight( info, mult );
    dirLightDir[ 0 ]       = encoded.data_0[ 0 ];
    dirLightDir[ 1 ]       = encoded.data_0[ 1 ];
    dirLightDir[ 2 ]       = encoded.data_0[ 2 ];

    AddInternal( frameIndex,
                 info.uniqueID,
                 encoded );
}

void RTGL1::LightManager::Add( uint32_t frameIndex, const RgCapsuleLightUploadInfo& info )
{
    if( IsLightColorTooDim( info ) || info.radius < 0.0f )
    {
        return;
    }

    float mult = CalculateLightStyle( info, lightstyles );
    if( mult <= 0.0f )
    {
        return;
    }

    const float dx     = info.end.data[ 0 ] - info.start.data[ 0 ];
    const float dy     = info.end.data[ 1 ] - info.start.data[ 1 ];
    const float dz     = info.end.data[ 2 ] - info.start.data[ 2 ];
    const float length = std::sqrt( dx * dx + dy * dy + dz * dz );
    if( length <= 1e-5f )
    {
        return;
    }

    RgFloat3D texColor = { 1.0f, 1.0f, 1.0f };
    if( textureManager && info.pTextureName )
    {
        texColor = textureManager->GetMaterialRepresentativeColor( info.pTextureName );
    }

    if( texColor.data[ 0 ] + texColor.data[ 1 ] + texColor.data[ 2 ] <= 1e-5f )
    {
        return;
    }

    AddInternal( frameIndex,
                 info.uniqueID,
                 EncodeAsCapsuleLight( info, texColor, length, mult ) );
}

void RTGL1::LightManager::GetDirectionalLightDirection( float outDir[ 3 ] ) const
{
    outDir[ 0 ] = dirLightDir[ 0 ];
    outDir[ 1 ] = dirLightDir[ 1 ];
    outDir[ 2 ] = dirLightDir[ 2 ];
}

namespace
{

bool AreLightsClose( const RTGL1::ShLightEncoded& a, const RTGL1::ShLightEncoded& b )
{
    if( a.lightType != b.lightType )
    {
        return false;
    }

    auto approxEq = []( float x, float y ) {
        return std::abs( x - y ) <= 1e-4f * ( 1.0f + std::max( std::abs( x ), std::abs( y ) ) );
    };

    for( int i = 0; i < 3; i++ )
    {
        if( !approxEq( a.color[ i ], b.color[ i ] ) )
        {
            return false;
        }
    }
    for( int i = 0; i < 4; i++ )
    {
        if( !approxEq( a.data_0[ i ], b.data_0[ i ] ) ||
            !approxEq( a.data_1[ i ], b.data_1[ i ] ) ||
            !approxEq( a.data_2[ i ], b.data_2[ i ] ) )
        {
            return false;
        }
    }
    return true;
}

}

void RTGL1::LightManager::SubmitForFrame( VkCommandBuffer cmd, uint32_t frameIndex )
{
    CmdLabel label( cmd, "Copying lights" );

    if( dirLightCount > 0 && dirLightIntensityMult != 1.0f )
    {
        auto* dst = lightsBuffer->GetMappedAs< ShLightEncoded* >( frameIndex );
        dst[ LIGHT_ARRAY_DIRECTIONAL_LIGHT_OFFSET ].color[ 0 ] *= dirLightIntensityMult;
        dst[ LIGHT_ARRAY_DIRECTIONAL_LIGHT_OFFSET ].color[ 1 ] *= dirLightIntensityMult;
        dst[ LIGHT_ARRAY_DIRECTIONAL_LIGHT_OFFSET ].color[ 2 ] *= dirLightIntensityMult;
    }

    VkDeviceSize lightsSize = sizeof( ShLightEncoded ) *
                              GetLightArrayEnd( regLightCount, dirLightCount );
    VkDeviceSize prevToCurSize =
        sizeof( uint32_t ) * GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev );
    VkDeviceSize curToPrevSize =
        sizeof( uint32_t ) * GetLightArrayEnd( regLightCount, dirLightCount );

    lightsBuffer->CopyFromStaging( cmd, frameIndex, lightsSize );
    prevToCurIndex->CopyFromStaging( cmd, frameIndex, prevToCurSize );
    curToPrevIndex->CopyFromStaging( cmd, frameIndex, curToPrevSize );

    std::array< VkBufferMemoryBarrier, 3 > barriers = {
        VkBufferMemoryBarrier{
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask       = VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = lightsBuffer->GetDeviceLocal(),
            .offset              = 0,
            .size                = lightsSize,
        },
        VkBufferMemoryBarrier{
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask       = VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = prevToCurIndex->GetDeviceLocal(),
            .offset              = 0,
            .size                = prevToCurSize,
        },
        VkBufferMemoryBarrier{
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask       = VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = curToPrevIndex->GetDeviceLocal(),
            .offset              = 0,
            .size                = curToPrevSize,
        },
    };

    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
        0,
        0,
        nullptr,
        static_cast< uint32_t >( barriers.size() ),
        barriers.data(),
        0,
        nullptr );
}

void RTGL1::LightManager::FillChangedLights( ShGlobalUniform* gu, uint32_t frameIndex ) const
{
    gu->changedLightCountCur  = 0;
    gu->changedLightCountPrev = 0;

    if( regLightCount_Prev == 0 && dirLightCount_Prev == 0 )
    {
        return;
    }

    uint32_t prevFrame  = Utils::GetPreviousByModulo( frameIndex, MAX_FRAMES_IN_FLIGHT );
    uint32_t curStart   = dirLightCount > 0 ? LIGHT_ARRAY_DIRECTIONAL_LIGHT_OFFSET : LIGHT_ARRAY_REGULAR_LIGHTS_OFFSET;
    uint32_t curEnd     = GetLightArrayEnd( regLightCount, dirLightCount );
    uint32_t prevStart  = dirLightCount_Prev > 0 ? LIGHT_ARRAY_DIRECTIONAL_LIGHT_OFFSET : LIGHT_ARRAY_REGULAR_LIGHTS_OFFSET;
    uint32_t prevEnd    = GetLightArrayEnd( regLightCount_Prev, dirLightCount_Prev );

    const auto* curLights  = lightsBuffer->GetMappedAs< const ShLightEncoded* >( frameIndex );
    const auto* prevLights = lightsBuffer->GetMappedAs< const ShLightEncoded* >( prevFrame );
    const auto* cur2prev   = curToPrevIndex->GetMappedAs< const uint32_t* >( frameIndex );
    const auto* prev2cur   = prevToCurIndex->GetMappedAs< const uint32_t* >( frameIndex );

    auto pushCur = [ gu ]( uint32_t idx ) {
        if( gu->changedLightCountCur < MAX_CHANGED_LIGHTS_COUNT )
        {
            gu->changedLightIndicesCur[ gu->changedLightCountCur++ ] = idx;
        }
    };
    auto pushPrev = [ gu ]( uint32_t idx ) {
        if( gu->changedLightCountPrev < MAX_CHANGED_LIGHTS_COUNT )
        {
            gu->changedLightIndicesPrev[ gu->changedLightCountPrev++ ] = idx;
        }
    };

    for( int pass = 0; pass < 2; pass++ )
    {
        bool wantSpot = ( pass == 0 );

        for( uint32_t c = curStart; c < curEnd; c++ )
        {
            if( ( curLights[ c ].lightType == LIGHT_TYPE_SPOT ) != wantSpot )
            {
                continue;
            }
            uint32_t p = cur2prev[ c ];
            if( p == UINT32_MAX || p < prevStart || p >= prevEnd )
            {
                pushCur( c );
            }
            else if( !AreLightsClose( curLights[ c ], prevLights[ p ] ) )
            {
                pushCur( c );
            }
        }

        for( uint32_t p = prevStart; p < prevEnd; p++ )
        {
            if( ( prevLights[ p ].lightType == LIGHT_TYPE_SPOT ) != wantSpot )
            {
                continue;
            }
            if( prev2cur[ p ] == UINT32_MAX )
            {
                pushPrev( p );
            }
        }
    }
}

void RTGL1::LightManager::BarrierLightGrid( VkCommandBuffer cmd, uint32_t frameIndex )
{
    VkBufferMemoryBarrier2 barrier = {
        .sType         = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .pNext         = nullptr,
        .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask =
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .dstAccessMask       = VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
        .srcQueueFamilyIndex = 0,
        .dstQueueFamilyIndex = 0,
        .buffer              = initialLightsGrid[ frameIndex ].GetBuffer(),
        .offset              = 0,
        .size                = VK_WHOLE_SIZE,
    };

    VkDependencyInfo dependency = {
        .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers    = &barrier,
    };

    svkCmdPipelineBarrier2KHR( cmd, &dependency );
}

VkDescriptorSetLayout RTGL1::LightManager::GetDescSetLayout() const
{
    return descSetLayout;
}

VkDescriptorSet RTGL1::LightManager::GetDescSet( uint32_t frameIndex ) const
{
    return descSets[ frameIndex ];
}

void RTGL1::LightManager::FillMatchPrev( uint32_t        curFrameIndex,
                                         LightArrayIndex lightIndexInCurFrame,
                                         UniqueLightID   uniqueID )
{
    uint32_t prevFrame = ( curFrameIndex + 1 ) % MAX_FRAMES_IN_FLIGHT;
    const rgl::unordered_map< UniqueLightID, LightArrayIndex >& uniqueToPrevIndex =
        uniqueIDToArrayIndex[ prevFrame ];

    auto* cur2prev = curToPrevIndex->GetMappedAs< uint32_t* >( curFrameIndex );

    auto found = uniqueToPrevIndex.find( uniqueID );
    if( found == uniqueToPrevIndex.end() )
    {
        cur2prev[ lightIndexInCurFrame.GetArrayIndex() ] = UINT32_MAX;
        return;
    }

    LightArrayIndex lightIndexInPrevFrame = found->second;

    auto* prev2cur = prevToCurIndex->GetMappedAs< uint32_t* >( curFrameIndex );
    prev2cur[ lightIndexInPrevFrame.GetArrayIndex() ] = lightIndexInCurFrame.GetArrayIndex();

    cur2prev[ lightIndexInCurFrame.GetArrayIndex() ] = lightIndexInPrevFrame.GetArrayIndex();
}

constexpr uint32_t BINDINGS[] = {
    BINDING_LIGHT_SOURCES,
    BINDING_LIGHT_SOURCES_PREV,
    BINDING_LIGHT_SOURCES_INDEX_PREV_TO_CUR,
    BINDING_LIGHT_SOURCES_INDEX_CUR_TO_PREV,
    BINDING_INITIAL_LIGHTS_GRID,
    BINDING_INITIAL_LIGHTS_GRID_PREV,
};

void RTGL1::LightManager::CreateDescriptors()
{
    {
        std::array< VkDescriptorSetLayoutBinding, std::size( BINDINGS ) > bindings = {};

        for( uint32_t i = 0; i < std::size( BINDINGS ); i++ )
        {
            uint32_t bnd = BINDINGS[ i ];
            assert( i == bnd );

            VkDescriptorSetLayoutBinding& b = bindings[ bnd ];
            b.binding                       = bnd;
            b.descriptorType                = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b.descriptorCount               = 1;
            b.stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT;
        }

        VkDescriptorSetLayoutCreateInfo layoutInfo = {
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = bindings.size(),
            .pBindings    = bindings.data(),
        };

        VkResult r = vkCreateDescriptorSetLayout( device, &layoutInfo, nullptr, &descSetLayout );

        VK_CHECKERROR( r );
        SET_DEBUG_NAME( device,
                        descSetLayout,
                        VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT,
                        "Light buffers Desc set layout" );
    }
    {
        VkDescriptorPoolSize poolSize = {
            .type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = std::size( BINDINGS ) * MAX_FRAMES_IN_FLIGHT,
        };

        VkDescriptorPoolCreateInfo poolInfo = {
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = MAX_FRAMES_IN_FLIGHT,
            .poolSizeCount = 1,
            .pPoolSizes    = &poolSize,
        };

        VkResult r = vkCreateDescriptorPool( device, &poolInfo, nullptr, &descPool );

        VK_CHECKERROR( r );
        SET_DEBUG_NAME(
            device, descPool, VK_OBJECT_TYPE_DESCRIPTOR_POOL, "Light buffers Desc set pool" );
    }
    {
        VkDescriptorSetAllocateInfo allocInfo = {
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = descPool,
            .descriptorSetCount = 1,
            .pSetLayouts        = &descSetLayout,
        };

        for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
        {
            VkResult r = vkAllocateDescriptorSets( device, &allocInfo, &descSets[ i ] );

            VK_CHECKERROR( r );
            SET_DEBUG_NAME(
                device, descSets[ i ], VK_OBJECT_TYPE_DESCRIPTOR_SET, "Light buffers Desc set" );
        }

        for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
        {
            UpdateDescriptors( i );
        }
    }
}

void RTGL1::LightManager::UpdateDescriptors( uint32_t frameIndex )
{
    const VkBuffer buffers[] = {
        lightsBuffer->GetDeviceLocal(),
        lightsBuffer_Prev.GetBuffer(),
        prevToCurIndex->GetDeviceLocal(),
        curToPrevIndex->GetDeviceLocal(),
        initialLightsGrid[ frameIndex ].GetBuffer(),
        initialLightsGrid[ Utils::GetPreviousByModulo( frameIndex, MAX_FRAMES_IN_FLIGHT ) ]
            .GetBuffer(),
    };
    static_assert( std::size( BINDINGS ) == std::size( buffers ) );

    std::array< VkDescriptorBufferInfo, std::size( BINDINGS ) > bufs = {};
    std::array< VkWriteDescriptorSet, std::size( BINDINGS ) >   wrts = {};

    for( uint32_t i = 0; i < std::size( BINDINGS ); i++ )
    {
        uint32_t bnd = BINDINGS[ i ];
        // 'buffers' should be actually a map (binding->buffer), but a plain array works too, if
        // this is true
        assert( i == bnd );

        bufs[ bnd ] = VkDescriptorBufferInfo{
            .buffer = buffers[ bnd ],
            .offset = 0,
            .range  = VK_WHOLE_SIZE,
        };

        wrts[ bnd ] = VkWriteDescriptorSet{
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet          = descSets[ frameIndex ],
            .dstBinding      = bnd,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo     = &bufs[ bnd ],
        };
    }

    vkUpdateDescriptorSets( device, wrts.size(), wrts.data(), 0, nullptr );
}

uint32_t RTGL1::LightManager::GetLightCount() const
{
    return regLightCount;
}

uint32_t RTGL1::LightManager::GetLightCountPrev() const
{
    return regLightCount_Prev;
}


uint32_t RTGL1::LightManager::DoesDirectionalLightExist() const
{
    return dirLightCount > 0 ? 1 : 0;
}

uint32_t RTGL1::LightManager::GetLightIndexForShaders( uint32_t  frameIndex,
                                                       uint64_t* pLightUniqueId ) const
{
    if( pLightUniqueId == nullptr )
    {
        return LIGHT_INDEX_NONE;
    }
    UniqueLightID uniqueId = { *pLightUniqueId };

    const auto f = uniqueIDToArrayIndex[ frameIndex ].find( uniqueId );
    if( f == uniqueIDToArrayIndex[ frameIndex ].end() )
    {
        return LIGHT_INDEX_NONE;
    }

    return f->second.GetArrayIndex();
}

std::optional< uint64_t > RTGL1::LightManager::TryGetVolumetricLight(
    const std::vector< GenericLight >& from, std::span< const float > fromLightstyles )
{
    auto getId = []( const auto& l ) {
        return l.uniqueID;
    };

    auto isVolumetric = []( const auto& l ) {
        return l.extra.exists && l.extra.isVolumetric;
    };

    auto approxVolumetricIntensity = [ &fromLightstyles ]( const auto& l ) {
        if( !l.extra.exists || !l.extra.isVolumetric )
        {
            return 0.0f;
        }

        return l.intensity * CalculateLightStyle( l, fromLightstyles );
    };

    struct Candidate
    {
        uint64_t id;
        float    intensity;
    };
    std::optional< Candidate > best;
    std::optional< Candidate > any;

    for( const auto& l : from )
    {
        float intensity = std::visit( approxVolumetricIntensity, l );

        if( intensity > 0.0f )
        {
            if( !best || intensity > best->intensity )
            {
                best = Candidate{
                    .id        = std::visit( getId, l ),
                    .intensity = intensity,
                };
            }
        }

        if( !any )
        {
            if( std::visit( isVolumetric, l ) )
            {
                any = Candidate{
                    .id        = std::visit( getId, l ),
                    .intensity = intensity,
                };
            }
        }
    }

    if( best )
    {
        assert( best->intensity > 0.0f );
        return best->id;
    }

    // SHIPPING_HACK: don't fallback to sun, if at least
    // one light is marked as isVolumetric, but has 0 intensity
    if( any )
    {
        return any->id;
    }

    return std::nullopt;
}

static_assert( RTGL1::MAX_FRAMES_IN_FLIGHT == 2 );
