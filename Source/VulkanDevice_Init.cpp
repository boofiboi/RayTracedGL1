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

#include "VulkanDevice.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "HaltonSequence.h"
#include "JsonParser.h"
#include "RenderResolutionHelper.h"
#include "RgException.h"

#include "Generated/ShaderCommonC.h"

namespace
{

VkSurfaceKHR GetSurfaceFromUser( VkInstance instance, const RgInstanceCreateInfo& info )
{
    using namespace RTGL1;

    VkSurfaceKHR surface;
    VkResult     r;


#ifdef RG_USE_SURFACE_WIN32
    if( info.pWin32SurfaceInfo != nullptr )
    {
        VkWin32SurfaceCreateInfoKHR win32Info = {
            .sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
            .hinstance = info.pWin32SurfaceInfo->hinstance,
            .hwnd      = info.pWin32SurfaceInfo->hwnd,
        };

        r = vkCreateWin32SurfaceKHR( instance, &win32Info, nullptr, &surface );
        VK_CHECKERROR( r );

        return surface;
    }
#else
    if( info.pWin32SurfaceInfo != nullptr )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "pWin32SurfaceInfo is specified, but the library wasn't built with "
                           "RG_USE_SURFACE_WIN32 option" );
    }
#endif // RG_USE_SURFACE_WIN32


#ifdef RG_USE_SURFACE_METAL
    if( info.pMetalSurfaceCreateInfo != nullptr )
    {
        VkMetalSurfaceCreateInfoEXT metalInfo = {};
        metalInfo.sType                       = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
        metalInfo.pLayer                      = info.pMetalSurfaceCreateInfo->pLayer;

        r = vkCreateMetalSurfaceEXT( instance, &metalInfo, nullptr, &surface );
        VK_CHECKERROR( r );

        return surface;
    }
#else
    if( info.pMetalSurfaceCreateInfo != nullptr )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "pMetalSurfaceCreateInfo is specified, but the library wasn't built "
                           "with RG_USE_SURFACE_METAL option" );
    }
#endif // RG_USE_SURFACE_METAL


#ifdef RG_USE_SURFACE_WAYLAND
    if( info.pWaylandSurfaceCreateInfo != nullptr )
    {
        VkWaylandSurfaceCreateInfoKHR wlInfo = {};
        wlInfo.sType                         = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        wlInfo.display                       = info.pWaylandSurfaceCreateInfo->display;
        wlInfo.surface                       = info.pWaylandSurfaceCreateInfo->surface;

        r = vkCreateWaylandSurfaceKHR( instance, &wlInfo, nullptr, &surface );
        VK_CHECKERROR( r );

        return surface;
    }
#else
    if( info.pWaylandSurfaceCreateInfo != nullptr )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "pWaylandSurfaceCreateInfo is specified, but the library wasn't built "
                           "with RG_USE_SURFACE_WAYLAND option" );
    }
#endif // RG_USE_SURFACE_WAYLAND


#ifdef RG_USE_SURFACE_XCB
    if( info.pXcbSurfaceCreateInfo != nullptr )
    {
        VkXcbSurfaceCreateInfoKHR xcbInfo = {};
        xcbInfo.sType                     = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
        xcbInfo.connection                = info.pXcbSurfaceCreateInfo->connection;
        xcbInfo.window                    = info.pXcbSurfaceCreateInfo->window;

        r = vkCreateXcbSurfaceKHR( instance, &xcbInfo, nullptr, &surface );
        VK_CHECKERROR( r );

        return surface;
    }
#else
    if( info.pXcbSurfaceCreateInfo != nullptr )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "pXcbSurfaceCreateInfo is specified, but the library wasn't built with "
                           "RG_USE_SURFACE_XCB option" );
    }
#endif // RG_USE_SURFACE_XCB


#ifdef RG_USE_SURFACE_XLIB
    if( info.pXlibSurfaceCreateInfo != nullptr )
    {
        VkXlibSurfaceCreateInfoKHR xlibInfo = {};
        xlibInfo.sType                      = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        xlibInfo.dpy                        = info.pXlibSurfaceCreateInfo->dpy;
        xlibInfo.window                     = info.pXlibSurfaceCreateInfo->window;

        r = vkCreateXlibSurfaceKHR( instance, &xlibInfo, nullptr, &surface );
        VK_CHECKERROR( r );

        return surface;
    }
#else
    if( info.pXlibSurfaceCreateInfo != nullptr )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "pXlibSurfaceCreateInfo is specified, but the library wasn't built with "
                           "RG_USE_SURFACE_XLIB option" );
    }
#endif // RG_USE_SURFACE_XLIB


    throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT, "Surface info wasn't specified" );
}

RTGL1::LibraryConfig ReadConfig( const char* pPath )
{
    using namespace RTGL1;

    if( Utils::IsCstrEmpty( pPath ) )
    {
        pPath = "RayTracedGL1.json";
    }

    if( auto c = json_parser::ReadFileAs< LibraryConfig >( std::filesystem::path( pPath ) ) )
    {
        return *c;
    }

    return {};
}

} // anonymous namespace

