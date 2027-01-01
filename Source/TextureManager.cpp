// Copyright (c) 2020-2021 Sultim Tsyrendashiev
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

#include "TextureManager.h"

#include "Const.h"
#include "RgException.h"
#include "TextureExporter.h"
#include "TextureOverrides.h"
#include "Utils.h"

#include "Generated/ShaderCommonC.h"

#include <cmath>
#include <numeric>

using namespace RTGL1;


namespace
{

constexpr MaterialTextures EmptyMaterialTextures = {
    EMPTY_TEXTURE_INDEX,
    EMPTY_TEXTURE_INDEX,
    EMPTY_TEXTURE_INDEX,
    EMPTY_TEXTURE_INDEX,
};
static_assert( TEXTURES_PER_MATERIAL_COUNT == 4 );

constexpr bool PreferExistingMaterials = true;

template< typename T >
constexpr const T* DefaultIfNull( const T* pData, const T* pDefault )
{
    return pData != nullptr ? pData : pDefault;
}

bool ContainsTextures( const MaterialTextures& m )
{
    for( uint32_t t : m.indices )
    {
        if( t != EMPTY_TEXTURE_INDEX )
        {
            return true;
        }
    }
    return false;
}

RgFloat3D ComputeRepresentativeColorFromRGBA8( const uint8_t* pixels,
                                               uint32_t       width,
                                               uint32_t       height,
                                               bool           isSrgb )
{
    if( !pixels || width == 0 || height == 0 )
    {
        return { 1.0f, 1.0f, 1.0f };
    }

    const uint32_t stepX = std::max( 1u, width / 64u );
    const uint32_t stepY = std::max( 1u, height / 64u );

    double sumR = 0.0;
    double sumG = 0.0;
    double sumB = 0.0;
    double sumW = 0.0;

    for( uint32_t y = 0; y < height; y += stepY )
    {
        for( uint32_t x = 0; x < width; x += stepX )
        {
            const uint8_t* px = pixels + ( size_t( y ) * width + x ) * 4;
            const float    a  = px[ 3 ] / 255.0f;
            float          r  = px[ 0 ] / 255.0f;
            float          g  = px[ 1 ] / 255.0f;
            float          b  = px[ 2 ] / 255.0f;
            if( isSrgb )
            {
                r = std::pow( r, 2.2f );
                g = std::pow( g, 2.2f );
                b = std::pow( b, 2.2f );
            }
            r *= a;
            g *= a;
            b *= a;

            const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            sumR += double( r ) * lum;
            sumG += double( g ) * lum;
            sumB += double( b ) * lum;
            sumW += double( lum );
        }
    }

    if( sumW <= 1e-5 )
    {
        return { 0.0f, 0.0f, 0.0f };
    }

    return {
        float( sumR / sumW ),
        float( sumG / sumW ),
        float( sumB / sumW ),
    };
}

RgFloat3D ComputeMaterialRepresentativeColor( std::span< TextureOverrides > ovrd,
                                            const void*                   fallbackPixels,
                                            RgExtent2D                    fallbackSize )
{
    const uint32_t indices[] = {
        TEXTURE_EMISSIVE_INDEX,
        TEXTURE_ALBEDO_ALPHA_INDEX,
    };

    for( uint32_t idx : indices )
    {
        if( ovrd[ idx ].result )
        {
            const auto& res = *ovrd[ idx ].result;
            if( res.pData && ( res.format == VK_FORMAT_R8G8B8A8_SRGB ||
                               res.format == VK_FORMAT_R8G8B8A8_UNORM ) )
            {
                return ComputeRepresentativeColorFromRGBA8(
                    res.pData,
                    res.baseSize.width,
                    res.baseSize.height,
                    res.format == VK_FORMAT_R8G8B8A8_SRGB );
            }
        }
    }

    if( fallbackPixels && fallbackSize.width > 0 && fallbackSize.height > 0 )
    {
        return ComputeRepresentativeColorFromRGBA8(
            static_cast< const uint8_t* >( fallbackPixels ),
            fallbackSize.width,
            fallbackSize.height,
            true );
    }

    return { 1.0f, 1.0f, 1.0f };
}

auto FindEmptySlot( std::vector< Texture >& textures )
{
    return std::ranges::find_if( textures, []( const Texture& t ) {
        return t.image == VK_NULL_HANDLE && t.view == VK_NULL_HANDLE;
    } );
}

}


static std::string NormalizeUpscaledKey( std::string_view raw )
{
    std::string out;
    out.reserve( raw.size() );
    for( char c : raw )
    {
        switch( c )
        {
            case '<':
            case '>':
            case ':':
            case '\"':
            case '|':
            case '?':
            case '*':
                out.push_back( '_' );
                break;
            case '\\':
                out.push_back( '/' );
                break;
            default:
                out.push_back( static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) ) );
                break;
        }
    }
    return out;
}

