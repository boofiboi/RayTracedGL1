#include "DLSSGFrameGeneration.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <utility>

#include <sl.h>
#include <sl_consts.h>
#include <sl_core_api.h>
#include <sl_dlss_g.h>
#include <sl_helpers_vk.h>
#include <sl_matrix_helpers.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_security.h>

#include "MemoryAllocator.h"
#include "RenderResolutionHelper.h"
#include "RgException.h"

namespace
{

std::wstring GetExeDirPath()
{
    wchar_t appPath[ MAX_PATH ]{};
    DWORD   len = GetModuleFileNameW( nullptr, appPath, MAX_PATH );
    if( len == 0 || len >= MAX_PATH )
    {
        return {};
    }
    std::wstring path( appPath );
    size_t       pos = path.find_last_of( L"\\/" );
    return pos == std::wstring::npos ? std::wstring{} : path.substr( 0, pos );
}

std::wstring GetCurrentDllDirPath()
{
    HMODULE hModule = nullptr;
    if( GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast< LPCWSTR >( &GetExeDirPath ),
            &hModule ) )
    {
        wchar_t modPath[ MAX_PATH ]{};
        DWORD   len = GetModuleFileNameW( hModule, modPath, MAX_PATH );
        if( len > 0 && len < MAX_PATH )
        {
            std::wstring path( modPath );
            size_t       pos = path.find_last_of( L"\\/" );
            if( pos != std::wstring::npos )
            {
                return path.substr( 0, pos );
            }
        }
    }
    return {};
}

void SlLogCallback( sl::LogType type, const char* msg )
{
    if( !msg )
    {
        return;
    }
    switch( type )
    {
        case sl::LogType::eError: RTGL1::debug::Warning( "Streamline [ERROR]: {}", msg ); break;
        case sl::LogType::eWarn: RTGL1::debug::Warning( "Streamline [WARN]: {}", msg ); break;
        default: RTGL1::debug::Verbose( "Streamline: {}", msg ); break;
    }
}

void AddUniqueString( std::vector< std::string >& dst, const char* str )
{
    if( !str || str[ 0 ] == '\0' )
    {
        return;
    }
    if( std::find( dst.begin(), dst.end(), str ) == dst.end() )
    {
        dst.emplace_back( str );
    }
}

}

struct RTGL1::DLSSGFrameGeneration::Impl
{
    static constexpr uint32_t HUDLESS_IMAGE_COUNT = 4;
    static constexpr uint32_t VIEWPORT_ID         = 0;

    HMODULE      interposerModule{ nullptr };
    std::wstring pluginDir;
    bool         slInitialized{ false };
    bool         deviceInitialized{ false };
    bool         dlssgSupported{ false };
    bool         reflexSupported{ false };
    bool         dlssgLoaded{ false };
    bool         swapchainActive{ false };
    bool         swapchainCreateFailed{ false };
    bool         ownsSurface{ false };
    bool         reflexActive{ false };
    uint32_t     maxGeneratedFrames{ 1 };

    PFun_slInit*                   pfnSlInit{ nullptr };
    PFun_slShutdown*               pfnSlShutdown{ nullptr };
    PFun_slIsFeatureSupported*     pfnSlIsFeatureSupported{ nullptr };
    PFun_slIsFeatureLoaded*        pfnSlIsFeatureLoaded{ nullptr };
    PFun_slSetFeatureLoaded*       pfnSlSetFeatureLoaded{ nullptr };
    PFun_slGetFeatureRequirements* pfnSlGetFeatureRequirements{ nullptr };
    PFun_slSetConstants*           pfnSlSetConstants{ nullptr };
    PFun_slSetTagForFrame*         pfnSlSetTagForFrame{ nullptr };
    PFun_slGetNewFrameToken*       pfnSlGetNewFrameToken{ nullptr };
    PFun_slGetFeatureFunction*     pfnSlGetFeatureFunction{ nullptr };
    PFun_slFreeResources*          pfnSlFreeResources{ nullptr };
    PFun_slSetVulkanInfo*          pfnSlSetVulkanInfo{ nullptr };

    PFN_vkGetInstanceProcAddr      pfnVkGetInstanceProcAddr{ nullptr };
    PFN_vkGetDeviceProcAddr        pfnVkGetDeviceProcAddr{ nullptr };

    PFN_vkCreateWin32SurfaceKHR    pfnCreateWin32Surface{ nullptr };
    PFN_vkDestroySurfaceKHR        pfnDestroySurface{ nullptr };
    PFN_vkCreateSwapchainKHR       pfnCreateSwapchain{ nullptr };
    PFN_vkDestroySwapchainKHR      pfnDestroySwapchain{ nullptr };
    PFN_vkGetSwapchainImagesKHR    pfnGetSwapchainImages{ nullptr };
    PFN_vkAcquireNextImageKHR      pfnAcquireNextImage{ nullptr };
    PFN_vkQueuePresentKHR          pfnQueuePresent{ nullptr };
    PFN_vkDeviceWaitIdle           pfnDeviceWaitIdle{ nullptr };

    PFun_slDLSSGSetOptions*        pfnDlssgSetOptions{ nullptr };
    PFun_slDLSSGGetState*          pfnDlssgGetState{ nullptr };
    PFun_slReflexSetOptions*       pfnReflexSetOptions{ nullptr };
    PFun_slReflexSleep*            pfnReflexSleep{ nullptr };
    PFun_slPCLSetMarker*           pfnPclSetMarker{ nullptr };

    std::vector< std::string > requiredInstanceExtensions;
    std::vector< std::string > requiredDeviceExtensions;
    std::vector< std::string > requiredFeatures12;
    std::vector< std::string > requiredFeatures13;
    bool                       requiresOpticalFlow{ false };
    ExtraQueueRequests         extraQueues{};

    VkDevice                           device{ VK_NULL_HANDLE };
    std::shared_ptr< MemoryAllocator > allocator;
    VkFormat                           backBufferFormat{ VK_FORMAT_UNDEFINED };
    uint32_t                           graphicsQueueFamily{ 0 };
    uint32_t                           computeQueueFamily{ 0 };

    VkImage        hudlessImages[ HUDLESS_IMAGE_COUNT ]{};
    VkImageView    hudlessViews[ HUDLESS_IMAGE_COUNT ]{};
    VkDeviceMemory hudlessMemories[ HUDLESS_IMAGE_COUNT ]{};
    uint32_t       currentHudlessIndex{ 0 };
    uint32_t       lastCapturedHudlessIndex{ 0 };
    uint32_t       lastDisplayWidth{ 0 };
    uint32_t       lastDisplayHeight{ 0 };
    uint32_t       lastRenderWidth{ 0 };
    uint32_t       lastRenderHeight{ 0 };
    VkFormat       lastDepthFormat{ VK_FORMAT_UNDEFINED };
    VkFormat       lastMotionFormat{ VK_FORMAT_UNDEFINED };

    sl::FrameToken* currentFrameToken{ nullptr };
    uint32_t        currentTokenFrameId{ UINT32_MAX };

    sl::float4x4 prevCameraToWorld{};
    sl::float4x4 prevCameraViewToClip{};
    bool         hasPrevCamera{ false };