RTGL1::VulkanDevice::VulkanDevice( const RgInstanceCreateInfo* info )
    : instance( VK_NULL_HANDLE )
    , device( VK_NULL_HANDLE )
    , surface( VK_NULL_HANDLE )
    , frameId( 1 )
    , frameGenerationActive( false )
    , forceUpscalerReset( false )
    , waitForOutOfFrameFence( false )
    , ovrdFolder( Utils::SafeCstr( info->pOverrideFolderPath ) )
    , upscaledMatFolder( Utils::SafeCstr( info->pUpscaledTexturesFolderPath ) )
    , libconfig( ReadConfig( info->pConfigPath ) )
    , debugMessenger( VK_NULL_HANDLE )
    , userPrint{ std::make_unique< UserPrint >( info->pfnPrint, info->pUserPrintData ) }
    , rayCullBackFacingTriangles( info->rayCullBackFacingTriangles )
    , allowGeometryWithSkyFlag( info->allowGeometryWithSkyFlag )
    , previousFrameTime( -1.0 / 60.0 )
    , currentFrameTime( 0 )
    , postEffectTimeOffset( 0 )
    , vsync( true )
{
    ValidateCreateInfo( info );

    dlssgFrameGen = std::make_shared< DLSSGFrameGeneration >();
    dlssgFrameGen->InitPreInstance( info->pAppGUID );

    CreateInstance( *info );

    physDevice = std::make_shared< PhysicalDevice >( instance );

    if( physDevice->GetVendorID() != 0x10DE )
    {
        dlssgFrameGen->Shutdown();
    }

    if( dlssgFrameGen->IsLoaded() )
    {
        queues = std::make_shared< Queues >(
            physDevice->Get(), VK_NULL_HANDLE, true, dlssgFrameGen->GetExtraQueueRequests() );
        CreateDevice();
        CreateSyncPrimitives();
        queues->SetDevice( device );
        memAllocator = std::make_shared< MemoryAllocator >( instance, device, physDevice );

        dlssgFrameGen->InitDevice( instance,
                                   physDevice->Get(),
                                   device,
                                   *queues,
                                   memAllocator,
                                   VK_FORMAT_B8G8R8A8_UNORM );

#ifdef RG_USE_SURFACE_WIN32
        if( dlssgFrameGen->IsLoaded() && info->pWin32SurfaceInfo != nullptr )
        {
            surface = dlssgFrameGen->CreateWin32Surface(
                instance, info->pWin32SurfaceInfo->hinstance, info->pWin32SurfaceInfo->hwnd );
        }
#endif
        if( surface == VK_NULL_HANDLE )
        {
            surface = GetSurfaceFromUser( instance, *info );
        }
    }
    else
    {
        surface = GetSurfaceFromUser( instance, *info );
        queues  = std::make_shared< Queues >( physDevice->Get(), surface, true );
        CreateDevice();
        CreateSyncPrimitives();
        queues->SetDevice( device );
        memAllocator = std::make_shared< MemoryAllocator >( instance, device, physDevice );
    }

    cmdManager = std::make_shared< CommandBufferManager >( 
        device, 
        queues );

    uniform = std::make_shared< GlobalUniform >( 
        device, 
        memAllocator );

    swapchain = std::make_shared< Swapchain >(
        device,
        surface,
        physDevice->Get(),
        cmdManager );

    if( dlssgFrameGen && dlssgFrameGen->IsAvailable() )
    {
        dlssgFrameGen->SetBackBufferFormat( swapchain->GetSurfaceFormat() );
    }
    
#ifdef RG_USE_DEVMODE
    if( info->enableDevMode )
    {
        debugWindows = std::make_shared< DebugWindows >( 
            instance,
            physDevice->Get(),
            device,
            queues->GetIndexGraphics(),
            queues->GetGraphics(),
            cmdManager );
        debugWindows->Init( debugWindows );

        devmode = std::make_unique<Devmode>();

        observer = std::make_unique< FolderObserver >( ovrdFolder, upscaledMatFolder );
    }
#endif

    // for world samplers with modifyable lod biad
    worldSamplerManager = std::make_shared< SamplerManager >( device, 8, info->textureSamplerForceMinificationFilterLinear );
    genericSamplerManager = std::make_shared< SamplerManager >( device, 0, info->textureSamplerForceMinificationFilterLinear );

    framebuffers = std::make_shared< Framebuffers >( 
        device, 
        memAllocator, 
        cmdManager,
        *info );

    restirBuffers = std::make_shared< RestirBuffers >( 
        device, 
        memAllocator );

    blueNoise = std::make_shared< BlueNoise >(
        device,
        ovrdFolder / "BlueNoise_LDR_RGBA_128.ktx2", 
        memAllocator, 
        *cmdManager );

    textureManager = std::make_shared< TextureManager >(
        device, 
        memAllocator, 
        worldSamplerManager,
        cmdManager,
        ovrdFolder / "WaterNormal_n.ktx2",
        ovrdFolder / "DirtMask.ktx2",
        info->pbrTextureSwizzling,
        !!info->textureSamplerForceNormalMapFilterLinear,
        IsDevMode(),
        upscaledMatFolder );

    textureMetaManager = std::make_shared< TextureMetaManager >(
        ovrdFolder / DATABASE_FOLDER );

    sceneMetaManager = std::make_shared< SceneMetaManager >(
        ovrdFolder / DATABASE_FOLDER / "scenes.json" );

    cubemapManager = std::make_shared< CubemapManager >(
        device, 
        memAllocator, 
        genericSamplerManager, 
        *cmdManager );

    shaderManager = std::make_shared< ShaderManager >( 
        device, 
        ovrdFolder / SHADERS_FOLDER );

    scene = std::make_shared< Scene >(
        device, 
        *physDevice,
        memAllocator, 
        cmdManager, 
        *uniform, 
        *shaderManager,
        info->allowTexCoordLayer1,
        info->allowTexCoordLayer2,
        info->allowTexCoordLayer3 );

    sceneImportExport = std::make_shared< SceneImportExport >(
        ovrdFolder / SCENES_FOLDER, 
        info->worldUp, 
        info->worldForward, 
        info->worldScale );

    tonemapping = std::make_shared< Tonemapping >(
        device, 
        framebuffers, 
        shaderManager, 
        uniform, 
        memAllocator );

    volumetric = std::make_shared< Volumetric >( 
        device,
        *cmdManager,
        *memAllocator,
        *shaderManager,
        *uniform,
        *blueNoise,
        *framebuffers );

    rasterizer = std::make_shared< Rasterizer >( 
        device,
        physDevice->Get(),
        *shaderManager,
        textureManager,
        *uniform,
        *genericSamplerManager,
        *tonemapping,
        *volumetric,
        memAllocator,
        framebuffers,
        cmdManager,
        *info );

    decalManager = std::make_shared< DecalManager >(
        device, 
        memAllocator, 
        framebuffers,
        *shaderManager, 
        *uniform, 
        *textureManager );

    portalList = std::make_shared< PortalList >( 
        device,
        memAllocator );

    lightManager = std::make_shared< LightManager >( 
        device, 
        memAllocator,
        textureManager );

    lightGrid = std::make_shared< LightGrid >(
        device,
        shaderManager, 
        uniform, 
        blueNoise, 
        lightManager );

    rtPipeline = std::make_shared< RayTracingPipeline >( 
        device,
        physDevice,
        memAllocator,
        *shaderManager,
        *scene,
        *uniform,
        *textureManager,
        *framebuffers,
        *restirBuffers,
        *blueNoise,
        *lightManager,
        *cubemapManager,
        *rasterizer->GetRenderCubemap(),
        *portalList,
        *volumetric,
        *info );

    pathTracer = std::make_shared< PathTracer >( 
        device,
        rtPipeline,
        *shaderManager,
        *framebuffers,
        *uniform,
        *blueNoise,
        *lightManager,
        *restirBuffers );

    imageComposition = std::make_shared< ImageComposition >(
        device, 
        memAllocator, 
        framebuffers, 
        *shaderManager, 
        *uniform, 
        *tonemapping );

    bloom = std::make_shared< Bloom >( 
        device,
        framebuffers,
        *shaderManager,
        *uniform,
        *textureManager,
        *tonemapping );

#ifdef _WIN32
    upscalerFsr = std::make_shared< UpscalerFSR4 >(
        device,
        physDevice->Get(),
        info->worldScale );
#else
    upscalerFsr = std::make_shared< UpscalerFSR3 >(
        device,
        physDevice->Get() );
#endif

    nvDlss = std::make_shared< DLSS >(
        instance, 
        device, 
        physDevice->Get(), 
        info->pAppGUID, 
        libconfig.dlssValidation );

    fsr3FrameGen = std::make_shared< FSR3FrameGeneration >(
        device,
        physDevice->Get(),
        memAllocator,
        queues,
        swapchain->GetSurfaceFormat(),
        info->worldScale );

    cmdManager->SetPreWaitIdleCallback( [ sc = swapchain ]() {
        if( sc )
        {
            if( auto* hooks = sc->GetActiveFrameGeneratorHooks(); hooks && hooks->IsActive() )
            {
                hooks->WaitForPresents();
            }
        }
    } );

    cmdManager->SetDeviceWaitIdleCallback( [ dev = device, sc = swapchain ]() {
        if( sc )
        {
            if( auto* hooks = sc->GetActiveFrameGeneratorHooks(); hooks && hooks->IsActive() )
            {
                hooks->DeviceWaitIdle( dev );
                return;
            }
        }
        vkDeviceWaitIdle( dev );
    } );

    sharpening = std::make_shared< Sharpening >( 
        device, 
        framebuffers, 
        shaderManager );

    denoiser = std::make_shared< Denoiser >(
        instance,
        device,
        physDevice->Get(),
        queues->GetIndexGraphics(),
        memAllocator,
        framebuffers,
        *shaderManager,
        *uniform,
        *lightManager );

    framebuffers->Subscribe( denoiser );

    effectWipe = std::make_shared< EffectWipe >(
        device, 
        framebuffers, 
        uniform, 
        blueNoise, 
        shaderManager, 
        info->effectWipeIsUsed );


    // clang-format on


#define CONSTRUCT_SIMPLE_EFFECT( T ) \
    std::make_shared< T >( device, framebuffers, uniform, shaderManager )
    effectRadialBlur          = CONSTRUCT_SIMPLE_EFFECT( EffectRadialBlur );
    effectChromaticAberration = CONSTRUCT_SIMPLE_EFFECT( EffectChromaticAberration );
    effectInverseBW           = CONSTRUCT_SIMPLE_EFFECT( EffectInverseBW );
    effectHueShift            = CONSTRUCT_SIMPLE_EFFECT( EffectHueShift );
    effectDistortedSides      = CONSTRUCT_SIMPLE_EFFECT( EffectDistortedSides );
    effectWaves               = CONSTRUCT_SIMPLE_EFFECT( EffectWaves );
    effectColorTint           = CONSTRUCT_SIMPLE_EFFECT( EffectColorTint );
    effectTeleport            = CONSTRUCT_SIMPLE_EFFECT( EffectTeleport );
    effectNightVision         = CONSTRUCT_SIMPLE_EFFECT( EffectNightVision );
    effectCrtDecode           = CONSTRUCT_SIMPLE_EFFECT( EffectCrtDecode );
    effectSrgbEncode          = CONSTRUCT_SIMPLE_EFFECT( EffectSrgbEncode );
#undef SIMPLE_EFFECT_CONSTRUCTOR_PARAMS


    shaderManager->Subscribe( denoiser );
    shaderManager->Subscribe( imageComposition );
    shaderManager->Subscribe( rasterizer );
    shaderManager->Subscribe( volumetric );
    shaderManager->Subscribe( decalManager );
    shaderManager->Subscribe( rtPipeline );
    shaderManager->Subscribe( pathTracer );
    shaderManager->Subscribe( lightGrid );
    shaderManager->Subscribe( tonemapping );
    shaderManager->Subscribe( scene->GetVertexPreprocessing() );
    shaderManager->Subscribe( bloom );
    shaderManager->Subscribe( sharpening );
    shaderManager->Subscribe( effectWipe );
    shaderManager->Subscribe( effectRadialBlur );
    shaderManager->Subscribe( effectChromaticAberration );
    shaderManager->Subscribe( effectInverseBW );
    shaderManager->Subscribe( effectHueShift );
    shaderManager->Subscribe( effectDistortedSides );
    shaderManager->Subscribe( effectWaves );
    shaderManager->Subscribe( effectColorTint );
    shaderManager->Subscribe( effectTeleport );
    shaderManager->Subscribe( effectNightVision );
    shaderManager->Subscribe( effectCrtDecode );
    shaderManager->Subscribe( effectSrgbEncode );

    framebuffers->Subscribe( rasterizer );
    framebuffers->Subscribe( decalManager );
    framebuffers->Subscribe( upscalerFsr );
    if( fsr3FrameGen && fsr3FrameGen->IsAvailable() )
    {
        framebuffers->Subscribe( fsr3FrameGen );
    }
    if( dlssgFrameGen && dlssgFrameGen->IsAvailable() )
    {
        framebuffers->Subscribe( dlssgFrameGen );
    }
    framebuffers->Subscribe( restirBuffers );

#ifdef RG_USE_DEVMODE
    if( observer )
    {
        observer->Subscribe( textureManager );
        observer->Subscribe( textureMetaManager );
        observer->Subscribe( sceneMetaManager );
        observer->Subscribe( sceneImportExport );
    }
#endif
}