TextureManager::TextureManager( VkDevice                                _device,
                                std::shared_ptr< MemoryAllocator >      _memAllocator,
                                std::shared_ptr< SamplerManager >       _samplerMgr,
                                std::shared_ptr< CommandBufferManager > _cmdManager,
                                const std::filesystem::path&            _waterNormalTexturePath,
                                const std::filesystem::path&            _dirtMaskTexturePath,
                                RgTextureSwizzling                      _pbrSwizzling,
                                bool                                    _forceNormalMapFilterLinear,
                                bool                                    _isDevMode,
                                const std::filesystem::path&            _upscaledMatFolder )
    : device( _device )
    , pbrSwizzling( _pbrSwizzling )
    , imageLoaderKtx( std::make_shared< ImageLoader >() )
    , imageLoaderRaw( std::make_shared< ImageLoaderDev >() )
    , isdevmode( _isDevMode )
    , memAllocator( std::move( _memAllocator ) )
    , cmdManager( std::move( _cmdManager ) )
    , samplerMgr( std::move( _samplerMgr ) )
    , waterNormalTextureIndex( EMPTY_TEXTURE_INDEX )
    , dirtMaskTextureIndex( EMPTY_TEXTURE_INDEX )
    , currentDynamicSamplerFilter( RG_SAMPLER_FILTER_LINEAR )
    , postfixes
        {
            TEXTURE_ALBEDO_ALPHA_POSTFIX,
            TEXTURE_OCCLUSION_ROUGHNESS_METALLIC_POSTFIX,
            TEXTURE_NORMAL_POSTFIX,
            TEXTURE_EMISSIVE_POSTFIX,
        }
    , forceNormalMapFilterLinear(_forceNormalMapFilterLinear  )
{
    textureDesc = std::make_shared< TextureDescriptors >(
        device, samplerMgr, TEXTURE_COUNT_MAX, BINDING_TEXTURES );
    textureUploader = std::make_shared< TextureUploader >( device, memAllocator );

    textures.resize( TEXTURE_COUNT_MAX );

    BuildUpscaledIndex( _upscaledMatFolder );

    // submit cmd to create empty texture
    {
        VkCommandBuffer cmd = cmdManager->StartGraphicsCmd();
        {
            CreateEmptyTexture( cmd, 0 );

            waterNormalTextureIndex = CreateWaterNormalTexture( cmd, 0, _waterNormalTexturePath );
            dirtMaskTextureIndex    = CreateDirtMaskTexture( cmd, 0, _dirtMaskTexturePath );
        }
        cmdManager->Submit( cmd );
        cmdManager->WaitGraphicsIdle();
    }
}

void TextureManager::CreateEmptyTexture( VkCommandBuffer cmd, uint32_t frameIndex )
{
    assert( textures[ EMPTY_TEXTURE_INDEX ].image == VK_NULL_HANDLE &&
            textures[ EMPTY_TEXTURE_INDEX ].view == VK_NULL_HANDLE );

    constexpr uint32_t   data[] = { Utils::PackColor( 255, 255, 255, 255 ) };
    constexpr RgExtent2D size   = { 1, 1 };

    ImageLoader::ResultInfo info = {
        .levelSizes     = { sizeof( data ) },
        .levelCount     = 1,
        .isPregenerated = false,
        .pData          = reinterpret_cast< const uint8_t* >( data ),
        .dataSize       = sizeof( data ),
        .baseSize       = size,
        .format         = VK_FORMAT_R8G8B8A8_UNORM,
    };

    uint32_t textureIndex =
        PrepareTexture( cmd,
                        frameIndex,
                        info,
                        SamplerManager::Handle( RG_SAMPLER_FILTER_NEAREST,
                                                RG_SAMPLER_ADDRESS_MODE_REPEAT,
                                                RG_SAMPLER_ADDRESS_MODE_REPEAT ),
                        false,
                        "Empty texture",
                        false,
                        std::nullopt,
                        {},
                        FindEmptySlot( textures ) );

    // must have specific index
    assert( textureIndex == EMPTY_TEXTURE_INDEX );

    VkImage     emptyImage = textures[ textureIndex ].image;
    VkImageView emptyView  = textures[ textureIndex ].view;

    assert( emptyImage != VK_NULL_HANDLE && emptyView != VK_NULL_HANDLE );

    // if texture will be reset, it will use empty texture's info
    textureDesc->SetEmptyTextureInfo( emptyView );
}