    bool ResolveFeatureFunctions()
    {
        if( !pfnSlGetFeatureFunction )
        {
            return false;
        }

        void* fn = nullptr;
        if( pfnSlGetFeatureFunction( sl::kFeatureDLSS_G, "slDLSSGSetOptions", fn ) == sl::Result::eOk )
        {
            pfnDlssgSetOptions = reinterpret_cast< PFun_slDLSSGSetOptions* >( fn );
        }
        fn = nullptr;
        if( pfnSlGetFeatureFunction( sl::kFeatureDLSS_G, "slDLSSGGetState", fn ) == sl::Result::eOk )
        {
            pfnDlssgGetState = reinterpret_cast< PFun_slDLSSGGetState* >( fn );
        }

        if( reflexSupported )
        {
            fn = nullptr;
            if( pfnSlGetFeatureFunction( sl::kFeatureReflex, "slReflexSetOptions", fn ) == sl::Result::eOk )
            {
                pfnReflexSetOptions = reinterpret_cast< PFun_slReflexSetOptions* >( fn );
            }
            fn = nullptr;
            if( pfnSlGetFeatureFunction( sl::kFeatureReflex, "slReflexSleep", fn ) == sl::Result::eOk )
            {
                pfnReflexSleep = reinterpret_cast< PFun_slReflexSleep* >( fn );
            }
            fn = nullptr;
            if( pfnSlGetFeatureFunction( sl::kFeaturePCL, "slPCLSetMarker", fn ) == sl::Result::eOk )
            {
                pfnPclSetMarker = reinterpret_cast< PFun_slPCLSetMarker* >( fn );
            }
        }

        return pfnDlssgSetOptions != nullptr && pfnDlssgGetState != nullptr;
    }

    void EnsureFrameToken( uint32_t frameId )
    {
        if( !pfnSlGetNewFrameToken )
        {
            return;
        }
        if( currentFrameToken == nullptr || currentTokenFrameId != frameId )
        {
            if( pfnSlGetNewFrameToken( currentFrameToken, &frameId ) == sl::Result::eOk )
            {
                currentTokenFrameId = frameId;
            }
        }
    }

    void SetReflexMode( bool enable )
    {
        if( !reflexSupported || !pfnReflexSetOptions )
        {
            return;
        }
        if( reflexActive == enable )
        {
            return;
        }
        sl::ReflexOptions opts{};
        opts.mode         = enable ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
        opts.frameLimitUs = 0;
        pfnReflexSetOptions( opts );
        reflexActive = enable;
    }

    void DestroyHudlessImages()
    {
        if( device == VK_NULL_HANDLE )
        {
            return;
        }
        for( uint32_t i = 0; i < HUDLESS_IMAGE_COUNT; i++ )
        {
            if( hudlessViews[ i ] != VK_NULL_HANDLE )
            {
                vkDestroyImageView( device, hudlessViews[ i ], nullptr );
                hudlessViews[ i ] = VK_NULL_HANDLE;
            }
            if( hudlessImages[ i ] != VK_NULL_HANDLE )
            {
                vkDestroyImage( device, hudlessImages[ i ], nullptr );
                hudlessImages[ i ] = VK_NULL_HANDLE;
            }
            if( hudlessMemories[ i ] != VK_NULL_HANDLE )
            {
                MemoryAllocator::FreeDedicated( device, hudlessMemories[ i ] );
                hudlessMemories[ i ] = VK_NULL_HANDLE;
            }
        }
    }

    void CreateHudlessImages( uint32_t width, uint32_t height )
    {
        DestroyHudlessImages();
        if( device == VK_NULL_HANDLE || !allocator || backBufferFormat == VK_FORMAT_UNDEFINED )
        {
            return;
        }

        const uint32_t queueFamilies[ 2 ] = { graphicsQueueFamily, computeQueueFamily };
        const bool     useConcurrent      = graphicsQueueFamily != computeQueueFamily;

        for( uint32_t i = 0; i < HUDLESS_IMAGE_COUNT; i++ )
        {
            VkImageCreateInfo imageInfo = {
                .sType                 = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .imageType             = VK_IMAGE_TYPE_2D,
                .format                = backBufferFormat,
                .extent                = { width, height, 1 },
                .mipLevels             = 1,
                .arrayLayers           = 1,
                .samples               = VK_SAMPLE_COUNT_1_BIT,
                .tiling                = VK_IMAGE_TILING_OPTIMAL,
                .usage                 = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                         VK_IMAGE_USAGE_SAMPLED_BIT,
                .sharingMode           = useConcurrent ? VK_SHARING_MODE_CONCURRENT
                                                       : VK_SHARING_MODE_EXCLUSIVE,
                .queueFamilyIndexCount = useConcurrent ? 2u : 0u,
                .pQueueFamilyIndices   = useConcurrent ? queueFamilies : nullptr,
                .initialLayout         = VK_IMAGE_LAYOUT_UNDEFINED,
            };

            VkResult r = vkCreateImage( device, &imageInfo, nullptr, &hudlessImages[ i ] );
            VK_CHECKERROR( r );

            VkMemoryRequirements memReqs = {};
            vkGetImageMemoryRequirements( device, hudlessImages[ i ], &memReqs );

            hudlessMemories[ i ] = allocator->AllocDedicated( memReqs,
                                                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                              MemoryAllocator::AllocType::DEFAULT,
                                                              "DLSS-G HUD-less Image" );

            r = vkBindImageMemory( device, hudlessImages[ i ], hudlessMemories[ i ], 0 );
            VK_CHECKERROR( r );

            VkImageViewCreateInfo viewInfo = {
                .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image            = hudlessImages[ i ],
                .viewType         = VK_IMAGE_VIEW_TYPE_2D,
                .format           = backBufferFormat,
                .subresourceRange = {
                    .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel   = 0,
                    .levelCount     = 1,
                    .baseArrayLayer = 0,
                    .layerCount     = 1,
                },
            };
            r = vkCreateImageView( device, &viewInfo, nullptr, &hudlessViews[ i ] );
            VK_CHECKERROR( r );
        }

        currentHudlessIndex      = 0;
        lastCapturedHudlessIndex = 0;
    }
};

RTGL1::DLSSGFrameGeneration::DLSSGFrameGeneration() : impl( std::make_unique< Impl >() ) {}

RTGL1::DLSSGFrameGeneration::~DLSSGFrameGeneration()
{
    Shutdown();
}