RTGL1::VulkanDevice::~VulkanDevice()
{
    cmdManager->WaitDeviceIdle();

    effectSrgbEncode.reset();
    effectCrtDecode.reset();
    effectTeleport.reset();
    effectNightVision.reset();
    effectColorTint.reset();
    effectWaves.reset();
    effectDistortedSides.reset();
    effectHueShift.reset();
    effectInverseBW.reset();
    effectChromaticAberration.reset();
    effectRadialBlur.reset();
    effectWipe.reset();

    denoiser.reset();
    sharpening.reset();
    nvDlss.reset();
    upscalerFsr.reset();
    bloom.reset();
    imageComposition.reset();
    pathTracer.reset();
    rtPipeline.reset();

    rasterizer.reset();
    decalManager.reset();
    portalList.reset();
    volumetric.reset();
    tonemapping.reset();
    restirBuffers.reset();
    uniform.reset();

    sceneImportExport.reset();
    scene.reset();
    lightGrid.reset();
    lightManager.reset();

    shaderManager.reset();
    worldSamplerManager.reset();
    genericSamplerManager.reset();
    blueNoise.reset();
    cubemapManager.reset();
    textureManager.reset();
    textureMetaManager.reset();
    sceneMetaManager.reset();

#ifdef RG_USE_DEVMODE
    debugWindows.reset();
    devmode.reset();
    observer.reset();
#endif

    framebuffers.reset();
    cmdManager->SetPreWaitIdleCallback( {} );
    cmdManager->SetDeviceWaitIdleCallback( {} );
    swapchain.reset();
    fsr3FrameGen.reset();
    cmdManager.reset();
    memAllocator.reset();

    if( dlssgFrameGen && dlssgFrameGen->OwnsSurface() )
    {
        dlssgFrameGen->DestroySurface( instance, surface );
    }
    else if( surface != VK_NULL_HANDLE )
    {
        vkDestroySurfaceKHR( instance, surface, nullptr );
    }
    surface = VK_NULL_HANDLE;

    if( dlssgFrameGen )
    {
        dlssgFrameGen->Shutdown();
        dlssgFrameGen.reset();
    }

    queues.reset();
    physDevice.reset();

    DestroySyncPrimitives();

    DestroyDevice();
    DestroyInstance();
}