// Check CreateStaticMaterial for notes
uint32_t TextureManager::CreateWaterNormalTexture( VkCommandBuffer              cmd,
                                                   uint32_t                     frameIndex,
                                                   const std::filesystem::path& filepath )
{
    constexpr uint32_t   defaultData[] = { Utils::PackColor( 127, 127, 255, 255 ) };
    constexpr RgExtent2D defaultSize   = { 1, 1 };

    // try to load image file
    TextureOverrides ovrd( filepath, false, AnyImageLoader() );

    if( !ovrd.result )
    {
        debug::Info( "Couldn't find water normal texture at: {}", filepath.string() );

        ovrd.result = ImageLoader::ResultInfo{
            .levelOffsets   = { 0 },
            .levelSizes     = { sizeof( defaultData ) },
            .levelCount     = 1,
            .isPregenerated = false,
            .pData          = reinterpret_cast< const uint8_t* >( defaultData ),
            .dataSize       = sizeof( defaultData ),
            .baseSize       = defaultSize,
            .format         = VK_FORMAT_R8G8B8A8_UNORM,
        };
        ovrd.path = filepath;
        Utils::SafeCstrCopy( ovrd.debugname, "WaterNormal" );
    }

    return PrepareTexture( cmd,
                           frameIndex,
                           ovrd.result,
                           SamplerManager::Handle( RG_SAMPLER_FILTER_LINEAR,
                                                   RG_SAMPLER_ADDRESS_MODE_REPEAT,
                                                   RG_SAMPLER_ADDRESS_MODE_REPEAT ),
                           true,
                           "Water normal",
                           false,
                           std::nullopt,
                           std::move( ovrd.path ),
                           FindEmptySlot( textures ) );
}

uint32_t TextureManager::CreateDirtMaskTexture( VkCommandBuffer              cmd,
                                                uint32_t                     frameIndex,
                                                const std::filesystem::path& filepath )
{
    constexpr uint32_t   defaultData[] = { Utils::PackColor( 0, 0, 0, 0 ) };
    constexpr RgExtent2D defaultSize   = { 1, 1 };

    // try to load image file
    TextureOverrides ovrd( filepath, true, AnyImageLoader() );

    if( !ovrd.result )
    {
        debug::Info( "Couldn't find dirt mask texture at: {}", filepath.string() );

        ovrd.result = ImageLoader::ResultInfo{
            .levelOffsets   = { 0 },
            .levelSizes     = { sizeof( defaultData ) },
            .levelCount     = 1,
            .isPregenerated = false,
            .pData          = reinterpret_cast< const uint8_t* >( defaultData ),
            .dataSize       = sizeof( defaultData ),
            .baseSize       = defaultSize,
            .format         = VK_FORMAT_R8G8B8A8_SRGB,
        };
        ovrd.path = filepath;
        Utils::SafeCstrCopy( ovrd.debugname, "DirtMask" );
    }

    return PrepareTexture( cmd,
                           frameIndex,
                           ovrd.result,
                           SamplerManager::Handle( RG_SAMPLER_FILTER_LINEAR,
                                                   RG_SAMPLER_ADDRESS_MODE_REPEAT,
                                                   RG_SAMPLER_ADDRESS_MODE_REPEAT ),
                           true,
                           "Dirt mask",
                           false,
                           std::nullopt,
                           std::move( ovrd.path ),
                           FindEmptySlot( textures ) );
}

TextureManager::~TextureManager()
{
    for( auto& texture : textures )
    {
        assert( ( texture.image == VK_NULL_HANDLE && texture.view == VK_NULL_HANDLE ) ||
                ( texture.image != VK_NULL_HANDLE && texture.view != VK_NULL_HANDLE ) );

        if( texture.image != VK_NULL_HANDLE )
        {
            DestroyTexture( texture );
        }
    }

    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        for( auto& texture : texturesToDestroy[ i ] )
        {
            DestroyTexture( texture );
        }
    }
}

void TextureManager::PrepareForFrame( uint32_t frameIndex )
{
    // destroy delayed textures
    for( auto& t : texturesToDestroy[ frameIndex ] )
    {
        DestroyTexture( t );
    }
    texturesToDestroy[ frameIndex ].clear();

    // clear staging buffer that are not in use
    textureUploader->ClearStaging( frameIndex );
}

void TextureManager::TryHotReload( VkCommandBuffer cmd, uint32_t frameIndex )
{
    uint32_t count = 0;

    for( const auto& newFilePath : texturesToReload )
    {
        const auto newFilePathNoExt = std::filesystem::path( newFilePath ).replace_extension( "" );

        for( auto slot = textures.begin(); slot < textures.end(); ++slot )
        {
            if( slot->image == VK_NULL_HANDLE || slot->view == VK_NULL_HANDLE )
            {
                continue;
            }

            constexpr bool isUpdateable = false;

            bool sameWithoutExt =
                std::filesystem::path( slot->filepath ).replace_extension( "" ) == newFilePathNoExt;

            if( sameWithoutExt )
            {
                TextureOverrides ovrd(
                    newFilePath, Utils::IsSRGB( slot->format ), AnyImageLoader() );

                if( ovrd.result )
                {
                    const auto prevSampler   = slot->samplerHandle;
                    const auto prevSwizzling = slot->swizzling;

                    AddToBeDestroyed( frameIndex, *slot );

                    auto tindex = PrepareTexture( cmd,
                                                  frameIndex,
                                                  ovrd.result,
                                                  prevSampler,
                                                  true,
                                                  ovrd.debugname,
                                                  isUpdateable,
                                                  prevSwizzling,
                                                  std::move( ovrd.path ),
                                                  slot );

                    // must match, so materials' indices are still correct
                    assert( tindex == std::distance( textures.begin(), slot ) );

                    count++;
                    break;
                }
            }
        }
    }

    if( !texturesToReload.empty() )
    {
        debug::Info( "Hot-reloaded textures: {} out of {}", count, texturesToReload.size() );
    }

    texturesToReload.clear();
}