bool RTGL1::DLSSGFrameGeneration::InitPreInstance( const char* pAppGuid )
{
    std::vector< std::wstring > searchDirs;
    auto addDir = [ &searchDirs ]( const std::wstring& dir ) {
        if( !dir.empty() && std::find( searchDirs.begin(), searchDirs.end(), dir ) == searchDirs.end() )
        {
            searchDirs.push_back( dir );
        }
    };

    addDir( GetCurrentDllDirPath() );
    std::wstring exeDir = GetExeDirPath();
    if( !exeDir.empty() )
    {
        addDir( exeDir );
        addDir( exeDir + L"\\rt_bin" );
    }

    std::filesystem::path interposerPath;
    for( const auto& dir : searchDirs )
    {
        std::error_code       ec;
        std::filesystem::path candidate = std::filesystem::path( dir ) / L"sl.interposer.dll";
        if( std::filesystem::exists( candidate, ec ) )
        {
            interposerPath  = std::filesystem::absolute( candidate, ec );
            impl->pluginDir = std::filesystem::absolute( std::filesystem::path( dir ), ec ).wstring();
            break;
        }
    }

    if( interposerPath.empty() )
    {
        debug::Info( "DLSS-G: sl.interposer.dll not found, Streamline DLSS-G disabled" );
        return false;
    }

    if( !sl::security::verifyEmbeddedSignature( interposerPath.c_str() ) )
    {
        debug::Warning( "DLSS-G: sl.interposer.dll signature verification failed, disabling Streamline" );
        return false;
    }

    impl->interposerModule =
        LoadLibraryExW( interposerPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH );
    if( !impl->interposerModule )
    {
        debug::Warning( "DLSS-G: failed to load sl.interposer.dll" );
        return false;
    }

    auto loadProc = [ & ]( const char* name ) -> FARPROC {
        return GetProcAddress( impl->interposerModule, name );
    };

    impl->pfnSlInit = reinterpret_cast< PFun_slInit* >( loadProc( "slInit" ) );
    impl->pfnSlShutdown = reinterpret_cast< PFun_slShutdown* >( loadProc( "slShutdown" ) );
    impl->pfnSlIsFeatureSupported =
        reinterpret_cast< PFun_slIsFeatureSupported* >( loadProc( "slIsFeatureSupported" ) );
    impl->pfnSlIsFeatureLoaded =
        reinterpret_cast< PFun_slIsFeatureLoaded* >( loadProc( "slIsFeatureLoaded" ) );
    impl->pfnSlSetFeatureLoaded =
        reinterpret_cast< PFun_slSetFeatureLoaded* >( loadProc( "slSetFeatureLoaded" ) );
    impl->pfnSlGetFeatureRequirements =
        reinterpret_cast< PFun_slGetFeatureRequirements* >( loadProc( "slGetFeatureRequirements" ) );
    impl->pfnSlSetConstants =
        reinterpret_cast< PFun_slSetConstants* >( loadProc( "slSetConstants" ) );
    impl->pfnSlSetTagForFrame =
        reinterpret_cast< PFun_slSetTagForFrame* >( loadProc( "slSetTagForFrame" ) );
    impl->pfnSlGetNewFrameToken =
        reinterpret_cast< PFun_slGetNewFrameToken* >( loadProc( "slGetNewFrameToken" ) );
    impl->pfnSlGetFeatureFunction =
        reinterpret_cast< PFun_slGetFeatureFunction* >( loadProc( "slGetFeatureFunction" ) );
    impl->pfnSlFreeResources =
        reinterpret_cast< PFun_slFreeResources* >( loadProc( "slFreeResources" ) );
    impl->pfnSlSetVulkanInfo =
        reinterpret_cast< PFun_slSetVulkanInfo* >( loadProc( "slSetVulkanInfo" ) );
    impl->pfnVkGetInstanceProcAddr =
        reinterpret_cast< PFN_vkGetInstanceProcAddr >( loadProc( "vkGetInstanceProcAddr" ) );
    impl->pfnVkGetDeviceProcAddr =
        reinterpret_cast< PFN_vkGetDeviceProcAddr >( loadProc( "vkGetDeviceProcAddr" ) );

    if( !impl->pfnSlInit || !impl->pfnSlShutdown || !impl->pfnSlIsFeatureSupported ||
        !impl->pfnSlSetFeatureLoaded || !impl->pfnSlGetFeatureRequirements ||
        !impl->pfnSlSetConstants || !impl->pfnSlSetTagForFrame || !impl->pfnSlGetNewFrameToken ||
        !impl->pfnSlGetFeatureFunction || !impl->pfnSlFreeResources || !impl->pfnSlSetVulkanInfo ||
        !impl->pfnVkGetInstanceProcAddr || !impl->pfnVkGetDeviceProcAddr )
    {
        debug::Warning( "DLSS-G: sl.interposer.dll missing required exports" );
        Shutdown();
        return false;
    }

    const sl::Feature featuresToLoad[] = { sl::kFeatureDLSS_G, sl::kFeatureReflex };
    const wchar_t*    pluginPaths[]    = { impl->pluginDir.c_str() };

    sl::Preferences pref{};
    pref.showConsole        = false;
    pref.logLevel           = sl::LogLevel::eDefault;
    pref.pathsToPlugins     = pluginPaths;
    pref.numPathsToPlugins  = 1;
    pref.pathToLogsAndData  = nullptr;
    pref.logMessageCallback = &SlLogCallback;
    pref.flags = sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging |
                 sl::PreferenceFlags::eDisableCLStateTracking |
                 sl::PreferenceFlags::eDisableDebugText;
    pref.featuresToLoad    = featuresToLoad;
    pref.numFeaturesToLoad = static_cast< uint32_t >( std::size( featuresToLoad ) );
    pref.engine            = sl::EngineType::eCustom;
    pref.engineVersion     = RG_RTGL_VERSION_API;
    pref.projectId         = pAppGuid;
    pref.renderAPI         = sl::RenderAPI::eVulkan;

    sl::Result res = impl->pfnSlInit( pref, sl::kSDKVersion );
    if( res != sl::Result::eOk )
    {
        debug::Warning( "DLSS-G: slInit failed, code {}", static_cast< int >( res ) );
        Shutdown();
        return false;
    }

    impl->slInitialized = true;

    for( sl::Feature feat : featuresToLoad )
    {
        sl::FeatureRequirements reqs{};
        if( impl->pfnSlGetFeatureRequirements( feat, reqs ) != sl::Result::eOk )
        {
            continue;
        }

        impl->extraQueues.graphics += reqs.vkNumGraphicsQueuesRequired;
        impl->extraQueues.compute += reqs.vkNumComputeQueuesRequired;
        impl->extraQueues.opticalFlow += reqs.vkNumOpticalFlowQueuesRequired;

        for( uint32_t i = 0; i < reqs.vkNumInstanceExtensions; i++ )
        {
            AddUniqueString( impl->requiredInstanceExtensions, reqs.vkInstanceExtensions[ i ] );
        }
        for( uint32_t i = 0; i < reqs.vkNumDeviceExtensions; i++ )
        {
            AddUniqueString( impl->requiredDeviceExtensions, reqs.vkDeviceExtensions[ i ] );
        }
        for( uint32_t i = 0; i < reqs.vkNumFeatures12; i++ )
        {
            AddUniqueString( impl->requiredFeatures12, reqs.vkFeatures12[ i ] );
        }
        for( uint32_t i = 0; i < reqs.vkNumFeatures13; i++ )
        {
            AddUniqueString( impl->requiredFeatures13, reqs.vkFeatures13[ i ] );
        }
        if( reqs.vkNumOpticalFlowQueuesRequired > 0 )
        {
            impl->requiresOpticalFlow = true;
        }
    }

    return true;
}