VKAPI_ATTR VkBool32 VKAPI_CALL
    DebugMessengerCallback( VkDebugUtilsMessageSeverityFlagBitsEXT      messageSeverity,
                            VkDebugUtilsMessageTypeFlagsEXT             messageType,
                            const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
                            void*                                       pUserData )
{
    if( pUserData == nullptr )
    {
        return VK_FALSE;
    }


    // DLSS: ignore error 'VUID-VkCuLaunchInfoNVX-paramCount-arraylength' - 'paramCount must be
    // greater than 0'
    if( pCallbackData->messageIdNumber == 2044605652 )
    {
        return VK_FALSE;
    }


    const char*            msg;
    RgMessageSeverityFlags severity = 0;

    if( messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT )
    {
        msg = "Vulkan::VERBOSE::[%d][%s]\n%s\n\n";
        severity |= RG_MESSAGE_SEVERITY_VERBOSE;
    }
    else if( messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT )
    {
        msg = "Vulkan::INFO::[%d][%s]\n%s\n\n";
        severity |= RG_MESSAGE_SEVERITY_INFO;
    }
    else if( messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT )
    {
        msg = "Vulkan::WARNING::[%d][%s]\n%s\n\n";
        severity |= RG_MESSAGE_SEVERITY_WARNING;
    }
    else if( messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT )
    {
        msg = "Vulkan::ERROR::[%d][%s]\n%s\n\n";
        severity |= RG_MESSAGE_SEVERITY_ERROR;
    }
    else
    {
        msg = "Vulkan::[%d][%s]\n%s\n\n";
        severity |= RG_MESSAGE_SEVERITY_INFO;
    }

    char buf[ 1024 ];
    snprintf( buf,
              std::size( buf ),
              msg,
              pCallbackData->messageIdNumber,
              pCallbackData->pMessageIdName,
              pCallbackData->pMessage );

    auto* device = static_cast< RTGL1::VulkanDevice* >( pUserData );
    device->Print( buf, severity );

    return VK_FALSE;
}

void RTGL1::VulkanDevice::CreateInstance( const RgInstanceCreateInfo& info )
{
    std::vector< const char* > layerNames;

    if( libconfig.vulkanValidation )
    {
        layerNames.push_back( "VK_LAYER_KHRONOS_validation" );
    }

    if( libconfig.fpsMonitor )
    {
        layerNames.push_back( "VK_LAYER_LUNARG_monitor" );
    }

    std::vector< VkExtensionProperties > supportedInstanceExtensions;
    {
        uint32_t count = 0;
        if( vkEnumerateInstanceExtensionProperties( nullptr, &count, nullptr ) == VK_SUCCESS )
        {
            supportedInstanceExtensions.resize( count );
            vkEnumerateInstanceExtensionProperties(
                nullptr, &count, supportedInstanceExtensions.data() );
        }
    }

    auto isExtSupported = [ &supportedInstanceExtensions ]( const char* name ) {
        return std::ranges::any_of( std::as_const( supportedInstanceExtensions ),
                                    [ name ]( const VkExtensionProperties& ext ) {
                                        return std::strcmp( ext.extensionName, name ) == 0;
                                    } );
    };

    std::vector< const char* > extensions = {
        VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
        VK_KHR_SURFACE_EXTENSION_NAME,
    };

    auto addSurfaceExtIfSupported = [ &extensions, &isExtSupported ]( const char* name ) {
        if( isExtSupported( name ) )
        {
            extensions.push_back( name );
        }
    };

#ifdef RG_USE_SURFACE_WIN32
    addSurfaceExtIfSupported( VK_KHR_WIN32_SURFACE_EXTENSION_NAME );
#endif

#ifdef RG_USE_SURFACE_METAL
    addSurfaceExtIfSupported( VK_EXT_METAL_SURFACE_EXTENSION_NAME );
#endif

#ifdef RG_USE_SURFACE_WAYLAND
    addSurfaceExtIfSupported( VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME );
#endif

#ifdef RG_USE_SURFACE_XCB
    addSurfaceExtIfSupported( VK_KHR_XCB_SURFACE_EXTENSION_NAME );
#endif

#ifdef RG_USE_SURFACE_XLIB
    addSurfaceExtIfSupported( VK_KHR_XLIB_SURFACE_EXTENSION_NAME );
#endif

    if( libconfig.vulkanValidation )
    {
        extensions.push_back( VK_EXT_DEBUG_UTILS_EXTENSION_NAME );
        extensions.push_back( VK_EXT_DEBUG_REPORT_EXTENSION_NAME );
        debugUtilsEnabled = true;
    }
    else if( isExtSupported( VK_EXT_DEBUG_UTILS_EXTENSION_NAME ) )
    {
        extensions.push_back( VK_EXT_DEBUG_UTILS_EXTENSION_NAME );
        debugUtilsEnabled = true;
    }

    auto addUniqueExt = [ &extensions, &isExtSupported ]( const char* n ) {
        if( !isExtSupported( n ) )
        {
            return;
        }
        bool exists = std::ranges::any_of(
            std::as_const( extensions ), [ n ]( const char* e ) { return std::strcmp( e, n ) == 0; } );
        if( !exists )
        {
            extensions.push_back( n );
        }
    };

    for( const char* n : DLSS::GetDlssVulkanInstanceExtensions() )
    {
        if( !isExtSupported( n ) )
        {
            debug::Warning( "DLSS: Required Vulkan instance extension '{}' is not supported by driver", n );
            continue;
        }
        addUniqueExt( n );
    }

    if( dlssgFrameGen && dlssgFrameGen->IsLoaded() )
    {
        for( const std::string& ext : dlssgFrameGen->GetRequiredInstanceExtensions() )
        {
            addUniqueExt( ext.c_str() );
        }
    }

    uint32_t loaderApiVersion = VK_API_VERSION_1_2;
    if( vkEnumerateInstanceVersion( &loaderApiVersion ) != VK_SUCCESS )
    {
        loaderApiVersion = VK_API_VERSION_1_2;
    }
    const uint32_t targetApiVersion =
        ( loaderApiVersion >= VK_API_VERSION_1_3 ) ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
    instanceApiVersion = targetApiVersion;

    VkApplicationInfo appInfo = {
        .sType            = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = info.pAppName,
        .pEngineName      = "RTGL1",
        .apiVersion       = targetApiVersion,
    };

    VkInstanceCreateInfo instanceInfo = {
        .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo        = &appInfo,
        .enabledLayerCount       = static_cast< uint32_t >( layerNames.size() ),
        .ppEnabledLayerNames     = layerNames.data(),
        .enabledExtensionCount   = static_cast< uint32_t >( extensions.size() ),
        .ppEnabledExtensionNames = extensions.data(),
    };

    VkResult r = vkCreateInstance( &instanceInfo, nullptr, &instance );
    VK_CHECKERROR( r );


    if( libconfig.vulkanValidation )
    {
        InitInstanceExtensionFunctions_DebugUtils( instance );

        // init debug utilsdebugMessenger
        VkDebugUtilsMessengerCreateInfoEXT debugMessengerInfo = {
            .sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
            .pfnUserCallback = DebugMessengerCallback,
            .pUserData       = static_cast< void* >( this ),
        };

        r = svkCreateDebugUtilsMessengerEXT(
            instance, &debugMessengerInfo, nullptr, &debugMessenger );
        VK_CHECKERROR( r );
    }
}