void TextureManager::SubmitDescriptors( uint32_t                         frameIndex,
                                        const RgDrawFrameTexturesParams& texturesParams,
                                        bool                             forceUpdateAllDescriptors )
{
    // check if dynamic sampler filter was changed
    RgSamplerFilter newDynamicSamplerFilter = texturesParams.dynamicSamplerFilter;

    if( currentDynamicSamplerFilter != newDynamicSamplerFilter )
    {
        currentDynamicSamplerFilter = newDynamicSamplerFilter;
        forceUpdateAllDescriptors   = true;
    }


    if( forceUpdateAllDescriptors )
    {
        textureDesc->ResetAllCache( frameIndex );
    }

    // update desc set with current values
    for( uint32_t i = 0; i < textures.size(); i++ )
    {
        textures[ i ].samplerHandle.SetIfHasDynamicSamplerFilter( newDynamicSamplerFilter );


        if( textures[ i ].image != VK_NULL_HANDLE )
        {
            textureDesc->UpdateTextureDesc(
                frameIndex, i, textures[ i ].view, textures[ i ].samplerHandle );
        }
        else
        {
            // reset descriptor to empty texture
            textureDesc->ResetTextureDesc( frameIndex, i );
        }
    }

    textureDesc->FlushDescWrites();
}

void TextureManager::BuildUpscaledIndex( const std::filesystem::path& folder )
{
    upscaledFiles.clear();
    upscaledMatFolder = folder;

    if( folder.empty() )
    {
        return;
    }

    std::filesystem::path base = folder;
    while( !base.empty() && !base.has_filename() )
    {
        base = base.parent_path();
    }
    upscaledMatFolder = base;

    std::error_code ec;
    if( !std::filesystem::is_directory( base, ec ) )
    {
        return;
    }

    for( const auto& entry : std::filesystem::recursive_directory_iterator( base, ec ) )
    {
        if( ec || !entry.is_regular_file( ec ) )
        {
            continue;
        }

        std::string ext = NormalizeUpscaledKey( entry.path().extension().string() );
        if( ext != ".ktx2" )
        {
            continue;
        }

        std::string rel = entry.path().lexically_relative( base ).generic_string();
        if( rel.empty() )
        {
            continue;
        }

        upscaledFiles.emplace( NormalizeUpscaledKey( rel ), entry.path() );
    }

    debug::Info( "Indexed {} upscaled texture overrides from {}",
                 upscaledFiles.size(),
                 base.string() );
}

std::filesystem::path TextureManager::FindUpscaledTexturePath( std::string_view name,
                                                               std::string_view postfix ) const
{
    if( upscaledFiles.empty() )
    {
        return {};
    }

    std::string rel;
    rel.reserve( name.size() + postfix.size() + 5 );
    rel.append( name );
    rel.append( postfix );
    rel.append( ".ktx2" );

    auto it = upscaledFiles.find( NormalizeUpscaledKey( rel ) );
    if( it != upscaledFiles.end() )
    {
        return it->second;
    }

    return {};
}