bool RTGL1::DLSSGFrameGeneration::IsLoaded() const
{
    return impl && impl->slInitialized;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredInstanceExtensions() const
{
    return impl->requiredInstanceExtensions;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredDeviceExtensions() const
{
    return impl->requiredDeviceExtensions;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredFeatures12() const
{
    return impl->requiredFeatures12;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredFeatures13() const
{
    return impl->requiredFeatures13;
}

bool RTGL1::DLSSGFrameGeneration::RequiresOpticalFlowFeature() const
{
    return impl && impl->requiresOpticalFlow;
}

RTGL1::ExtraQueueRequests RTGL1::DLSSGFrameGeneration::GetExtraQueueRequests() const
{
    return impl ? impl->extraQueues : ExtraQueueRequests{};
}

bool RTGL1::DLSSGFrameGeneration::InitDevice( VkInstance                         instance,
                                              VkPhysicalDevice                   physDevice,
                                              VkDevice                           device,
                                              const Queues&                      queues,
                                              std::shared_ptr< MemoryAllocator > allocator,
                                              VkFormat                           backBufferFormat )
{
    if( !impl->slInitialized )
    {
        return false;
    }

    impl->device              = device;
    impl->allocator           = std::move( allocator );
    impl->backBufferFormat    = backBufferFormat;
    impl->graphicsQueueFamily = queues.GetIndexGraphics();
    impl->computeQueueFamily  = queues.GetIndexCompute();

    sl::VulkanInfo vkInfo{};
    vkInfo.device                   = device;
    vkInfo.instance                 = instance;
    vkInfo.physicalDevice           = physDevice;
    vkInfo.graphicsQueueFamily      = queues.GetSlGraphicsQueueFamily();
    vkInfo.graphicsQueueIndex       = queues.GetSlGraphicsQueueIndex();
    vkInfo.computeQueueFamily       = queues.GetSlComputeQueueFamily();
    vkInfo.computeQueueIndex        = queues.GetSlComputeQueueIndex();
    vkInfo.opticalFlowQueueFamily   = queues.GetSlOpticalFlowQueueFamily();
    vkInfo.opticalFlowQueueIndex    = queues.GetSlOpticalFlowQueueIndex();
    vkInfo.useNativeOpticalFlowMode = queues.HasSlOpticalFlowQueue();

    sl::Result res = impl->pfnSlSetVulkanInfo( vkInfo );
    if( res != sl::Result::eOk )
    {
        debug::Warning( "DLSS-G: slSetVulkanInfo failed, code {}", static_cast< int >( res ) );
        Shutdown();
        return false;
    }

    impl->pfnCreateWin32Surface = reinterpret_cast< PFN_vkCreateWin32SurfaceKHR >(
        impl->pfnVkGetInstanceProcAddr( instance, "vkCreateWin32SurfaceKHR" ) );
    impl->pfnDestroySurface = reinterpret_cast< PFN_vkDestroySurfaceKHR >(
        impl->pfnVkGetInstanceProcAddr( instance, "vkDestroySurfaceKHR" ) );
    impl->pfnCreateSwapchain = reinterpret_cast< PFN_vkCreateSwapchainKHR >(
        impl->pfnVkGetDeviceProcAddr( device, "vkCreateSwapchainKHR" ) );
    impl->pfnDestroySwapchain = reinterpret_cast< PFN_vkDestroySwapchainKHR >(
        impl->pfnVkGetDeviceProcAddr( device, "vkDestroySwapchainKHR" ) );
    impl->pfnGetSwapchainImages = reinterpret_cast< PFN_vkGetSwapchainImagesKHR >(
        impl->pfnVkGetDeviceProcAddr( device, "vkGetSwapchainImagesKHR" ) );
    impl->pfnAcquireNextImage = reinterpret_cast< PFN_vkAcquireNextImageKHR >(
        impl->pfnVkGetDeviceProcAddr( device, "vkAcquireNextImageKHR" ) );
    impl->pfnQueuePresent = reinterpret_cast< PFN_vkQueuePresentKHR >(
        impl->pfnVkGetDeviceProcAddr( device, "vkQueuePresentKHR" ) );
    impl->pfnDeviceWaitIdle = reinterpret_cast< PFN_vkDeviceWaitIdle >(
        impl->pfnVkGetDeviceProcAddr( device, "vkDeviceWaitIdle" ) );

    if( !impl->pfnCreateWin32Surface || !impl->pfnDestroySurface || !impl->pfnCreateSwapchain ||
        !impl->pfnDestroySwapchain || !impl->pfnGetSwapchainImages || !impl->pfnAcquireNextImage ||
        !impl->pfnQueuePresent || !impl->pfnDeviceWaitIdle )
    {
        debug::Warning( "DLSS-G: failed to resolve Streamline Vulkan proxy functions" );
        Shutdown();
        return false;
    }

    sl::AdapterInfo adapterInfo{};
    adapterInfo.vkPhysicalDevice = physDevice;

    impl->reflexSupported =
        impl->pfnSlIsFeatureSupported( sl::kFeatureReflex, adapterInfo ) == sl::Result::eOk;

    sl::Result dlssgSupportRes =
        impl->pfnSlIsFeatureSupported( sl::kFeatureDLSS_G, adapterInfo );
    if( dlssgSupportRes != sl::Result::eOk )
    {
        debug::Info( "DLSS-G: not supported on this adapter (code {}), shutting down Streamline",
                     static_cast< int >( dlssgSupportRes ) );
        Shutdown();
        return false;
    }

    if( !impl->ResolveFeatureFunctions() )
    {
        debug::Warning( "DLSS-G: failed to resolve Streamline feature functions, shutting down Streamline" );
        Shutdown();
        return false;
    }

    sl::DLSSGState state{};
    if( impl->pfnDlssgGetState( sl::ViewportHandle( Impl::VIEWPORT_ID ), state, nullptr ) ==
            sl::Result::eOk &&
        state.numFramesToGenerateMax > 0 )
    {
        impl->maxGeneratedFrames = state.numFramesToGenerateMax;
    }
    else
    {
        impl->maxGeneratedFrames = 1;
    }

    impl->dlssgSupported    = true;
    impl->deviceInitialized = true;

    impl->pfnSlSetFeatureLoaded( sl::kFeatureDLSS_G, false );
    impl->dlssgLoaded = false;

    debug::Info( "DLSS-G: Streamline initialized, max generated frames = {} ({}x)",
                 impl->maxGeneratedFrames,
                 impl->maxGeneratedFrames + 1 );
    return true;
}

void RTGL1::DLSSGFrameGeneration::SetBackBufferFormat( VkFormat backBufferFormat )
{
    if( impl )
    {
        impl->backBufferFormat = backBufferFormat;
    }
}

VkSurfaceKHR RTGL1::DLSSGFrameGeneration::CreateWin32Surface( VkInstance instance,
                                                              void*      hinstance,
                                                              void*      hwnd )
{
    if( !impl->deviceInitialized || !impl->pfnCreateWin32Surface )
    {
        return VK_NULL_HANDLE;
    }

    VkWin32SurfaceCreateInfoKHR win32Info = {
        .sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
        .hinstance = static_cast< HINSTANCE >( hinstance ),
        .hwnd      = static_cast< HWND >( hwnd ),
    };

    VkSurfaceKHR surf = VK_NULL_HANDLE;
    VkResult     r    = impl->pfnCreateWin32Surface( instance, &win32Info, nullptr, &surf );
    VK_CHECKERROR( r );

    impl->ownsSurface = ( surf != VK_NULL_HANDLE );
    return surf;
}

void RTGL1::DLSSGFrameGeneration::DestroySurface( VkInstance instance, VkSurfaceKHR surface )
{
    if( surface == VK_NULL_HANDLE )
    {
        return;
    }
    if( impl->ownsSurface && impl->pfnDestroySurface )
    {
        impl->pfnDestroySurface( instance, surface, nullptr );
        impl->ownsSurface = false;
    }
    else
    {
        vkDestroySurfaceKHR( instance, surface, nullptr );
    }
}

bool RTGL1::DLSSGFrameGeneration::OwnsSurface() const
{
    return impl && impl->ownsSurface;
}

void RTGL1::DLSSGFrameGeneration::Shutdown()
{
    if( !impl )
    {
        return;
    }

    impl->DestroyHudlessImages();

    if( impl->slInitialized && impl->pfnSlShutdown )
    {
        impl->pfnSlShutdown();
    }

    impl->slInitialized      = false;
    impl->deviceInitialized  = false;
    impl->dlssgSupported     = false;
    impl->reflexSupported    = false;
    impl->dlssgLoaded        = false;
    impl->swapchainActive    = false;
    impl->reflexActive       = false;
    impl->currentFrameToken  = nullptr;
    impl->pfnDlssgSetOptions = nullptr;
    impl->pfnDlssgGetState   = nullptr;
    impl->pfnReflexSetOptions = nullptr;
    impl->pfnReflexSleep     = nullptr;
    impl->pfnPclSetMarker    = nullptr;
    impl->allocator.reset();
    impl->device = VK_NULL_HANDLE;

    if( impl->interposerModule )
    {
        FreeLibrary( impl->interposerModule );
        impl->interposerModule = nullptr;
    }
}

bool RTGL1::DLSSGFrameGeneration::IsAvailable() const
{
    return impl && impl->deviceInitialized && impl->dlssgSupported && !impl->swapchainCreateFailed;
}

uint32_t RTGL1::DLSSGFrameGeneration::GetMaxGeneratedFrames() const
{
    return IsAvailable() ? impl->maxGeneratedFrames : 0;
}

RTGL1::IFrameGeneratorSwapchain* RTGL1::DLSSGFrameGeneration::GetSwapchainHooks()
{
    return IsAvailable() ? this : nullptr;
}

bool RTGL1::DLSSGFrameGeneration::IsActive() const
{
    return impl && impl->swapchainActive;
}

VkImageLayout RTGL1::DLSSGFrameGeneration::GetPresentImageLayout() const
{
    return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
}

VkAccessFlags RTGL1::DLSSGFrameGeneration::GetPresentImageAccessMask() const
{
    return 0;
}

VkPipelineStageFlags2 RTGL1::DLSSGFrameGeneration::GetPresentImageStageMask() const
{
    return VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
}

void RTGL1::DLSSGFrameGeneration::OnFramebuffersSizeChange( const ResolutionState& resolutionState )
{
    if( !IsAvailable() || !IsActive() || resolutionState.upscaledWidth == 0 ||
        resolutionState.upscaledHeight == 0 )
    {
        return;
    }

    if( impl->lastDisplayWidth == resolutionState.upscaledWidth &&
        impl->lastDisplayHeight == resolutionState.upscaledHeight &&
        impl->hudlessImages[ 0 ] != VK_NULL_HANDLE )
    {
        return;
    }

    if( impl->pfnDeviceWaitIdle )
    {
        impl->pfnDeviceWaitIdle( impl->device );
    }
    else if( impl->device != VK_NULL_HANDLE )
    {
        vkDeviceWaitIdle( impl->device );
    }

    impl->CreateHudlessImages( resolutionState.upscaledWidth, resolutionState.upscaledHeight );
    impl->lastDisplayWidth  = resolutionState.upscaledWidth;
    impl->lastDisplayHeight = resolutionState.upscaledHeight;
    impl->hasPrevCamera     = false;
}

VkResult RTGL1::DLSSGFrameGeneration::CreateSwapchain( const VkSwapchainCreateInfoKHR& createInfo,
                                                       VkSwapchainKHR*                 outSwapchain )
{
    if( !IsAvailable() || !impl->pfnCreateSwapchain )
    {
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    if( !impl->dlssgLoaded )
    {
        if( impl->pfnSlSetFeatureLoaded( sl::kFeatureDLSS_G, true ) != sl::Result::eOk )
        {
            debug::Warning( "DLSS-G: failed to load kFeatureDLSS_G" );
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        impl->dlssgLoaded = true;
        if( !impl->ResolveFeatureFunctions() )
        {
            impl->pfnSlSetFeatureLoaded( sl::kFeatureDLSS_G, false );
            impl->dlssgLoaded = false;
            return VK_ERROR_INITIALIZATION_FAILED;
        }
    }

    impl->backBufferFormat = createInfo.imageFormat;
    if( impl->lastDisplayWidth != createInfo.imageExtent.width ||
        impl->lastDisplayHeight != createInfo.imageExtent.height ||
        impl->hudlessImages[ 0 ] == VK_NULL_HANDLE )
    {
        impl->CreateHudlessImages( createInfo.imageExtent.width, createInfo.imageExtent.height );
        impl->lastDisplayWidth  = createInfo.imageExtent.width;
        impl->lastDisplayHeight = createInfo.imageExtent.height;
    }

    VkSwapchainCreateInfoKHR ci = createInfo;
    ci.oldSwapchain             = VK_NULL_HANDLE;

    VkResult r = impl->pfnCreateSwapchain( impl->device, &ci, nullptr, outSwapchain );
    if( r != VK_SUCCESS )
    {
        debug::Warning( "DLSS-G: vkCreateSwapchainKHR proxy failed, code {}", static_cast< int >( r ) );
        impl->swapchainActive       = false;
        impl->swapchainCreateFailed = true;
        return r;
    }

    impl->swapchainActive = true;
    impl->hasPrevCamera   = false;

    sl::DLSSGState state{};
    if( impl->pfnDlssgGetState &&
        impl->pfnDlssgGetState( sl::ViewportHandle( Impl::VIEWPORT_ID ), state, nullptr ) ==
            sl::Result::eOk &&
        state.numFramesToGenerateMax > 0 )
    {
        impl->maxGeneratedFrames = state.numFramesToGenerateMax;
    }

    return VK_SUCCESS;
}

void RTGL1::DLSSGFrameGeneration::DestroySwapchain( VkSwapchainKHR swapchain, bool isRecreating )
{
    if( !impl->deviceInitialized || swapchain == VK_NULL_HANDLE )
    {
        return;
    }

    if( impl->dlssgLoaded && impl->pfnDlssgSetOptions )
    {
        sl::DLSSGOptions opts{};
        opts.mode  = sl::DLSSGMode::eOff;
        opts.flags = isRecreating ? sl::DLSSGFlags::eRetainResourcesWhenOff : sl::DLSSGFlags{};
        impl->pfnDlssgSetOptions( sl::ViewportHandle( Impl::VIEWPORT_ID ), opts );
    }

    if( impl->pfnDeviceWaitIdle )
    {
        impl->pfnDeviceWaitIdle( impl->device );
    }

    if( impl->pfnDestroySwapchain )
    {
        impl->pfnDestroySwapchain( impl->device, swapchain, nullptr );
    }

    impl->swapchainActive   = false;
    impl->currentFrameToken = nullptr;
    impl->hasPrevCamera     = false;

    if( !isRecreating )
    {
        impl->SetReflexMode( false );
        if( impl->dlssgLoaded )
        {
            impl->pfnSlFreeResources( sl::kFeatureDLSS_G, sl::ViewportHandle( Impl::VIEWPORT_ID ) );
            impl->pfnSlSetFeatureLoaded( sl::kFeatureDLSS_G, false );
            impl->dlssgLoaded = false;
        }
        impl->DestroyHudlessImages();
        impl->lastDisplayWidth  = 0;
        impl->lastDisplayHeight = 0;
    }
}

VkResult RTGL1::DLSSGFrameGeneration::AcquireNextImage( VkDevice       device_,
                                                        VkSwapchainKHR swapchain,
                                                        uint64_t       timeout,
                                                        VkSemaphore    semaphore,
                                                        uint32_t*      outImageIndex )
{
    return impl->pfnAcquireNextImage(
        device_, swapchain, timeout, semaphore, VK_NULL_HANDLE, outImageIndex );
}

VkResult RTGL1::DLSSGFrameGeneration::QueuePresent( VkQueue                 queue,
                                                    const VkPresentInfoKHR& presentInfo )
{
    if( impl->currentFrameToken && impl->pfnPclSetMarker )
    {
        impl->pfnPclSetMarker( sl::PCLMarker::ePresentStart, *impl->currentFrameToken );
    }

    VkResult r = impl->pfnQueuePresent( queue, &presentInfo );

    if( impl->currentFrameToken && impl->pfnPclSetMarker )
    {
        impl->pfnPclSetMarker( sl::PCLMarker::ePresentEnd, *impl->currentFrameToken );
    }

    return r;
}

VkResult RTGL1::DLSSGFrameGeneration::GetSwapchainImages( VkDevice       device_,
                                                          VkSwapchainKHR swapchain,
                                                          uint32_t*      pCount,
                                                          VkImage*       pImages )
{
    return impl->pfnGetSwapchainImages( device_, swapchain, pCount, pImages );
}

void RTGL1::DLSSGFrameGeneration::WaitForPresents()
{
    if( impl->swapchainActive && impl->pfnDeviceWaitIdle )
    {
        impl->pfnDeviceWaitIdle( impl->device );
    }
}

VkResult RTGL1::DLSSGFrameGeneration::DeviceWaitIdle( VkDevice device_ )
{
    if( impl->deviceInitialized && impl->pfnDeviceWaitIdle )
    {
        return impl->pfnDeviceWaitIdle( device_ );
    }
    return vkDeviceWaitIdle( device_ );
}

void RTGL1::DLSSGFrameGeneration::OnFrameBegin( uint32_t frameId )
{
    if( !impl->swapchainActive )
    {
        return;
    }

    impl->EnsureFrameToken( frameId );
    impl->SetReflexMode( true );

    if( impl->currentFrameToken )
    {
        if( impl->pfnReflexSleep )
        {
            impl->pfnReflexSleep( *impl->currentFrameToken );
        }
        if( impl->pfnPclSetMarker )
        {
            impl->pfnPclSetMarker( sl::PCLMarker::eSimulationStart, *impl->currentFrameToken );
        }
    }
}

void RTGL1::DLSSGFrameGeneration::OnBeforeSubmit( uint32_t frameId )
{
    if( !impl->swapchainActive )
    {
        return;
    }

    impl->EnsureFrameToken( frameId );
    if( impl->currentFrameToken && impl->pfnPclSetMarker )
    {
        impl->pfnPclSetMarker( sl::PCLMarker::eSimulationEnd, *impl->currentFrameToken );
        impl->pfnPclSetMarker( sl::PCLMarker::eRenderSubmitStart, *impl->currentFrameToken );
    }
}

void RTGL1::DLSSGFrameGeneration::OnAfterSubmit( uint32_t frameId )
{
    if( !impl->swapchainActive )
    {
        return;
    }

    impl->EnsureFrameToken( frameId );
    if( impl->currentFrameToken && impl->pfnPclSetMarker )
    {
        impl->pfnPclSetMarker( sl::PCLMarker::eRenderSubmitEnd, *impl->currentFrameToken );
    }
}

void RTGL1::DLSSGFrameGeneration::PrepareFrame(
    VkCommandBuffer                        cmd,
    uint32_t                               frameIndex,
    const std::shared_ptr< Framebuffers >& framebuffers,
    const RenderResolutionHelper&          renderResolution,
    RgFloat2D                              jitterOffset,
    double                                 timeDelta,
    float                                  nearPlane,
    float                                  farPlane,
    float                                  fovVerticalRad,
    bool                                   resetAccumulation,
    const float*                           pView,
    const float*                           pProjection,
    const float*                           pInvView,
    uint32_t                               frameId )
{
    ( void )timeDelta;
    ( void )pView;

    if( !impl->swapchainActive || !impl->dlssgLoaded )
    {
        return;
    }

    impl->EnsureFrameToken( frameId );
    if( !impl->currentFrameToken )
    {
        return;
    }

    const ResolutionState& rsState = renderResolution.GetResolutionState();
    const bool             isReset = resetAccumulation || !impl->hasPrevCamera;

    sl::Constants consts{};
    if( pProjection != nullptr && pInvView != nullptr )
    {
        sl::float4x4 curCameraToWorld{};
        sl::float4x4 curViewToClip{};
        std::memcpy( &curCameraToWorld[ 0 ].x, pInvView, sizeof( float ) * 16 );
        std::memcpy( &curViewToClip[ 0 ].x, pProjection, sizeof( float ) * 16 );

        consts.cameraViewToClip = curViewToClip;
        sl::matrixFullInvert( consts.clipToCameraView, consts.cameraViewToClip );

        if( !isReset )
        {
            sl::float4x4 viewToPrevView{};
            sl::calcCameraToPrevCamera( viewToPrevView, curCameraToWorld, impl->prevCameraToWorld );

            sl::float4x4 clipToPrevView{};
            sl::matrixMul( clipToPrevView, consts.clipToCameraView, viewToPrevView );
            sl::matrixMul( consts.clipToPrevClip, clipToPrevView, impl->prevCameraViewToClip );
            sl::matrixFullInvert( consts.prevClipToClip, consts.clipToPrevClip );
        }
        else
        {
            sl::float4x4 identity = {
                sl::float4( 1.0f, 0.0f, 0.0f, 0.0f ),
                sl::float4( 0.0f, 1.0f, 0.0f, 0.0f ),
                sl::float4( 0.0f, 0.0f, 1.0f, 0.0f ),
                sl::float4( 0.0f, 0.0f, 0.0f, 1.0f ),
            };
            consts.clipToPrevClip = identity;
            consts.prevClipToClip = identity;
        }

        consts.cameraRight = sl::float3( pInvView[ 0 ], pInvView[ 1 ], pInvView[ 2 ] );
        consts.cameraUp    = sl::float3( pInvView[ 4 ], pInvView[ 5 ], pInvView[ 6 ] );
        consts.cameraFwd   = sl::float3( -pInvView[ 8 ], -pInvView[ 9 ], -pInvView[ 10 ] );
        consts.cameraPos   = sl::float3( pInvView[ 12 ], pInvView[ 13 ], pInvView[ 14 ] );

        impl->prevCameraToWorld    = curCameraToWorld;
        impl->prevCameraViewToClip = curViewToClip;
        impl->hasPrevCamera        = true;
    }

    consts.jitterOffset           = sl::float2( -jitterOffset.data[ 0 ], -jitterOffset.data[ 1 ] );
    consts.mvecScale              = sl::float2( 1.0f, 1.0f );
    consts.cameraNear             = nearPlane;
    consts.cameraFar              = farPlane;
    consts.cameraFOV              = fovVerticalRad;
    consts.cameraAspectRatio      = rsState.upscaledHeight > 0
                                        ? ( float( rsState.upscaledWidth ) / float( rsState.upscaledHeight ) )
                                        : 1.0f;
    consts.depthInverted          = sl::Boolean::eFalse;
    consts.cameraMotionIncluded   = sl::Boolean::eTrue;
    consts.motionVectors3D        = sl::Boolean::eFalse;
    consts.reset                  = isReset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    consts.orthographicProjection = sl::Boolean::eFalse;
    consts.motionVectorsDilated   = sl::Boolean::eFalse;
    consts.motionVectorsJittered  = sl::Boolean::eFalse;

    impl->pfnSlSetConstants(
        consts, *impl->currentFrameToken, sl::ViewportHandle( Impl::VIEWPORT_ID ) );

    using FI = FramebufferImageIndex;
    FI rs[]  = { FI::FB_IMAGE_INDEX_DEPTH_NDC, FI::FB_IMAGE_INDEX_MOTION_DLSS };
    framebuffers->BarrierMultiple( cmd, frameIndex, rs, Framebuffers::BarrierType::Storage );

    auto [ depthImage, depthView, depthFormat, depthSz ] = framebuffers->GetImageHandles(
        FI::FB_IMAGE_INDEX_DEPTH_NDC, frameIndex, rsState );
    auto [ motionImage, motionView, motionFormat, motionSz ] = framebuffers->GetImageHandles(
        FI::FB_IMAGE_INDEX_MOTION_DLSS, frameIndex, rsState );

    impl->lastRenderWidth  = rsState.renderWidth;
    impl->lastRenderHeight = rsState.renderHeight;
    impl->lastDepthFormat  = depthFormat;
    impl->lastMotionFormat = motionFormat;

    sl::Resource depthRes( sl::ResourceType::eTex2d,
                           depthImage,
                           nullptr,
                           depthView,
                           static_cast< uint32_t >( VK_IMAGE_LAYOUT_GENERAL ) );
    depthRes.width        = depthSz.width;
    depthRes.height       = depthSz.height;
    depthRes.nativeFormat = static_cast< uint32_t >( depthFormat );
    depthRes.mipLevels    = 1;
    depthRes.arrayLayers  = 1;
    depthRes.usage        = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                            VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    sl::Resource motionRes( sl::ResourceType::eTex2d,
                            motionImage,
                            nullptr,
                            motionView,
                            static_cast< uint32_t >( VK_IMAGE_LAYOUT_GENERAL ) );
    motionRes.width        = motionSz.width;
    motionRes.height       = motionSz.height;
    motionRes.nativeFormat = static_cast< uint32_t >( motionFormat );
    motionRes.mipLevels    = 1;
    motionRes.arrayLayers  = 1;
    motionRes.usage        = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    sl::Extent renderExtent{ 0, 0, rsState.renderWidth, rsState.renderHeight };

    sl::ResourceTag tags[] = {
        sl::ResourceTag(
            &depthRes, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &renderExtent ),
        sl::ResourceTag( &motionRes,
                         sl::kBufferTypeMotionVectors,
                         sl::ResourceLifecycle::eOnlyValidNow,
                         &renderExtent ),
    };

    impl->pfnSlSetTagForFrame( *impl->currentFrameToken,
                               sl::ViewportHandle( Impl::VIEWPORT_ID ),
                               tags,
                               static_cast< uint32_t >( std::size( tags ) ),
                               static_cast< sl::CommandBuffer* >( cmd ) );
}

void RTGL1::DLSSGFrameGeneration::CaptureHudless( VkCommandBuffer cmd,
                                                  uint32_t        frameIndex,
                                                  VkImage         srcImage,
                                                  uint32_t        width,
                                                  uint32_t        height )
{
    ( void )frameIndex;

    const uint32_t imgIdx = impl->currentHudlessIndex;
    if( impl->hudlessImages[ imgIdx ] == VK_NULL_HANDLE )
    {
        return;
    }

    impl->lastCapturedHudlessIndex = imgIdx;
    impl->currentHudlessIndex      = ( imgIdx + 1 ) % Impl::HUDLESS_IMAGE_COUNT;

    VkImageMemoryBarrier2 barriers[ 2 ] = {};

    barriers[ 0 ] = {
        .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
        .srcAccessMask = VK_ACCESS_2_NONE,
        .dstStageMask  = VK_PIPELINE_STAGE_2_BLIT_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image         = impl->hudlessImages[ imgIdx ],
        .subresourceRange = {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        },
    };

    barriers[ 1 ] = {
        .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT |
                         VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_2_BLIT_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
        .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .image         = srcImage,
        .subresourceRange = {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        },
    };

    VkDependencyInfo dep = {
        .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 2,
        .pImageMemoryBarriers    = barriers,
    };
    svkCmdPipelineBarrier2KHR( cmd, &dep );

    VkImageBlit blitRegion = {
        .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .srcOffsets     = { { 0, 0, 0 }, { int32_t( width ), int32_t( height ), 1 } },
        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .dstOffsets     = { { 0, 0, 0 }, { int32_t( width ), int32_t( height ), 1 } },
    };
    vkCmdBlitImage( cmd,
                    srcImage,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    impl->hudlessImages[ imgIdx ],
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1,
                    &blitRegion,
                    VK_FILTER_NEAREST );

    barriers[ 0 ].srcStageMask  = VK_PIPELINE_STAGE_2_BLIT_BIT;
    barriers[ 0 ].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barriers[ 0 ].dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barriers[ 0 ].dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    barriers[ 0 ].oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[ 0 ].newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    barriers[ 1 ].srcStageMask  = VK_PIPELINE_STAGE_2_BLIT_BIT;
    barriers[ 1 ].srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    barriers[ 1 ].dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barriers[ 1 ].dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
                                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barriers[ 1 ].oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[ 1 ].newLayout     = VK_IMAGE_LAYOUT_GENERAL;

    svkCmdPipelineBarrier2KHR( cmd, &dep );
}

void RTGL1::DLSSGFrameGeneration::ConfigureFrame( VkSwapchainKHR swapchain,
                                                  uint32_t       frameIndex,
                                                  uint32_t       width,
                                                  uint32_t       height,
                                                  uint32_t       frameId,
                                                  bool           frameGenEnabled,
                                                  uint32_t       numFramesToGenerate,
                                                  bool           hudlessValid )
{
    ( void )swapchain;
    ( void )frameIndex;

    if( !impl->swapchainActive || !impl->dlssgLoaded || !impl->pfnDlssgSetOptions )
    {
        return;
    }

    impl->EnsureFrameToken( frameId );
    if( !impl->currentFrameToken )
    {
        return;
    }

    const sl::ViewportHandle vp( Impl::VIEWPORT_ID );

    if( frameGenEnabled && hudlessValid &&
        impl->hudlessImages[ impl->lastCapturedHudlessIndex ] != VK_NULL_HANDLE )
    {
        const uint32_t idx = impl->lastCapturedHudlessIndex;
        sl::Resource   hudlessRes( sl::ResourceType::eTex2d,
                                   impl->hudlessImages[ idx ],
                                   impl->hudlessMemories[ idx ],
                                   impl->hudlessViews[ idx ],
                                   static_cast< uint32_t >( VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) );
        hudlessRes.width        = width;
        hudlessRes.height       = height;
        hudlessRes.nativeFormat = static_cast< uint32_t >( impl->backBufferFormat );
        hudlessRes.mipLevels    = 1;
        hudlessRes.arrayLayers  = 1;
        hudlessRes.usage        = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

        sl::Extent      fullExtent{ 0, 0, width, height };
        sl::ResourceTag hudlessTag( &hudlessRes,
                                    sl::kBufferTypeHUDLessColor,
                                    sl::ResourceLifecycle::eValidUntilPresent,
                                    &fullExtent );
        impl->pfnSlSetTagForFrame( *impl->currentFrameToken, vp, &hudlessTag, 1, nullptr );
    }
    else
    {
        sl::ResourceTag nullHudless(
            nullptr, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent );
        impl->pfnSlSetTagForFrame( *impl->currentFrameToken, vp, &nullHudless, 1, nullptr );
    }

    if( !frameGenEnabled )
    {
        sl::ResourceTag nullTags[] = {
            sl::ResourceTag( nullptr, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow ),
            sl::ResourceTag(
                nullptr, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow ),
        };
        impl->pfnSlSetTagForFrame(
            *impl->currentFrameToken, vp, nullTags, static_cast< uint32_t >( std::size( nullTags ) ), nullptr );
    }

    sl::DLSSGOptions opts{};
    opts.mode = frameGenEnabled ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    opts.numFramesToGenerate =
        std::clamp( numFramesToGenerate, 1u, std::max( 1u, impl->maxGeneratedFrames ) );
    opts.flags               = sl::DLSSGFlags::eRetainResourcesWhenOff;
    opts.mvecDepthWidth      = impl->lastRenderWidth;
    opts.mvecDepthHeight     = impl->lastRenderHeight;
    opts.colorWidth          = width;
    opts.colorHeight         = height;
    opts.colorBufferFormat   = static_cast< uint32_t >( impl->backBufferFormat );
    opts.mvecBufferFormat    = static_cast< uint32_t >( impl->lastMotionFormat );
    opts.depthBufferFormat   = static_cast< uint32_t >( impl->lastDepthFormat );
    opts.hudLessBufferFormat = static_cast< uint32_t >( impl->backBufferFormat );

    sl::Result r = impl->pfnDlssgSetOptions( vp, opts );
    if( r != sl::Result::eOk )
    {
        debug::Warning( "DLSS-G: slDLSSGSetOptions failed, code {}", static_cast< int >( r ) );
    }
}

#else

struct RTGL1::DLSSGFrameGeneration::Impl
{
    std::vector< std::string > empty;
};

RTGL1::DLSSGFrameGeneration::DLSSGFrameGeneration() : impl( std::make_unique< Impl >() ) {}

RTGL1::DLSSGFrameGeneration::~DLSSGFrameGeneration() = default;

bool RTGL1::DLSSGFrameGeneration::InitPreInstance( const char* )
{
    return false;
}

bool RTGL1::DLSSGFrameGeneration::IsLoaded() const
{
    return false;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredInstanceExtensions() const
{
    return impl->empty;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredDeviceExtensions() const
{
    return impl->empty;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredFeatures12() const
{
    return impl->empty;
}

const std::vector< std::string >& RTGL1::DLSSGFrameGeneration::GetRequiredFeatures13() const
{
    return impl->empty;
}

bool RTGL1::DLSSGFrameGeneration::RequiresOpticalFlowFeature() const
{
    return false;
}

RTGL1::ExtraQueueRequests RTGL1::DLSSGFrameGeneration::GetExtraQueueRequests() const
{
    return {};
}

bool RTGL1::DLSSGFrameGeneration::InitDevice( VkInstance,
                                              VkPhysicalDevice,
                                              VkDevice,
                                              const Queues&,
                                              std::shared_ptr< MemoryAllocator >,
                                              VkFormat )
{
    return false;
}

void RTGL1::DLSSGFrameGeneration::SetBackBufferFormat( VkFormat ) {}

VkSurfaceKHR RTGL1::DLSSGFrameGeneration::CreateWin32Surface( VkInstance, void*, void* )
{
    return VK_NULL_HANDLE;
}

void RTGL1::DLSSGFrameGeneration::DestroySurface( VkInstance instance, VkSurfaceKHR surface )
{
    if( surface != VK_NULL_HANDLE )
    {
        vkDestroySurfaceKHR( instance, surface, nullptr );
    }
}

bool RTGL1::DLSSGFrameGeneration::OwnsSurface() const
{
    return false;
}

void RTGL1::DLSSGFrameGeneration::Shutdown() {}

bool RTGL1::DLSSGFrameGeneration::IsAvailable() const
{
    return false;
}

uint32_t RTGL1::DLSSGFrameGeneration::GetMaxGeneratedFrames() const
{
    return 0;
}

RTGL1::IFrameGeneratorSwapchain* RTGL1::DLSSGFrameGeneration::GetSwapchainHooks()
{
    return nullptr;
}

bool RTGL1::DLSSGFrameGeneration::IsActive() const
{
    return false;
}

VkImageLayout RTGL1::DLSSGFrameGeneration::GetPresentImageLayout() const
{
    return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
}

VkAccessFlags RTGL1::DLSSGFrameGeneration::GetPresentImageAccessMask() const
{
    return 0;
}

VkPipelineStageFlags2 RTGL1::DLSSGFrameGeneration::GetPresentImageStageMask() const
{
    return VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
}

void RTGL1::DLSSGFrameGeneration::OnFramebuffersSizeChange( const ResolutionState& ) {}

void RTGL1::DLSSGFrameGeneration::OnFrameBegin( uint32_t ) {}

void RTGL1::DLSSGFrameGeneration::OnBeforeSubmit( uint32_t ) {}

void RTGL1::DLSSGFrameGeneration::OnAfterSubmit( uint32_t ) {}

void RTGL1::DLSSGFrameGeneration::PrepareFrame( VkCommandBuffer,
                                                uint32_t,
                                                const std::shared_ptr< Framebuffers >&,
                                                const RenderResolutionHelper&,
                                                RgFloat2D,
                                                double,
                                                float,
                                                float,
                                                float,
                                                bool,
                                                const float*,
                                                const float*,
                                                const float*,
                                                uint32_t )
{
}

void RTGL1::DLSSGFrameGeneration::CaptureHudless( VkCommandBuffer,
                                                  uint32_t,
                                                  VkImage,
                                                  uint32_t,
                                                  uint32_t )
{
}

void RTGL1::DLSSGFrameGeneration::ConfigureFrame( VkSwapchainKHR,
                                                  uint32_t,
                                                  uint32_t,
                                                  uint32_t,
                                                  uint32_t,
                                                  bool,
                                                  uint32_t,
                                                  bool )
{
}

VkResult RTGL1::DLSSGFrameGeneration::CreateSwapchain( const VkSwapchainCreateInfoKHR&,
                                                       VkSwapchainKHR* )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

void RTGL1::DLSSGFrameGeneration::DestroySwapchain( VkSwapchainKHR, bool ) {}

VkResult RTGL1::DLSSGFrameGeneration::AcquireNextImage( VkDevice,
                                                        VkSwapchainKHR,
                                                        uint64_t,
                                                        VkSemaphore,
                                                        uint32_t* )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult RTGL1::DLSSGFrameGeneration::QueuePresent( VkQueue, const VkPresentInfoKHR& )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult RTGL1::DLSSGFrameGeneration::GetSwapchainImages( VkDevice,
                                                          VkSwapchainKHR,
                                                          uint32_t*,
                                                          VkImage* )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

void RTGL1::DLSSGFrameGeneration::WaitForPresents() {}

VkResult RTGL1::DLSSGFrameGeneration::DeviceWaitIdle( VkDevice device )
{
    return vkDeviceWaitIdle( device );
}

#endif