void RTGL1::VulkanDevice::CreateDevice()
{
    VkPhysicalDeviceFeatures features = {
#ifdef NDEBUG
        .robustBufferAccess                      = 0,
#else
        .robustBufferAccess                      = 1,
#endif
        .fullDrawIndexUint32                     = 1,
        .imageCubeArray                          = 1,
        .independentBlend                        = 1,
        .geometryShader                          = 0,
        .tessellationShader                      = 0,
        .sampleRateShading                       = 0,
        .dualSrcBlend                            = 0,
        .logicOp                                 = 1,
        .multiDrawIndirect                       = 1,
        .drawIndirectFirstInstance               = 1,
        .depthClamp                              = 1,
        .depthBiasClamp                          = 1,
        .fillModeNonSolid                        = 0,
        .depthBounds                             = 1,
        .wideLines                               = 0,
        .largePoints                             = 0,
        .alphaToOne                              = 0,
        .multiViewport                           = 1,
        .samplerAnisotropy                       = 1,
        .textureCompressionETC2                  = 0,
        .textureCompressionASTC_LDR              = 0,
        .textureCompressionBC                    = 0,
        .occlusionQueryPrecise                   = 0,
        .pipelineStatisticsQuery                 = 1,
        .vertexPipelineStoresAndAtomics          = 1,
        .fragmentStoresAndAtomics                = 1,
        .shaderTessellationAndGeometryPointSize  = 1,
        .shaderImageGatherExtended               = 1,
        .shaderStorageImageExtendedFormats       = 1,
        .shaderStorageImageMultisample           = 0,
        .shaderStorageImageReadWithoutFormat     = 1,
        .shaderStorageImageWriteWithoutFormat    = 1,
        .shaderUniformBufferArrayDynamicIndexing = 1,
        .shaderSampledImageArrayDynamicIndexing  = 1,
        .shaderStorageBufferArrayDynamicIndexing = 1,
        .shaderStorageImageArrayDynamicIndexing  = 1,
        .shaderClipDistance                      = 1,
        .shaderCullDistance                      = 1,
        .shaderFloat64                           = 1,
        .shaderInt64                             = 1,
        .shaderInt16                             = 1,
        .shaderResourceResidency                 = 1,
        .shaderResourceMinLod                    = 1,
        .sparseBinding                           = 0,
        .sparseResidencyBuffer                   = 0,
        .sparseResidencyImage2D                  = 0,
        .sparseResidencyImage3D                  = 0,
        .sparseResidency2Samples                 = 0,
        .sparseResidency4Samples                 = 0,
        .sparseResidency8Samples                 = 0,
        .sparseResidency16Samples                = 0,
        .sparseResidencyAliased                  = 0,
        .variableMultisampleRate                 = 0,
        .inheritedQueries                        = 1,
    };

    std::vector< VkExtensionProperties > supportedDeviceExtensions;
    {
        uint32_t count = 0;
        if( vkEnumerateDeviceExtensionProperties( physDevice->Get(), nullptr, &count, nullptr ) ==
            VK_SUCCESS )
        {
            supportedDeviceExtensions.resize( count );
            vkEnumerateDeviceExtensionProperties(
                physDevice->Get(), nullptr, &count, supportedDeviceExtensions.data() );
        }
    }

    std::vector< const char* > deviceExtensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_MAINTENANCE_1_EXTENSION_NAME,
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
        VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME,
        VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
        VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
        VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME,
        VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME,
    };

    auto hasExt = [ &supportedDeviceExtensions ]( const char* name ) {
        return std::any_of( supportedDeviceExtensions.cbegin(),
                            supportedDeviceExtensions.cend(),
                            [ name ]( const VkExtensionProperties& ext ) {
                                return !std::strcmp( ext.extensionName, name );
                            } );
    };

    const bool hasRobustness2   = hasExt( VK_EXT_ROBUSTNESS_2_EXTENSION_NAME );
    const bool useVk13Features  = ( instanceApiVersion >= VK_API_VERSION_1_3 ) &&
                                  ( physDevice->GetApiVersion() >= VK_API_VERSION_1_3 );

    void* optionalTailPNext = nullptr;

    VkPhysicalDeviceVulkan12Features supportedV12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    };
    void* queryPNext = &supportedV12;

    VkPhysicalDeviceVulkan13Features supportedV13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .pNext = queryPNext,
    };
    if( useVk13Features )
    {
        queryPNext = &supportedV13;
    }