bool TextureManager::TryCreateMaterial( VkCommandBuffer              cmd,
                                        uint32_t                     frameIndex,
                                        const RgOriginalTextureInfo& info,
                                        const std::filesystem::path& ovrdFolder )
{
    if( Utils::IsCstrEmpty( info.pTextureName ) )
    {
        debug::Warning( "RgOriginalTextureInfo::pTextureName must not be null or an empty string" );
        return false;
    }

    if( info.pPixels == nullptr )
    {
        debug::Warning( "RgOriginalTextureInfo::pPixels must not be null" );
        return false;
    }

    if( PreferExistingMaterials )
    {
        if( materials.contains( info.pTextureName ) )
        {
            debug::Verbose( "Material with the same name already exists, ignoring new data: {}",
                            info.pTextureName );
            return false;
        }
    }


    // clang-format off
    std::filesystem::path upscaledPaths[] = {
        isdevmode ? std::filesystem::path{} : FindUpscaledTexturePath( info.pTextureName, postfixes[ 0 ] ),
        isdevmode ? std::filesystem::path{} : FindUpscaledTexturePath( info.pTextureName, postfixes[ 1 ] ),
        isdevmode ? std::filesystem::path{} : FindUpscaledTexturePath( info.pTextureName, postfixes[ 2 ] ),
        isdevmode ? std::filesystem::path{} : FindUpscaledTexturePath( info.pTextureName, postfixes[ 3 ] ),
    };
    static_assert( std::size( upscaledPaths ) == TEXTURES_PER_MATERIAL_COUNT );

    TextureOverrides ovrd[] = {
        TextureOverrides( ovrdFolder, info.pTextureName, postfixes[ 0 ], info.pPixels, info.size, VK_FORMAT_R8G8B8A8_SRGB, OnlyKTX2LoaderIfNonDevMode(), upscaledPaths[ 0 ] ),
        TextureOverrides( ovrdFolder, info.pTextureName, postfixes[ 1 ], nullptr, {}, VK_FORMAT_R8G8B8A8_UNORM, OnlyKTX2LoaderIfNonDevMode(), upscaledPaths[ 1 ] ),
        TextureOverrides( ovrdFolder, info.pTextureName, postfixes[ 2 ], nullptr, {}, VK_FORMAT_R8G8B8A8_UNORM, OnlyKTX2LoaderIfNonDevMode(), upscaledPaths[ 2 ] ),
        TextureOverrides( ovrdFolder, info.pTextureName, postfixes[ 3 ], nullptr, {}, VK_FORMAT_R8G8B8A8_SRGB, OnlyKTX2LoaderIfNonDevMode(), upscaledPaths[ 3 ] ),
    };
    static_assert( std::size( ovrd ) == TEXTURES_PER_MATERIAL_COUNT );
    // clang-format on


    SamplerManager::Handle samplers[] = {
        SamplerManager::Handle( info.filter, info.addressModeU, info.addressModeV ),
        SamplerManager::Handle( info.filter, info.addressModeU, info.addressModeV ),
        SamplerManager::Handle( forceNormalMapFilterLinear ? RG_SAMPLER_FILTER_LINEAR : info.filter,
                                info.addressModeU,
                                info.addressModeV ),
        SamplerManager::Handle( info.filter, info.addressModeU, info.addressModeV ),
    };
    static_assert( std::size( samplers ) == TEXTURES_PER_MATERIAL_COUNT );
    static_assert( TEXTURE_NORMAL_INDEX == 2 );


    std::optional< RgTextureSwizzling > swizzlings[] = {
        std::nullopt,
        std::optional( pbrSwizzling ),
        std::nullopt,
        std::nullopt,
    };
    static_assert( std::size( swizzlings ) == TEXTURES_PER_MATERIAL_COUNT );
    static_assert( TEXTURE_OCCLUSION_ROUGHNESS_METALLIC_INDEX == 1 );


    MakeMaterial( cmd, frameIndex, info.pTextureName, ovrd, samplers, swizzlings, info.pPixels, info.size );
    return true;
}

void TextureManager::MakeMaterial( VkCommandBuffer                                  cmd,
                                   uint32_t                                         frameIndex,
                                   std::string_view                                 materialName,
                                   std::span< TextureOverrides >                    ovrd,
                                   std::span< SamplerManager::Handle >              samplers,
                                   std::span< std::optional< RgTextureSwizzling > > swizzlings,
                                   const void*                                      fallbackPixels,
                                   RgExtent2D                                       fallbackSize )
{
    assert( ovrd.size() == TEXTURES_PER_MATERIAL_COUNT );
    assert( samplers.size() == TEXTURES_PER_MATERIAL_COUNT );
    assert( swizzlings.size() == TEXTURES_PER_MATERIAL_COUNT );

    constexpr bool isUpdateable = false;

    MaterialTextures mtextures = {};
    for( uint32_t i = 0; i < TEXTURES_PER_MATERIAL_COUNT; i++ )
    {
        mtextures.indices[ i ] = PrepareTexture( cmd,
                                                 frameIndex,
                                                 ovrd[ i ].result,
                                                 samplers[ i ],
                                                 true,
                                                 ovrd[ i ].debugname,
                                                 isUpdateable,
                                                 swizzlings[ i ],
                                                 std::move( ovrd[ i ].path ),
                                                 FindEmptySlot( textures ) );
    }

    RgFloat3D repColor = ComputeMaterialRepresentativeColor( ovrd, fallbackPixels, fallbackSize );

    InsertMaterial( frameIndex,
                    materialName,
                    Material{
                        .textures            = mtextures,
                        .representativeColor = repColor,
                        .isUpdateable        = isUpdateable,
                    } );
}