#ifdef VK_NV_optical_flow
    VkPhysicalDeviceOpticalFlowFeaturesNV supportedOpticalFlow = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPTICAL_FLOW_FEATURES_NV,
        .pNext = queryPNext,
    };
    if( hasExt( VK_NV_OPTICAL_FLOW_EXTENSION_NAME ) )
    {
        queryPNext = &supportedOpticalFlow;
    }
#endif

#ifdef VK_KHR_cooperative_matrix
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR supportedCoopMatrix = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
        .pNext = queryPNext,
    };
    if( hasExt( VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME ) )
    {
        queryPNext = &supportedCoopMatrix;
    }
#endif

#ifdef VK_KHR_shader_integer_dot_product
    VkPhysicalDeviceShaderIntegerDotProductFeaturesKHR supportedIntDot = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES_KHR,
        .pNext = queryPNext,
    };
    if( !useVk13Features && hasExt( VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME ) )
    {
        queryPNext = &supportedIntDot;
    }
#endif

#ifdef VK_EXT_shader_float8
    VkPhysicalDeviceShaderFloat8FeaturesEXT supportedFloat8 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT,
        .pNext = queryPNext,
    };
    if( hasExt( VK_EXT_SHADER_FLOAT8_EXTENSION_NAME ) )
    {
        queryPNext = &supportedFloat8;
    }
#endif

#ifdef VK_EXT_subgroup_size_control
    VkPhysicalDeviceSubgroupSizeControlFeaturesEXT supportedSubgroupSizeControl = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT,
        .pNext = queryPNext,
    };
    if( !useVk13Features && hasExt( VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME ) )
    {
        queryPNext = &supportedSubgroupSizeControl;
    }
#endif

#ifdef VK_KHR_compute_shader_derivatives
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR supportedComputeDerivatives = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR,
        .pNext = queryPNext,
    };
    if( hasExt( VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME ) )
    {
        queryPNext = &supportedComputeDerivatives;
    }
#endif

    VkPhysicalDeviceFeatures2 queryFeatures2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = queryPNext,
    };
    vkGetPhysicalDeviceFeatures2( physDevice->Get(), &queryFeatures2 );

#ifdef VK_NV_optical_flow
    VkPhysicalDeviceOpticalFlowFeaturesNV opticalFlowFeatures = {
        .sType       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPTICAL_FLOW_FEATURES_NV,
        .pNext       = optionalTailPNext,
        .opticalFlow = VK_TRUE,
    };
    if( dlssgFrameGen && dlssgFrameGen->RequiresOpticalFlowFeature() &&
        queues->HasSlOpticalFlowQueue() && hasExt( VK_NV_OPTICAL_FLOW_EXTENSION_NAME ) &&
        supportedOpticalFlow.opticalFlow )
    {
        deviceExtensions.push_back( VK_NV_OPTICAL_FLOW_EXTENSION_NAME );
        optionalTailPNext = &opticalFlowFeatures;
    }
#endif

#ifdef VK_KHR_cooperative_matrix
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR coopMatrix = {
        .sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
        .pNext             = optionalTailPNext,
        .cooperativeMatrix = VK_TRUE,
    };
    if( hasExt( VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME ) && supportedCoopMatrix.cooperativeMatrix )
    {
        deviceExtensions.push_back( VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME );
        optionalTailPNext = &coopMatrix;
    }
#endif

#ifdef VK_KHR_shader_integer_dot_product
    VkPhysicalDeviceShaderIntegerDotProductFeaturesKHR intDot = {
        .sType                   = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES_KHR,
        .pNext                   = optionalTailPNext,
        .shaderIntegerDotProduct = VK_TRUE,
    };
    if( !useVk13Features && hasExt( VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME ) &&
        supportedIntDot.shaderIntegerDotProduct )
    {
        deviceExtensions.push_back( VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME );
        optionalTailPNext = &intDot;
    }
#endif

#ifdef VK_EXT_shader_float8
    VkPhysicalDeviceShaderFloat8FeaturesEXT float8 = {
        .sType                         = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT,
        .pNext                         = optionalTailPNext,
        .shaderFloat8                  = supportedFloat8.shaderFloat8,
        .shaderFloat8CooperativeMatrix = supportedFloat8.shaderFloat8CooperativeMatrix,
    };
    if( hasExt( VK_EXT_SHADER_FLOAT8_EXTENSION_NAME ) && supportedFloat8.shaderFloat8 )
    {
        deviceExtensions.push_back( VK_EXT_SHADER_FLOAT8_EXTENSION_NAME );
        optionalTailPNext = &float8;
    }
#endif

#ifdef VK_EXT_subgroup_size_control
    VkPhysicalDeviceSubgroupSizeControlFeaturesEXT subgroupSizeControl = {
        .sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT,
        .pNext                = optionalTailPNext,
        .subgroupSizeControl  = supportedSubgroupSizeControl.subgroupSizeControl,
        .computeFullSubgroups = supportedSubgroupSizeControl.computeFullSubgroups,
    };
    if( !useVk13Features && hasExt( VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME ) &&
        supportedSubgroupSizeControl.subgroupSizeControl )
    {
        deviceExtensions.push_back( VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME );
        optionalTailPNext = &subgroupSizeControl;
    }
#endif

#ifdef VK_KHR_compute_shader_derivatives
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR computeDerivatives = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR,
        .pNext = optionalTailPNext,
        .computeDerivativeGroupQuads  = supportedComputeDerivatives.computeDerivativeGroupQuads,
        .computeDerivativeGroupLinear = supportedComputeDerivatives.computeDerivativeGroupLinear,
    };
    if( hasExt( VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME ) &&
        ( supportedComputeDerivatives.computeDerivativeGroupQuads ||
          supportedComputeDerivatives.computeDerivativeGroupLinear ) )
    {
        deviceExtensions.push_back( VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME );
        optionalTailPNext = &computeDerivatives;
    }