bool TextureManager::TryCreateImportedMaterial( VkCommandBuffer                     cmd,
                                                uint32_t                            frameIndex,
                                                const std::string&                  materialName,
                                                std::span< std::filesystem::path >  fullPaths,
                                                std::span< SamplerManager::Handle > samplers,
                                                RgTextureSwizzling customPbrSwizzling )
{
    assert( fullPaths.size() == TEXTURES_PER_MATERIAL_COUNT );
    assert( samplers.size() == TEXTURES_PER_MATERIAL_COUNT );

    if( materialName.empty() )
    {
        assert( 0 );
        return false;
    }

    if( PreferExistingMaterials )
    {
        if( materials.contains( materialName ) )
        {
            debug::Verbose( "Material with the same name already exists, ignoring new data: {}",
                            materialName );
            return false;
        }
    }


    // all paths are empty
    if( std::ranges::all_of( fullPaths, []( auto&& p ) { return p.empty(); } ) )
    {
        return false;
    }

    if( std::ranges::none_of( fullPaths,
                              []( auto&& p ) { return std::filesystem::is_regular_file( p ); } ) )
    {
        debug::Warning( "Fail to create imported material: none of the paths lead to a file:"
                        "\n  A: {}\n  B: {}\n  C: {}\n  D: {}",
                        fullPaths[ 0 ].string(),
                        fullPaths[ 1 ].string(),
                        fullPaths[ 2 ].string(),
                        fullPaths[ 3 ].string() );
        return false;
    }

    // clang-format off
    TextureOverrides ovrd[] = {
        TextureOverrides( fullPaths[ 0 ], true, AnyImageLoader() ),
        TextureOverrides( fullPaths[ 1 ], false, AnyImageLoader() ),
        TextureOverrides( fullPaths[ 2 ], false, AnyImageLoader() ),
        TextureOverrides( fullPaths[ 3 ], true, AnyImageLoader() ),
    };
    static_assert( std::size( ovrd ) == TEXTURES_PER_MATERIAL_COUNT );
    // clang-format on


    std::optional< RgTextureSwizzling > swizzlings[] = {
        std::nullopt,
        std::optional( customPbrSwizzling ),
        std::nullopt,
        std::nullopt,
    };
    static_assert( std::size( swizzlings ) == TEXTURES_PER_MATERIAL_COUNT );
    static_assert( TEXTURE_OCCLUSION_ROUGHNESS_METALLIC_INDEX == 1 );

    // to free later / to prevent export from ExportOriginalMaterialTextures
    importedMaterials.insert( materialName );

    MakeMaterial( cmd, frameIndex, materialName, ovrd, samplers, swizzlings );
    return true;
}

void TextureManager::FreeAllImportedMaterials( uint32_t frameIndex )
{
    for( const auto& materialName : importedMaterials )
    {
        TryDestroyMaterial( frameIndex, materialName.c_str() );
    }
    importedMaterials.clear();
}

uint32_t TextureManager::PrepareTexture( VkCommandBuffer                                 cmd,
                                         uint32_t                                        frameIndex,
                                         const std::optional< ImageLoader::ResultInfo >& info,
                                         SamplerManager::Handle              samplerHandle,
                                         bool                                useMipmaps,
                                         const char*                         debugName,
                                         bool                                isUpdateable,
                                         std::optional< RgTextureSwizzling > swizzling,
                                         std::filesystem::path&&             filepath,
                                         std::vector< Texture >::iterator    targetSlot )
{
    if( !info )
    {
        return EMPTY_TEXTURE_INDEX;
    }


    // TODO: check if texture exists by filepath, then return ready-to-use index


    if( targetSlot == textures.end() )
    {
        // no empty slots
        debug::Warning( "Reached texture limit: {}, while uploading {}",
                        textures.size(),
                        Utils::SafeCstr( debugName ) );
        return EMPTY_TEXTURE_INDEX;
    }

    if( info->baseSize.width == 0 || info->baseSize.height == 0 )
    {
        debug::Warning( "Incorrect size ({},{}) of one of images in a texture {}",
                        info->baseSize.width,
                        info->baseSize.height,
                        Utils::SafeCstr( debugName ) );
        return EMPTY_TEXTURE_INDEX;
    }

    assert( info->dataSize > 0 );
    assert( info->levelCount > 0 && info->levelSizes[ 0 ] > 0 );

    auto uploadInfo = TextureUploader::UploadInfo{
        .cmd                    = cmd,
        .frameIndex             = frameIndex,
        .pData                  = info->pData,
        .dataSize               = info->dataSize,
        .cubemap                = {},
        .baseSize               = info->baseSize,
        .format                 = info->format,
        .useMipmaps             = useMipmaps,
        .pregeneratedLevelCount = info->isPregenerated ? info->levelCount : 0,
        .pLevelDataOffsets      = info->levelOffsets,
        .pLevelDataSizes        = info->levelSizes,
        .isUpdateable           = isUpdateable,
        .pDebugName             = debugName,
        .isCubemap              = false,
        .swizzling              = swizzling,
    };

    auto [ wasUploaded, image, view ] = textureUploader->UploadImage( uploadInfo );

    if( !wasUploaded )
    {
        debug::Warning(
            "UploadImage fail on {}. Path: {}", Utils::SafeCstr( debugName ), filepath.string() );

        return EMPTY_TEXTURE_INDEX;
    }

    // insert
    *targetSlot = Texture{
        .image         = image,
        .view          = view,
        .size          = uploadInfo.baseSize,
        .format        = uploadInfo.format,
        .samplerHandle = samplerHandle,
        .swizzling     = uploadInfo.swizzling,
        .filepath      = std::move( filepath ),
    };
    return uint32_t( std::distance( textures.begin(), targetSlot ) );
}

void TextureManager::InsertMaterial( uint32_t         frameIndex,
                                     std::string_view materialName,
                                     const Material&  material )
{
    auto [ iter, insertednew ] = materials.insert( { std::string( materialName ), material } );

    if( !insertednew )
    {
        if( PreferExistingMaterials )
        {
            assert( 0 );
        }
        else
        {
            debug::Warning( "Material with the same name already exists, applying new data: {}",
                            iter->first );

            Material& existing = iter->second;

            // TODO: buggy
            // destroy old, overwrite with new
            DestroyMaterialTextures( frameIndex, existing );
            existing = material;
        }
    }
}

void TextureManager::DestroyMaterialTextures( uint32_t frameIndex, const Material& material )
{
    for( auto t : material.textures.indices )
    {
        if( t != EMPTY_TEXTURE_INDEX )
        {
            AddToBeDestroyed( frameIndex, textures[ t ] );
        }
    }
}

bool TextureManager::TryDestroyMaterial( uint32_t frameIndex, const char* materialName )
{
    if( Utils::IsCstrEmpty( materialName ) )
    {
        return false;
    }

    auto it = materials.find( materialName );
    if( it == materials.end() )
    {
        return false;
    }

    DestroyMaterialTextures( frameIndex, it->second );
    materials.erase( it );

    return true;
}

void TextureManager::DestroyTexture( const Texture& texture )
{
    assert( texture.image != VK_NULL_HANDLE && texture.view != VK_NULL_HANDLE );

    textureUploader->DestroyImage( texture.image, texture.view );
}

void TextureManager::AddToBeDestroyed( uint32_t frameIndex, Texture& texture )
{
    assert( texture.image != VK_NULL_HANDLE && texture.view != VK_NULL_HANDLE );

    texturesToDestroy[ frameIndex ].push_back( std::move( texture ) );

    // nullify the slot
    texture = {};
}

const TextureManager::Material* TextureManager::FindMaterial( const char* materialName ) const
{
    if( Utils::IsCstrEmpty( materialName ) )
    {
        return nullptr;
    }

    auto it = materials.find( materialName );
    if( it != materials.end() )
    {
        return &it->second;
    }

    std::string nameStr( materialName );
    std::ranges::replace( nameStr, '\\', '/' );

    it = materials.find( nameStr );
    if( it != materials.end() )
    {
        return &it->second;
    }

    if( nameStr.starts_with( "#maps/" ) )
    {
        it = materials.find( nameStr.substr( 6 ) );
        if( it != materials.end() )
        {
            return &it->second;
        }
    }
    else
    {
        it = materials.find( "#maps/" + nameStr );
        if( it != materials.end() )
        {
            return &it->second;
        }
    }

    auto colonPos = nameStr.rfind( ':' );
    if( colonPos != std::string::npos )
    {
        std::string sub = nameStr.substr( colonPos + 1 );
        it = materials.find( sub );
        if( it != materials.end() )
        {
            return &it->second;
        }
        it = materials.find( "#maps/" + sub );
        if( it != materials.end() )
        {
            return &it->second;
        }
    }

    auto isCaseInsensitiveEqual = []( std::string_view a, std::string_view b ) {
        return std::ranges::equal( a, b, []( char c1, char c2 ) {
            return std::tolower( static_cast< unsigned char >( c1 ) ) ==
                   std::tolower( static_cast< unsigned char >( c2 ) );
        } );
    };

    for( const auto& [ matName, mat ] : materials )
    {
        if( isCaseInsensitiveEqual( matName, materialName ) ||
            isCaseInsensitiveEqual( matName, nameStr ) )
        {
            return &mat;
        }
    }

    return nullptr;
}

MaterialTextures TextureManager::GetMaterialTextures( const char* materialName ) const
{
    if( const Material* mat = FindMaterial( materialName ) )
    {
        return mat->textures;
    }
    return EmptyMaterialTextures;
}

RgFloat3D TextureManager::GetMaterialRepresentativeColor( const char* materialName ) const
{
    if( const Material* mat = FindMaterial( materialName ) )
    {
        return mat->representativeColor;
    }
    return { 1.0f, 1.0f, 1.0f };
}

VkDescriptorSet TextureManager::GetDescSet( uint32_t frameIndex ) const
{
    return textureDesc->GetDescSet( frameIndex );
}

VkDescriptorSetLayout TextureManager::GetDescSetLayout() const
{
    return textureDesc->GetDescSetLayout();
}

void TextureManager::OnFileChanged( FileType type, const std::filesystem::path& filepath )
{
    if( type == FileType::PNG || type == FileType::TGA || type == FileType::KTX2 ||
        type == FileType::JPG )
    {
        texturesToReload.push_back( filepath );
    }
}

uint32_t TextureManager::GetWaterNormalTextureIndex() const
{
    return waterNormalTextureIndex;
}

uint32_t TextureManager::GetDirtMaskTextureIndex() const
{
    return dirtMaskTextureIndex;
}