#endif

    VkPhysicalDeviceRobustness2FeaturesEXT robustness = {
        .sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT,
        .pNext               = optionalTailPNext,
        .robustBufferAccess2 = false,
        .robustImageAccess2  = false,
        .nullDescriptor      = true,
    };

    if( hasRobustness2 )
    {
        deviceExtensions.push_back( VK_EXT_ROBUSTNESS_2_EXTENSION_NAME );
    }

    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT extendedDynamicState = {
        .sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT,
        .pNext                = hasRobustness2 ? static_cast< void* >( &robustness ) : optionalTailPNext,
        .extendedDynamicState = 1,
    };

    VkPhysicalDeviceDynamicRenderingFeaturesKHR dynamicRendering = {
        .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
        .pNext            = &extendedDynamicState,
        .dynamicRendering = 1,
    };

    VkPhysicalDeviceVulkan13Features vulkan13Features = {
        .sType                   = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .pNext                   = &extendedDynamicState,
        .subgroupSizeControl     = supportedV13.subgroupSizeControl,
        .computeFullSubgroups    = supportedV13.computeFullSubgroups,
        .synchronization2        = 1,
        .dynamicRendering        = 1,
        .shaderIntegerDotProduct = supportedV13.shaderIntegerDotProduct,
        .maintenance4            = supportedV13.maintenance4,
    };

    if( useVk13Features && dlssgFrameGen && dlssgFrameGen->IsLoaded() )
    {
        for( const std::string& f : dlssgFrameGen->GetRequiredFeatures13() )
        {
            if( f == "robustImageAccess" && supportedV13.robustImageAccess )
                vulkan13Features.robustImageAccess = VK_TRUE;
            else if( f == "inlineUniformBlock" && supportedV13.inlineUniformBlock )
                vulkan13Features.inlineUniformBlock = VK_TRUE;
            else if( f == "pipelineCreationCacheControl" && supportedV13.pipelineCreationCacheControl )
                vulkan13Features.pipelineCreationCacheControl = VK_TRUE;
            else if( f == "privateData" && supportedV13.privateData )
                vulkan13Features.privateData = VK_TRUE;
            else if( f == "shaderDemoteToHelperInvocation" && supportedV13.shaderDemoteToHelperInvocation )
                vulkan13Features.shaderDemoteToHelperInvocation = VK_TRUE;
            else if( f == "shaderTerminateInvocation" && supportedV13.shaderTerminateInvocation )
                vulkan13Features.shaderTerminateInvocation = VK_TRUE;
            else if( f == "shaderZeroInitializeWorkgroupMemory" && supportedV13.shaderZeroInitializeWorkgroupMemory )
                vulkan13Features.shaderZeroInitializeWorkgroupMemory = VK_TRUE;
        }
    }

    VkPhysicalDeviceVulkan12Features vulkan12Features = {
        .sType                                      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext                                      = useVk13Features
                                                          ? static_cast< void* >( &vulkan13Features )
                                                          : static_cast< void* >( &dynamicRendering ),
        .samplerMirrorClampToEdge                   = 1,
        .drawIndirectCount                          = 1,
        .storageBuffer8BitAccess                    = supportedV12.storageBuffer8BitAccess,
        .uniformAndStorageBuffer8BitAccess          = supportedV12.uniformAndStorageBuffer8BitAccess,
        .shaderFloat16                              = 1,
        .shaderInt8                                 = supportedV12.shaderInt8,
        .descriptorIndexing                         = supportedV12.descriptorIndexing,
        .shaderSampledImageArrayNonUniformIndexing  = 1,
        .shaderStorageBufferArrayNonUniformIndexing = 1,
        .runtimeDescriptorArray                     = 1,
        .timelineSemaphore                          = 1,
        .bufferDeviceAddress                        = 1,
    };

    if( dlssgFrameGen && dlssgFrameGen->IsLoaded() )
    {
        for( const std::string& f : dlssgFrameGen->GetRequiredFeatures12() )
        {
            if( f == "scalarBlockLayout" && supportedV12.scalarBlockLayout )
                vulkan12Features.scalarBlockLayout = VK_TRUE;
            else if( f == "uniformBufferStandardLayout" && supportedV12.uniformBufferStandardLayout )
                vulkan12Features.uniformBufferStandardLayout = VK_TRUE;
            else if( f == "vulkanMemoryModel" && supportedV12.vulkanMemoryModel )
                vulkan12Features.vulkanMemoryModel = VK_TRUE;
            else if( f == "vulkanMemoryModelDeviceScope" && supportedV12.vulkanMemoryModelDeviceScope )
                vulkan12Features.vulkanMemoryModelDeviceScope = VK_TRUE;
            else if( f == "descriptorBindingPartiallyBound" && supportedV12.descriptorBindingPartiallyBound )
                vulkan12Features.descriptorBindingPartiallyBound = VK_TRUE;
            else if( f == "descriptorBindingVariableDescriptorCount" && supportedV12.descriptorBindingVariableDescriptorCount )
                vulkan12Features.descriptorBindingVariableDescriptorCount = VK_TRUE;
            else if( f == "descriptorBindingUpdateUnusedWhilePending" && supportedV12.descriptorBindingUpdateUnusedWhilePending )
                vulkan12Features.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
            else if( f == "hostQueryReset" && supportedV12.hostQueryReset )
                vulkan12Features.hostQueryReset = VK_TRUE;
            else if( f == "separateDepthStencilLayouts" && supportedV12.separateDepthStencilLayouts )
                vulkan12Features.separateDepthStencilLayouts = VK_TRUE;
            else if( f == "shaderSubgroupExtendedTypes" && supportedV12.shaderSubgroupExtendedTypes )
                vulkan12Features.shaderSubgroupExtendedTypes = VK_TRUE;
            else if( f == "shaderBufferInt64Atomics" && supportedV12.shaderBufferInt64Atomics )
                vulkan12Features.shaderBufferInt64Atomics = VK_TRUE;
            else if( f == "shaderSharedInt64Atomics" && supportedV12.shaderSharedInt64Atomics )
                vulkan12Features.shaderSharedInt64Atomics = VK_TRUE;
        }
    }

    VkPhysicalDeviceMultiviewFeatures multiviewFeatures = {
        .sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,
        .pNext     = &vulkan12Features,
        .multiview = 1,
    };

    VkPhysicalDevice16BitStorageFeatures storage16 = {
        .sType                    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
        .pNext                    = &multiviewFeatures,
        .storageBuffer16BitAccess = 1,
    };

    VkPhysicalDeviceSynchronization2FeaturesKHR sync2Features = {
        .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR,
        .pNext            = &storage16,
        .synchronization2 = 1,
    };

    VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR rtMaintenance1Features = {
        .sType                                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_MAINTENANCE_1_FEATURES_KHR,
        .pNext                                = useVk13Features
                                                    ? static_cast< void* >( &storage16 )
                                                    : static_cast< void* >( &sync2Features ),
        .rayTracingMaintenance1               = 1,
        .rayTracingPipelineTraceRaysIndirect2 = 1,
    };

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtPipelineFeatures = {
        .sType              = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext              = &rtMaintenance1Features,
        .rayTracingPipeline = 1,
    };

    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &rtPipelineFeatures,
        .accelerationStructure = 1,
    };

    VkPhysicalDeviceFeatures2 physicalDeviceFeatures2 = {
        .sType    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext    = &asFeatures,
        .features = features,
    };

    auto addUniqueDevExt = [ &deviceExtensions, &hasExt ]( const char* n ) {
        if( !hasExt( n ) )
        {
            return;
        }
        bool exists = std::any_of( deviceExtensions.cbegin(),
                                   deviceExtensions.cend(),
                                   [ n ]( const char* e ) { return !std::strcmp( e, n ); } );
        if( !exists )
        {
            deviceExtensions.push_back( n );
        }
    };

    for( const char* n : DLSS::GetDlssVulkanDeviceExtensions() )
    {
        if( !hasExt( n ) )
        {
            debug::Warning( "DLSS: Required Vulkan device extension '{}' is not supported by driver", n );
            continue;
        }
        addUniqueDevExt( n );
    }

    if( dlssgFrameGen && dlssgFrameGen->IsLoaded() )
    {
        for( const std::string& ext : dlssgFrameGen->GetRequiredDeviceExtensions() )
        {
            addUniqueDevExt( ext.c_str() );
        }
    }

    const auto queueCreateInfos = queues->GetDeviceQueueCreateInfos();

    VkDeviceCreateInfo deviceCreateInfo = {
        .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext                   = &physicalDeviceFeatures2,
        .queueCreateInfoCount    = static_cast< uint32_t >( queueCreateInfos.size() ),
        .pQueueCreateInfos       = queueCreateInfos.data(),
        .enabledExtensionCount   = static_cast< uint32_t >( deviceExtensions.size() ),
        .ppEnabledExtensionNames = deviceExtensions.data(),
        .pEnabledFeatures        = nullptr,
    };

    VkResult r = vkCreateDevice( physDevice->Get(), &deviceCreateInfo, nullptr, &device );
    VK_CHECKERROR( r );

    InitDeviceExtensionFunctions( device );

    if( debugUtilsEnabled )
    {
        InitDeviceExtensionFunctions_DebugUtils( device );
    }
}

void RTGL1::VulkanDevice::CreateSyncPrimitives()
{
    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        {
            VkSemaphoreCreateInfo semaphoreInfo = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            };
            VkResult r = vkCreateSemaphore(
                device, &semaphoreInfo, nullptr, &imageAvailableSemaphores[ i ] );

            VK_CHECKERROR( r );
            SET_DEBUG_NAME( device,
                            imageAvailableSemaphores[ i ],
                            VK_OBJECT_TYPE_SEMAPHORE,
                            "Image available semaphore" );
        }

        {
            VkSemaphoreCreateInfo semaphoreInfo = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            };
            VkResult r =
                vkCreateSemaphore( device, &semaphoreInfo, nullptr, &inFrameSemaphores[ i ] );

            VK_CHECKERROR( r );
            SET_DEBUG_NAME(
                device, inFrameSemaphores[ i ], VK_OBJECT_TYPE_SEMAPHORE, "In-frame semaphore" );
        }

        {
            VkFenceCreateInfo signaledFenceInfo = {
                .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
                .flags = VK_FENCE_CREATE_SIGNALED_BIT,
            };
            VkResult r = vkCreateFence( device, &signaledFenceInfo, nullptr, &frameFences[ i ] );

            VK_CHECKERROR( r );
            SET_DEBUG_NAME( device, frameFences[ i ], VK_OBJECT_TYPE_FENCE, "Frame fence" );
        }

        {
            VkFenceCreateInfo nonSignaledFenceInfo = {
                .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            };
            VkResult r =
                vkCreateFence( device, &nonSignaledFenceInfo, nullptr, &outOfFrameFences[ i ] );

            VK_CHECKERROR( r );
            SET_DEBUG_NAME(
                device, outOfFrameFences[ i ], VK_OBJECT_TYPE_FENCE, "Out of frame fence" );
        }
    }
}

void RTGL1::VulkanDevice::DestroyInstance()
{
    if( debugMessenger != VK_NULL_HANDLE )
    {
        svkDestroyDebugUtilsMessengerEXT( instance, debugMessenger, nullptr );
    }

    vkDestroyInstance( instance, nullptr );
}

void RTGL1::VulkanDevice::DestroyDevice()
{
    vkDestroyDevice( device, nullptr );
}

void RTGL1::VulkanDevice::DestroySyncPrimitives()
{
    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        vkDestroySemaphore( device, imageAvailableSemaphores[ i ], nullptr );
        vkDestroySemaphore( device, inFrameSemaphores[ i ], nullptr );

        vkDestroyFence( device, frameFences[ i ], nullptr );
        vkDestroyFence( device, outOfFrameFences[ i ], nullptr );
    }
}

void RTGL1::VulkanDevice::ValidateCreateInfo( const RgInstanceCreateInfo* pInfo ) const
{
    using namespace std::string_literals;

    if( pInfo == nullptr )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT, "Argument is null" );
    }

    {
        int count = !!pInfo->pWin32SurfaceInfo + !!pInfo->pMetalSurfaceCreateInfo +
                    !!pInfo->pWaylandSurfaceCreateInfo + !!pInfo->pXcbSurfaceCreateInfo +
                    !!pInfo->pXlibSurfaceCreateInfo;

        if( count != 1 )
        {
            throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                               "Exactly one of the surface infos must be not null" );
        }
    }

    if( pInfo->rasterizedSkyCubemapSize == 0 )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "rasterizedSkyCubemapSize must be non-zero" );
    }

    if( pInfo->primaryRaysMaxAlbedoLayers > MATERIALS_MAX_LAYER_COUNT )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "primaryRaysMaxAlbedoLayers must be <="s +
                               std::to_string( MATERIALS_MAX_LAYER_COUNT ) );
    }

    if( pInfo->indirectIlluminationMaxAlbedoLayers > MATERIALS_MAX_LAYER_COUNT )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "indirectIlluminationMaxAlbedoLayers must be <="s +
                               std::to_string( MATERIALS_MAX_LAYER_COUNT ) );
    }

    if( pInfo->worldScale <= 0.00001f )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT, "worldScale is too small" );
    }

    if( Utils::IsAlmostZero( pInfo->worldUp ) )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "worldUp vector is too small to represent direction" );
    }

    if( Utils::IsAlmostZero( pInfo->worldForward ) )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_ARGUMENT,
                           "worldForward vector is too small to represent direction" );
    }
}