#define IF_LAYER_EXISTS( member, field, default )                        \
    ( ( primitive.pEditorInfo && primitive.pEditorInfo->member##Exists ) \
          ? primitive.pEditorInfo->member.field                          \
          : ( default ) )

std::array< MaterialTextures, 4 > TextureManager::GetTexturesForLayers(
    const RgMeshPrimitiveInfo& primitive ) const
{
    return {
        GetMaterialTextures( primitive.pTextureName ),
        GetMaterialTextures( IF_LAYER_EXISTS( layer1, pTextureName, nullptr ) ),
        GetMaterialTextures( IF_LAYER_EXISTS( layer2, pTextureName, nullptr ) ),
        GetMaterialTextures( IF_LAYER_EXISTS( layer3, pTextureName, nullptr ) ),
    };
}

std::array< RgColor4DPacked32, 4 > TextureManager::GetColorForLayers(
    const RgMeshPrimitiveInfo& primitive ) const
{
    return {
        primitive.color,
        IF_LAYER_EXISTS( layer1, color, 0xFFFFFFFF ),
        IF_LAYER_EXISTS( layer2, color, 0xFFFFFFFF ),
        IF_LAYER_EXISTS( layer3, color, 0xFFFFFFFF ),
    };
}

auto TextureManager::ExportMaterialTextures( const char*                  materialName,
                                             const std::filesystem::path& folder,
                                             bool                         overwriteExisting ) const
    -> std::array< ExportResult, TEXTURES_PER_MATERIAL_COUNT >
{
    std::array< ExportResult, TEXTURES_PER_MATERIAL_COUNT > arr;

    if( folder.empty() )
    {
        assert( 0 );
        return {};
    }

    MaterialTextures txds = GetMaterialTextures( materialName );

    for( size_t i = 0; i < std::size( txds.indices ); i++ )
    {
        if( txds.indices[ i ] == EMPTY_TEXTURE_INDEX )
        {
            continue;
        }

        const Texture& info = textures[ txds.indices[ i ] ];

        if( info.image == VK_NULL_HANDLE || info.size.width == 0 || info.size.height == 0 ||
            info.format == VK_FORMAT_UNDEFINED )
        {
            continue;
        }

        auto relativeFilePath =
            TextureOverrides::GetTexturePath( "", materialName, postfixes[ i ], ".tga" );

        bool asSrgb = ( i == TEXTURE_ALBEDO_ALPHA_INDEX ) || ( i == TEXTURE_EMISSIVE_INDEX );
        assert( asSrgb == Utils::IsSRGB( info.format ) );

        bool exported = TextureExporter().ExportAsTGA( *memAllocator,
                                                       *cmdManager,
                                                       info.image,
                                                       info.size,
                                                       info.format,
                                                       folder / relativeFilePath,
                                                       asSrgb,
                                                       overwriteExisting );
        if( exported )
        {
            arr[ i ].relativePath = relativeFilePath.string();

            std::tie( arr[ i ].addressModeU, arr[ i ].addressModeV ) =
                SamplerManager::AccessAddressModes( info.samplerHandle );
        }
    }

    return arr;
}

void TextureManager::ExportOriginalMaterialTextures( const std::filesystem::path& folder ) const
{
    constexpr bool overwriteExisting = false;

    for( const auto& [ materialName, mat ] : materials )
    {
        if( materialName.empty() )
        {
            continue;
        }

        if( importedMaterials.contains( materialName ) )
        {
            continue;
        }

        const MaterialTextures& txds = mat.textures;

        for( size_t i = 0; i < std::size( txds.indices ); i++ )
        {
            if( txds.indices[ i ] == EMPTY_TEXTURE_INDEX )
            {
                continue;
            }

            const Texture& info = textures[ txds.indices[ i ] ];

            if( info.image == VK_NULL_HANDLE || info.size.width == 0 || info.size.height == 0 ||
                info.format == VK_FORMAT_UNDEFINED )
            {
                continue;
            }

            auto relativeFilePath =
                TextureOverrides::GetTexturePath( "", materialName, postfixes[ i ], ".tga" );

            bool asSrgb = ( i == TEXTURE_ALBEDO_ALPHA_INDEX ) || ( i == TEXTURE_EMISSIVE_INDEX );
            assert( asSrgb == Utils::IsSRGB( info.format ) );

            TextureExporter().ExportAsTGA( *memAllocator,
                                           *cmdManager,
                                           info.image,
                                           info.size,
                                           info.format,
                                           folder / relativeFilePath,
                                           asSrgb,
                                           overwriteExisting );
        }
    }
}

std::vector< TextureManager::Debug_MaterialInfo > TextureManager::Debug_GetMaterials() const
{
    std::vector< Debug_MaterialInfo > r;
    for( const auto& [ materialName, mat ] : materials )
    {
        r.push_back( Debug_MaterialInfo{
            .textures     = mat.textures,
            .materialName = materialName,
            .isOriginal   = importedMaterials.contains( materialName ),
        } );
    }
    return r;
}
