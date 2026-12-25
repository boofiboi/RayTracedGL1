#include "FSR3FrameGeneration.h"

#ifdef RG_USE_AMD_FSR3

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
    #include <ffx_api.h>
    #include <ffx_api_loader.h>
    #include <ffx_framegeneration.h>
    #include <vk/ffx_api_vk.h>
    #include <vk/ffx_api_framegeneration_vk.h>

    #include "FfxLoaderVK.h"
#else
    #include <ffx_api/ffx_api.h>
    #include <ffx_api/ffx_framegeneration.h>
    #include <ffx_api/vk/ffx_api_vk.h>
#endif

#include "MemoryAllocator.h"
#include "Queues.h"
#include "RenderResolutionHelper.h"
#include "RgException.h"

namespace
{
std::mutex g_ffxAliasedSubmitMutex;
VkQueue    g_ffxAliasedGameQueue    = VK_NULL_HANDLE;
VkQueue    g_ffxAliasedComputeQueue = VK_NULL_HANDLE;
VkQueue    g_ffxAliasedPresentQueue = VK_NULL_HANDLE;
VkQueue    g_ffxAliasedAcquireQueue = VK_NULL_HANDLE;

VkResult SubmitAliasedGameQueue( uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence )
{
    std::lock_guard< std::mutex > lock( g_ffxAliasedSubmitMutex );
    return vkQueueSubmit( g_ffxAliasedGameQueue, submitCount, pSubmits, fence );
}

VkResult SubmitAliasedComputeQueue( uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence )
{
    std::lock_guard< std::mutex > lock( g_ffxAliasedSubmitMutex );
    return vkQueueSubmit( g_ffxAliasedComputeQueue, submitCount, pSubmits, fence );
}

VkResult SubmitAliasedPresentQueue( uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence )
{
    std::lock_guard< std::mutex > lock( g_ffxAliasedSubmitMutex );
    return vkQueueSubmit( g_ffxAliasedPresentQueue, submitCount, pSubmits, fence );
}

VkResult SubmitAliasedAcquireQueue( uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence )
{
    std::lock_guard< std::mutex > lock( g_ffxAliasedSubmitMutex );
    return vkQueueSubmit( g_ffxAliasedAcquireQueue, submitCount, pSubmits, fence );
}

void BarrierDepthAndMotion( VkCommandBuffer cmd,
                            VkImage         depthImage,
                            VkImage         motionImage,
                            bool            toShaderRead )
{
    VkImageMemoryBarrier2 barriers[ 2 ] = {};
    VkImage               images[ 2 ]   = { depthImage, motionImage };

    for( uint32_t i = 0; i < 2; i++ )
    {
        barriers[ i ] = {
            .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask  = toShaderRead
                                 ? ( VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT )
                                 : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .srcAccessMask = toShaderRead
                                 ? ( VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT )
                                 : VK_ACCESS_2_SHADER_READ_BIT,
            .dstStageMask  = toShaderRead
                                 ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
                                 : ( VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT ),
            .dstAccessMask = toShaderRead
                                 ? VK_ACCESS_2_SHADER_READ_BIT
                                 : ( VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT ),
            .oldLayout     = toShaderRead ? VK_IMAGE_LAYOUT_GENERAL
                                          : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout     = toShaderRead ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                          : VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = images[ i ],
            .subresourceRange    = {
                .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel   = 0,
                .levelCount     = 1,
                .baseArrayLayer = 0,
                .layerCount     = 1,
            },
        };
    }

    VkDependencyInfo dep = {
        .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 2,
        .pImageMemoryBarriers    = barriers,
    };
    RTGL1::svkCmdPipelineBarrier2KHR( cmd, &dep );
}

using CreateContextFn = ffxReturnCode_t ( * )( ffxContext*,
                                               ffxCreateContextDescHeader*,
                                               const ffxAllocationCallbacks* );

ffxReturnCode_t SafeCreateFfxContext( CreateContextFn             createFn,
                                      ffxContext*                 context,
                                      ffxCreateContextDescHeader* header )
{
    if( !createFn )
    {
        return FFX_API_RETURN_ERROR;
    }
#if defined( _MSC_VER )
    __try
    {
        return createFn( context, header, nullptr );
    }
    __except( EXCEPTION_EXECUTE_HANDLER )
    {
        return FFX_API_RETURN_ERROR;
    }
#else
    return createFn( context, header, nullptr );
#endif
}
}

struct RTGL1::FSR3FrameGeneration::Impl
{
    static constexpr uint32_t HUDLESS_IMAGE_COUNT = 4;

    VkDevice                           device{ VK_NULL_HANDLE };
    VkPhysicalDevice                   physDevice{ VK_NULL_HANDLE };
    std::shared_ptr< MemoryAllocator > allocator;
    std::shared_ptr< Queues >          queues;
    VkFormat                           backBufferFormat{ VK_FORMAT_UNDEFINED };
    float                              viewSpaceToMeters{ 1.0f };
    bool                               allowAsyncCompute{ false };

#ifdef _WIN32
    HMODULE                            loaderModule{ nullptr };
    ffxFunctions                       funcs{};
    bool                               loaderAvailable{ false };
#endif

    ffxContext                         fgContext{ nullptr };
    ffxContext                         swapchainContext{ nullptr };
    VkSwapchainKHR                     currentSwapchain{ VK_NULL_HANDLE };

    PFN_vkCreateSwapchainFFXAPI        pfnCreateSwapchainFFX{ nullptr };
    PFN_vkDestroySwapchainFFXAPI       pfnDestroySwapchainFFX{ nullptr };
    PFN_vkGetSwapchainImagesKHR        pfnGetSwapchainImages{ nullptr };
    PFN_vkAcquireNextImageKHR          pfnAcquireNextImage{ nullptr };
    PFN_vkQueuePresentKHR              pfnQueuePresent{ nullptr };

    bool                               fgContextFailed{ false };
    bool                               swapchainContextFailed{ false };
    bool                               swapchainHandleAlive{ false };

    std::atomic< bool >                pendingReset{ false };
    std::mutex                         fgMutex;

    VkImage                            hudlessImages[ HUDLESS_IMAGE_COUNT ]{};
    VkImageView                        hudlessViews[ HUDLESS_IMAGE_COUNT ]{};
    VkDeviceMemory                     hudlessMemories[ HUDLESS_IMAGE_COUNT ]{};
    uint32_t                           currentHudlessIndex{ 0 };
    uint32_t                           lastCapturedHudlessIndex{ 0 };

    bool                               prevFrameGenEnabled{ false };
    uint32_t                           lastDisplayWidth{ 0 };
    uint32_t                           lastDisplayHeight{ 0 };

    ffxReturnCode_t CreateContextCall( ffxContext* ctx, ffxCreateContextDescHeader* hdr ) const
    {
#ifdef _WIN32
        return SafeCreateFfxContext( funcs.CreateContext, ctx, hdr );
#else
        return SafeCreateFfxContext( &ffxCreateContext, ctx, hdr );
#endif
    }

    ffxReturnCode_t DestroyContextCall( ffxContext* ctx ) const
    {
#ifdef _WIN32
        return funcs.DestroyContext ? funcs.DestroyContext( ctx, nullptr ) : FFX_API_RETURN_OK;
#else
        return ffxDestroyContext( ctx, nullptr );
#endif
    }

    ffxReturnCode_t ConfigureCall( ffxContext* ctx, const ffxConfigureDescHeader* hdr ) const
    {
#ifdef _WIN32
        return funcs.Configure ? funcs.Configure( ctx, hdr ) : FFX_API_RETURN_ERROR;
#else
        return ffxConfigure( ctx, hdr );
#endif
    }

    ffxReturnCode_t QueryCall( ffxContext* ctx, ffxQueryDescHeader* hdr ) const
    {
#ifdef _WIN32
        return funcs.Query ? funcs.Query( ctx, hdr ) : FFX_API_RETURN_ERROR;
#else
        return ffxQuery( ctx, hdr );
#endif
    }

    ffxReturnCode_t DispatchCall( ffxContext* ctx, ffxDispatchDescHeader* hdr ) const
    {
#ifdef _WIN32
        return funcs.Dispatch ? funcs.Dispatch( ctx, hdr ) : FFX_API_RETURN_ERROR;
#else
        return ffxDispatch( ctx, hdr );
#endif
    }

    void DisableFgLocked( VkSwapchainKHR swapchain )
    {
        if( !fgContext )
        {
            return;
        }

        ffxConfigureDescFrameGeneration cfg = {};
        cfg.header.type                     = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
        cfg.swapChain                       = reinterpret_cast< void* >( swapchain );
        cfg.presentCallback                 = nullptr;
        cfg.frameGenerationCallback         = nullptr;
        cfg.HUDLessColor                    = FfxApiResource{};
        cfg.frameGenerationEnabled          = false;
        cfg.allowAsyncWorkloads             = allowAsyncCompute;

        ConfigureCall( &fgContext, &cfg.header );
        prevFrameGenEnabled = false;
    }

    void WaitForPresentsNoLock()
    {
        if( swapchainContext == nullptr || !swapchainHandleAlive )
        {
            return;
        }

        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK waitDesc = {};
        waitDesc.header.type = FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
        DispatchCall( &swapchainContext, &waitDesc.header );
    }

    void DestroyFgContextLocked()
    {
        if( fgContext )
        {
            DisableFgLocked( swapchainHandleAlive ? currentSwapchain : VK_NULL_HANDLE );
            WaitForPresentsNoLock();
            DestroyContextCall( &fgContext );
            fgContext = nullptr;
        }
    }

    void DestroySwapchainContextFullLocked( VkSwapchainKHR swapchain )
    {
        if( swapchainContext == nullptr )
        {
            return;
        }

        DisableFgLocked( swapchain );
        WaitForPresentsNoLock();

#ifdef _WIN32
        auto destroyFn = pfnDestroySwapchainFFX;
        DestroyContextCall( &swapchainContext );
        swapchainContext = nullptr;
        if( destroyFn != nullptr && swapchain != VK_NULL_HANDLE )
        {
            destroyFn( device, swapchain, nullptr, reinterpret_cast< void* >( swapchain ) );
        }
#else
        DestroyContextCall( &swapchainContext );
        swapchainContext = nullptr;
#endif

        pfnCreateSwapchainFFX  = nullptr;
        pfnDestroySwapchainFFX = nullptr;
        pfnGetSwapchainImages  = nullptr;
        pfnAcquireNextImage    = nullptr;
        pfnQueuePresent        = nullptr;
        swapchainHandleAlive   = false;
        currentSwapchain       = VK_NULL_HANDLE;
    }

    void DestroyHudlessImages()
    {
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

        const uint32_t graphicsFamily     = queues->GetIndexGraphics();
        const uint32_t computeFamily      = queues->GetIndexCompute();
        const uint32_t queueFamilies[ 2 ] = { graphicsFamily, computeFamily };
        const bool     useConcurrent      = graphicsFamily != computeFamily;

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
                                                              "FSR3 FG HUD-less Image" );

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

    void CreateFgContextLocked( uint32_t displayWidth, uint32_t displayHeight )
    {
#ifdef _WIN32
        if( !loaderAvailable )
        {
            fgContextFailed = true;
            return;
        }

        ffxCreateBackendVKDesc backendDesc = {};
        backendDesc.header.type            = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backendDesc.deviceContext          = {
            .vkDevice         = device,
            .vkPhysicalDevice = physDevice,
            .vkDeviceProcAddr = vkGetDeviceProcAddr,
        };

        ffxCreateContextDescFrameGenerationVersion versionDesc = {};
        versionDesc.header.type  = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
        versionDesc.header.pNext = &backendDesc.header;
        versionDesc.version      = FFX_FRAMEGENERATION_VERSION;

        ffxCreateContextDescFrameGenerationHudless hudlessDesc = {};
        hudlessDesc.header.type             = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
        hudlessDesc.header.pNext            = &versionDesc.header;
        hudlessDesc.hudlessBackBufferFormat = ffxApiGetSurfaceFormatVK( backBufferFormat );
#else
        ffxCreateBackendVKDesc backendDesc = {};
        backendDesc.header.type            = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backendDesc.vkDevice               = device;
        backendDesc.vkPhysicalDevice       = physDevice;
        backendDesc.vkDeviceProcAddr       = vkGetDeviceProcAddr;

        ffxCreateContextDescFrameGenerationHudless hudlessDesc = {};
        hudlessDesc.header.type             = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
        hudlessDesc.header.pNext            = &backendDesc.header;
        hudlessDesc.hudlessBackBufferFormat = ffxApiGetSurfaceFormatVK( backBufferFormat );
#endif

        ffxCreateContextDescFrameGeneration createFg = {};
        createFg.header.type      = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
        createFg.header.pNext     = &hudlessDesc.header;
        createFg.flags            = allowAsyncCompute ? FFX_FRAMEGENERATION_ENABLE_ASYNC_WORKLOAD_SUPPORT : 0;
#ifndef NDEBUG
        createFg.flags |= FFX_FRAMEGENERATION_ENABLE_DEBUG_CHECKING;
#endif
        createFg.displaySize      = { displayWidth, displayHeight };
        createFg.maxRenderSize    = { displayWidth, displayHeight };
        createFg.backBufferFormat = ffxApiGetSurfaceFormatVK( backBufferFormat );

        ffxReturnCode_t ret = CreateContextCall( &fgContext, &createFg.header );
        if( ret != FFX_API_RETURN_OK )
        {
            debug::Warning( "FSR3 FG: ffxCreateContext (frame generation) failed, code {}",
                            static_cast< int >( ret ) );

            if( fgContext )
            {
                DestroyContextCall( &fgContext );
                fgContext = nullptr;
            }

            fgContextFailed = true;
            return;
        }

#ifdef _WIN32
        ffxQueryGetProviderVersion providerVer = {};
        providerVer.header.type                = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if( QueryCall( &fgContext, &providerVer.header ) == FFX_API_RETURN_OK )
        {
            debug::Info( "FSR3 FG: active frame generation provider '{}' (0x{:016X}), async={}",
                         providerVer.versionName ? providerVer.versionName : "unknown",
                         providerVer.versionId,
                         allowAsyncCompute ? "on" : "off" );
        }
#else
        debug::Info( "FSR3 FG: frame generation context created, async={}",
                     allowAsyncCompute ? "on" : "off" );
#endif
    }
};

RTGL1::FSR3FrameGeneration::FSR3FrameGeneration( VkDevice                           _device,
                                                 VkPhysicalDevice                   _physDevice,
                                                 std::shared_ptr< MemoryAllocator > _allocator,
                                                 std::shared_ptr< Queues >          _queues,
                                                 VkFormat                           _backBufferFormat,
                                                 float                              _worldScale )
    : impl( std::make_unique< Impl >() )
{
    impl->device            = _device;
    impl->physDevice        = _physDevice;
    impl->allocator         = std::move( _allocator );
    impl->queues            = std::move( _queues );
    impl->backBufferFormat  = _backBufferFormat;
    impl->viewSpaceToMeters = _worldScale > 0.0f ? _worldScale : 1.0f;
    impl->allowAsyncCompute = impl->queues->HasDedicatedCompute();

#ifdef _WIN32
    if( !LoadFfxApiFunctions( L"amd_fidelityfx_framegeneration_vk.dll",
                              impl->loaderModule,
                              impl->funcs ) )
    {
        debug::Warning( "FSR3 FG: failed to load amd_fidelityfx_loader_vk.dll / amd_fidelityfx_framegeneration_vk.dll, disabling FSR frame generation" );
        impl->fgContextFailed        = true;
        impl->swapchainContextFailed = true;
        return;
    }

    VkDeviceContext vkDevCtx = {
        .vkDevice         = impl->device,
        .vkPhysicalDevice = impl->physDevice,
        .vkDeviceProcAddr = vkGetDeviceProcAddr,
    };

    uint64_t                versionCount = 0;
    ffxQueryDescGetVersions versionQuery = {};
    versionQuery.header.type             = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    versionQuery.createDescType          = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    versionQuery.device                  = &vkDevCtx;
    versionQuery.outputCount             = &versionCount;

    ffxReturnCode_t ret = impl->QueryCall( nullptr, &versionQuery.header );
    if( ret != FFX_API_RETURN_OK || versionCount == 0 )
    {
        debug::Warning( "FSR3 FG: no frame generation providers available (code {}, count {})",
                        static_cast< int >( ret ),
                        versionCount );
        impl->fgContextFailed        = true;
        impl->swapchainContextFailed = true;
        return;
    }

    std::vector< uint64_t >    versionIds( versionCount );
    std::vector< const char* > versionNames( versionCount );
    versionQuery.versionIds   = versionIds.data();
    versionQuery.versionNames = versionNames.data();

    if( impl->QueryCall( nullptr, &versionQuery.header ) == FFX_API_RETURN_OK )
    {
        std::string list;
        for( uint64_t i = 0; i < versionCount; i++ )
        {
            if( i > 0 )
            {
                list += ", ";
            }
            list += versionNames[ i ] ? versionNames[ i ] : "unknown";
        }
        debug::Info( "FSR3 FG: available frame generation providers: {}", list );
    }

    impl->loaderAvailable = true;
#endif
}

RTGL1::FSR3FrameGeneration::~FSR3FrameGeneration()
{
    if( !impl )
    {
        return;
    }

    {
        std::lock_guard< std::mutex > lock( impl->fgMutex );
        impl->DestroyFgContextLocked();
        impl->DestroySwapchainContextFullLocked( impl->currentSwapchain );
    }

    impl->DestroyHudlessImages();

#ifdef _WIN32
    if( impl->loaderModule )
    {
        FreeLibrary( impl->loaderModule );
        impl->loaderModule = nullptr;
    }
#endif
}

bool RTGL1::FSR3FrameGeneration::IsAvailable() const
{
#ifdef _WIN32
    if( !impl->loaderAvailable )
    {
        return false;
    }
#endif
    return !impl->fgContextFailed && !impl->swapchainContextFailed;
}

RTGL1::IFrameGeneratorSwapchain* RTGL1::FSR3FrameGeneration::GetSwapchainHooks()
{
    return this;
}

bool RTGL1::FSR3FrameGeneration::IsActive() const
{
    return impl->swapchainContext != nullptr && impl->swapchainHandleAlive;
}

VkImageLayout RTGL1::FSR3FrameGeneration::GetPresentImageLayout() const
{
    return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

VkAccessFlags RTGL1::FSR3FrameGeneration::GetPresentImageAccessMask() const
{
    return VK_ACCESS_SHADER_READ_BIT;
}

VkPipelineStageFlags2 RTGL1::FSR3FrameGeneration::GetPresentImageStageMask() const
{
    return VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
}

void RTGL1::FSR3FrameGeneration::OnFramebuffersSizeChange( const ResolutionState& resolutionState )
{
    if( !IsActive() || resolutionState.upscaledWidth == 0 || resolutionState.upscaledHeight == 0 )
    {
        return;
    }

    std::lock_guard< std::mutex > lock( impl->fgMutex );

    if( impl->lastDisplayWidth == resolutionState.upscaledWidth &&
        impl->lastDisplayHeight == resolutionState.upscaledHeight &&
        impl->fgContext != nullptr )
    {
        return;
    }

    impl->WaitForPresentsNoLock();
    vkDeviceWaitIdle( impl->device );

    impl->DestroyFgContextLocked();
    impl->CreateHudlessImages( resolutionState.upscaledWidth, resolutionState.upscaledHeight );
    impl->CreateFgContextLocked( resolutionState.upscaledWidth, resolutionState.upscaledHeight );

    if( impl->fgContext != nullptr )
    {
        impl->lastDisplayWidth  = resolutionState.upscaledWidth;
        impl->lastDisplayHeight = resolutionState.upscaledHeight;
    }
}

VkResult RTGL1::FSR3FrameGeneration::CreateSwapchain( const VkSwapchainCreateInfoKHR& createInfo,
                                                      VkSwapchainKHR*                 outSwapchain )
{
#ifdef _WIN32
    if( !impl->loaderAvailable )
    {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
#endif
    if( impl->swapchainContextFailed )
    {
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    std::lock_guard< std::mutex > lock( impl->fgMutex );

    if( impl->swapchainContext != nullptr && impl->pfnCreateSwapchainFFX != nullptr )
    {
        VkSwapchainCreateInfoKHR ci = createInfo;
        ci.oldSwapchain             = VK_NULL_HANDLE;

#ifdef _WIN32
        void* recreateCtx = reinterpret_cast< void* >( impl->currentSwapchain );
#else
        void* recreateCtx = static_cast< void* >( impl->swapchainContext );
#endif
        VkResult r = impl->pfnCreateSwapchainFFX(
            impl->device, &ci, nullptr, outSwapchain, recreateCtx );
        if( r == VK_SUCCESS && *outSwapchain != VK_NULL_HANDLE )
        {
            impl->swapchainHandleAlive = true;
            impl->currentSwapchain     = *outSwapchain;
            impl->pendingReset.store( true );

            if( impl->fgContext == nullptr ||
                impl->lastDisplayWidth != createInfo.imageExtent.width ||
                impl->lastDisplayHeight != createInfo.imageExtent.height )
            {
                impl->DestroyFgContextLocked();
                impl->CreateHudlessImages( createInfo.imageExtent.width,
                                           createInfo.imageExtent.height );
                impl->CreateFgContextLocked( createInfo.imageExtent.width,
                                             createInfo.imageExtent.height );
                if( impl->fgContext != nullptr )
                {
                    impl->lastDisplayWidth  = createInfo.imageExtent.width;
                    impl->lastDisplayHeight = createInfo.imageExtent.height;
                }
            }
            return VK_SUCCESS;
        }

        impl->DestroySwapchainContextFullLocked( impl->currentSwapchain );
    }

#ifdef _WIN32
    ffxCreateContextDescFrameGenerationSwapChainVersionVK scVersionDesc = {};
    scVersionDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
    scVersionDesc.version     = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
#endif

    const bool needAliasedSubmit =
        impl->queues->IsPresentQueueAliased() || impl->queues->IsAcquireQueueAliased();
    if( needAliasedSubmit )
    {
        g_ffxAliasedGameQueue    = impl->queues->GetGraphics();
        g_ffxAliasedComputeQueue = impl->queues->GetCompute();
        g_ffxAliasedPresentQueue = impl->queues->GetPresentQueue();
        g_ffxAliasedAcquireQueue = impl->queues->GetImageAcquireQueue();
    }

    ffxCreateContextDescFrameGenerationSwapChainVK createDesc = {};
    createDesc.header.type             = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
#ifdef _WIN32
    createDesc.header.pNext            = &scVersionDesc.header;
#endif
    createDesc.physicalDevice          = impl->physDevice;
    createDesc.device                  = impl->device;
    createDesc.swapchain               = outSwapchain;
    createDesc.createInfo              = createInfo;
    createDesc.createInfo.oldSwapchain = VK_NULL_HANDLE;
    createDesc.allocator               = nullptr;
    createDesc.gameQueue               = {
        impl->queues->GetGraphics(),
        impl->queues->GetIndexGraphics(),
        needAliasedSubmit ? &SubmitAliasedGameQueue : nullptr,
    };
    createDesc.asyncComputeQueue       = {
        impl->queues->GetCompute(),
        impl->queues->GetIndexCompute(),
        needAliasedSubmit ? &SubmitAliasedComputeQueue : nullptr,
    };
    createDesc.presentQueue            = {
        impl->queues->GetPresentQueue(),
        impl->queues->GetIndexPresent(),
        needAliasedSubmit ? &SubmitAliasedPresentQueue : nullptr,
    };
    createDesc.imageAcquireQueue       = {
        impl->queues->GetImageAcquireQueue(),
        impl->queues->GetIndexImageAcquire(),
        needAliasedSubmit ? &SubmitAliasedAcquireQueue : nullptr,
    };

    *outSwapchain = VK_NULL_HANDLE;

    ffxReturnCode_t ret = impl->CreateContextCall( &impl->swapchainContext, &createDesc.header );
    if( ret != FFX_API_RETURN_OK || *outSwapchain == VK_NULL_HANDLE )
    {
        debug::Warning( "FSR3 FG: ffxCreateContext (swapchain) failed, code {}",
                        static_cast< int >( ret ) );

        if( impl->swapchainContext )
        {
            impl->DestroyContextCall( &impl->swapchainContext );
            impl->swapchainContext = nullptr;
        }

        impl->swapchainContextFailed = true;
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    ffxQueryDescSwapchainReplacementFunctionsVK replacementFunctions = {};
    replacementFunctions.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;

    ffxReturnCode_t queryRet =
        impl->QueryCall( &impl->swapchainContext, &replacementFunctions.header );

    impl->pfnCreateSwapchainFFX  = replacementFunctions.pOutCreateSwapchainFFXAPI;
    impl->pfnDestroySwapchainFFX = replacementFunctions.pOutDestroySwapchainFFXAPI;
    impl->pfnGetSwapchainImages  = replacementFunctions.pOutGetSwapchainImagesKHR;
    impl->pfnAcquireNextImage    = replacementFunctions.pOutAcquireNextImageKHR;
    impl->pfnQueuePresent        = replacementFunctions.pOutQueuePresentKHR;

    if( queryRet != FFX_API_RETURN_OK || impl->pfnCreateSwapchainFFX == nullptr ||
        impl->pfnDestroySwapchainFFX == nullptr || impl->pfnGetSwapchainImages == nullptr ||
        impl->pfnAcquireNextImage == nullptr || impl->pfnQueuePresent == nullptr )
    {
        debug::Warning( "FSR3 FG: failed to query swapchain replacement functions, code {}",
                        static_cast< int >( queryRet ) );

        impl->DestroyContextCall( &impl->swapchainContext );
        impl->swapchainContext = nullptr;

        impl->swapchainContextFailed = true;
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    impl->swapchainHandleAlive = true;
    impl->currentSwapchain     = *outSwapchain;
    impl->pendingReset.store( true );

    if( impl->fgContext == nullptr ||
        impl->lastDisplayWidth != createInfo.imageExtent.width ||
        impl->lastDisplayHeight != createInfo.imageExtent.height )
    {
        impl->DestroyFgContextLocked();
        impl->CreateHudlessImages( createInfo.imageExtent.width, createInfo.imageExtent.height );
        impl->CreateFgContextLocked( createInfo.imageExtent.width, createInfo.imageExtent.height );
        if( impl->fgContext != nullptr )
        {
            impl->lastDisplayWidth  = createInfo.imageExtent.width;
            impl->lastDisplayHeight = createInfo.imageExtent.height;
        }
    }

#ifdef _WIN32
    ffxQueryGetProviderVersion scProviderVer = {};
    scProviderVer.header.type                = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if( impl->QueryCall( &impl->swapchainContext, &scProviderVer.header ) == FFX_API_RETURN_OK )
    {
        debug::Info( "FSR3 FG: swapchain context created, provider '{}' (0x{:016X})",
                     scProviderVer.versionName ? scProviderVer.versionName : "unknown",
                     scProviderVer.versionId );
    }
    else
#endif
    {
        debug::Info( "FSR3 FG: swapchain context created" );
    }

    return VK_SUCCESS;
}

void RTGL1::FSR3FrameGeneration::DestroySwapchain( VkSwapchainKHR swapchain, bool isRecreating )
{
    std::lock_guard< std::mutex > lock( impl->fgMutex );
    if( impl->swapchainContext == nullptr || swapchain == VK_NULL_HANDLE )
    {
        return;
    }

    if( isRecreating )
    {
        impl->DisableFgLocked( swapchain );
        impl->WaitForPresentsNoLock();
#ifndef _WIN32
        if( impl->pfnDestroySwapchainFFX != nullptr )
        {
            impl->pfnDestroySwapchainFFX(
                impl->device, swapchain, nullptr, static_cast< void* >( impl->swapchainContext ) );
        }
#endif
        impl->swapchainHandleAlive = false;
        return;
    }

    impl->DestroyFgContextLocked();
    impl->DestroySwapchainContextFullLocked( swapchain );
    impl->DestroyHudlessImages();
    impl->lastDisplayWidth  = 0;
    impl->lastDisplayHeight = 0;
}

VkResult RTGL1::FSR3FrameGeneration::AcquireNextImage( VkDevice       device_,
                                                       VkSwapchainKHR swapchain,
                                                       uint64_t       timeout,
                                                       VkSemaphore    semaphore,
                                                       uint32_t*      outImageIndex )
{
    return impl->pfnAcquireNextImage(
        device_, swapchain, timeout, semaphore, VK_NULL_HANDLE, outImageIndex );
}

VkResult RTGL1::FSR3FrameGeneration::QueuePresent( VkQueue                 queue,
                                                   const VkPresentInfoKHR& presentInfo )
{
    return impl->pfnQueuePresent( queue, &presentInfo );
}

VkResult RTGL1::FSR3FrameGeneration::GetSwapchainImages( VkDevice       device_,
                                                         VkSwapchainKHR swapchain,
                                                         uint32_t*      pCount,
                                                         VkImage*       pImages )
{
    return impl->pfnGetSwapchainImages( device_, swapchain, pCount, pImages );
}

void RTGL1::FSR3FrameGeneration::WaitForPresents()
{
    std::lock_guard< std::mutex > lock( impl->fgMutex );
    impl->WaitForPresentsNoLock();
}

void RTGL1::FSR3FrameGeneration::PrepareFrame(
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
    ( void )pView;
    ( void )pProjection;

    if( resetAccumulation )
    {
        impl->pendingReset.store( true );
    }

    std::lock_guard< std::mutex > lock( impl->fgMutex );
    if( !impl->fgContext )
    {
        return;
    }

    using FI = FramebufferImageIndex;
    FI rs[]  = { FI::FB_IMAGE_INDEX_DEPTH_NDC, FI::FB_IMAGE_INDEX_MOTION_DLSS };
    framebuffers->BarrierMultiple( cmd, frameIndex, rs, Framebuffers::BarrierType::Storage );

    auto [ depthImage, depthView, depthFormat, depthSz ] = framebuffers->GetImageHandles(
        FI::FB_IMAGE_INDEX_DEPTH_NDC, frameIndex, renderResolution.GetResolutionState() );
    auto [ motionImage, motionView, motionFormat, motionSz ] = framebuffers->GetImageHandles(
        FI::FB_IMAGE_INDEX_MOTION_DLSS, frameIndex, renderResolution.GetResolutionState() );

    VkImageCreateInfo depthInfo = {
        .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType   = VK_IMAGE_TYPE_2D,
        .format      = depthFormat,
        .extent      = { depthSz.width, depthSz.height, 1 },
        .mipLevels   = 1,
        .arrayLayers = 1,
        .samples     = VK_SAMPLE_COUNT_1_BIT,
        .tiling      = VK_IMAGE_TILING_OPTIMAL,
        .usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
    };
    VkImageCreateInfo motionInfo = {
        .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType   = VK_IMAGE_TYPE_2D,
        .format      = motionFormat,
        .extent      = { motionSz.width, motionSz.height, 1 },
        .mipLevels   = 1,
        .arrayLayers = 1,
        .samples     = VK_SAMPLE_COUNT_1_BIT,
        .tiling      = VK_IMAGE_TILING_OPTIMAL,
        .usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
    };

    FfxApiResource depthRes = ffxApiGetResourceVK(
        static_cast< void* >( depthImage ),
        ffxApiGetImageResourceDescriptionVK( depthImage, depthInfo, 0 ),
        FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ );
    FfxApiResource motionRes = ffxApiGetResourceVK(
        static_cast< void* >( motionImage ),
        ffxApiGetImageResourceDescriptionVK( motionImage, motionInfo, 0 ),
        FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ );

    const ResolutionState& rsState = renderResolution.GetResolutionState();

#ifdef _WIN32
    ffxDispatchDescFrameGenerationPrepareV2 prepareDesc = {};
    prepareDesc.header.type             = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    prepareDesc.frameID                 = frameId;
    prepareDesc.flags                   = 0;
    prepareDesc.commandList             = static_cast< void* >( cmd );
    prepareDesc.renderSize              = { rsState.renderWidth, rsState.renderHeight };
    prepareDesc.jitterOffset            = { -jitterOffset.data[ 0 ], -jitterOffset.data[ 1 ] };
    prepareDesc.motionVectorScale       = { float( rsState.renderWidth ), float( rsState.renderHeight ) };
    prepareDesc.frameTimeDelta          = float( timeDelta * 1000.0 );
    prepareDesc.reset                   = resetAccumulation;
    prepareDesc.cameraNear              = nearPlane;
    prepareDesc.cameraFar               = farPlane;
    prepareDesc.cameraFovAngleVertical  = fovVerticalRad;
    prepareDesc.viewSpaceToMetersFactor = impl->viewSpaceToMeters;
    prepareDesc.depth                   = depthRes;
    prepareDesc.motionVectors           = motionRes;
    if( pInvView != nullptr )
    {
        prepareDesc.cameraRight[ 0 ]    = pInvView[ 0 ];
        prepareDesc.cameraRight[ 1 ]    = pInvView[ 1 ];
        prepareDesc.cameraRight[ 2 ]    = pInvView[ 2 ];
        prepareDesc.cameraUp[ 0 ]       = pInvView[ 4 ];
        prepareDesc.cameraUp[ 1 ]       = pInvView[ 5 ];
        prepareDesc.cameraUp[ 2 ]       = pInvView[ 6 ];
        prepareDesc.cameraForward[ 0 ]  = -pInvView[ 8 ];
        prepareDesc.cameraForward[ 1 ]  = -pInvView[ 9 ];
        prepareDesc.cameraForward[ 2 ]  = -pInvView[ 10 ];
        prepareDesc.cameraPosition[ 0 ] = pInvView[ 12 ];
        prepareDesc.cameraPosition[ 1 ] = pInvView[ 13 ];
        prepareDesc.cameraPosition[ 2 ] = pInvView[ 14 ];
    }
#else
    ffxDispatchDescFrameGenerationPrepare prepareDesc = {};
    prepareDesc.header.type             = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE;
    prepareDesc.frameID                 = frameId;
    prepareDesc.flags                   = 0;
    prepareDesc.commandList             = static_cast< void* >( cmd );
    prepareDesc.renderSize              = { rsState.renderWidth, rsState.renderHeight };
    prepareDesc.jitterOffset            = { -jitterOffset.data[ 0 ], -jitterOffset.data[ 1 ] };
    prepareDesc.motionVectorScale       = { float( rsState.renderWidth ), float( rsState.renderHeight ) };
    prepareDesc.frameTimeDelta          = float( timeDelta * 1000.0 );
    prepareDesc.reset                   = resetAccumulation;
    prepareDesc.cameraNear              = nearPlane;
    prepareDesc.cameraFar               = farPlane;
    prepareDesc.cameraFovAngleVertical  = fovVerticalRad;
    prepareDesc.viewSpaceToMetersFactor = impl->viewSpaceToMeters;
    prepareDesc.depth                   = depthRes;
    prepareDesc.motionVectors           = motionRes;

    ffxDispatchDescFrameGenerationPrepareCameraInfo cameraInfo = {};
    if( pInvView != nullptr )
    {
        cameraInfo.header.type         = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_CAMERAINFO;
        cameraInfo.cameraRight[ 0 ]    = pInvView[ 0 ];
        cameraInfo.cameraRight[ 1 ]    = pInvView[ 1 ];
        cameraInfo.cameraRight[ 2 ]    = pInvView[ 2 ];
        cameraInfo.cameraUp[ 0 ]       = pInvView[ 4 ];
        cameraInfo.cameraUp[ 1 ]       = pInvView[ 5 ];
        cameraInfo.cameraUp[ 2 ]       = pInvView[ 6 ];
        cameraInfo.cameraForward[ 0 ]  = -pInvView[ 8 ];
        cameraInfo.cameraForward[ 1 ]  = -pInvView[ 9 ];
        cameraInfo.cameraForward[ 2 ]  = -pInvView[ 10 ];
        cameraInfo.cameraPosition[ 0 ] = pInvView[ 12 ];
        cameraInfo.cameraPosition[ 1 ] = pInvView[ 13 ];
        cameraInfo.cameraPosition[ 2 ] = pInvView[ 14 ];

        prepareDesc.header.pNext = &cameraInfo.header;
    }
#endif

    BarrierDepthAndMotion( cmd, depthImage, motionImage, true );

    ffxReturnCode_t ret = impl->DispatchCall( &impl->fgContext, &prepareDesc.header );

    BarrierDepthAndMotion( cmd, depthImage, motionImage, false );

    if( ret != FFX_API_RETURN_OK )
    {
        debug::Warning( "FSR3 FG: ffxDispatch (prepare) failed, code {}", static_cast< int >( ret ) );
    }
}

void RTGL1::FSR3FrameGeneration::CaptureHudless( VkCommandBuffer cmd,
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

void RTGL1::FSR3FrameGeneration::ConfigureFrame( VkSwapchainKHR swapchain,
                                                 uint32_t       frameIndex,
                                                 uint32_t       width,
                                                 uint32_t       height,
                                                 uint32_t       frameId,
                                                 bool           frameGenEnabled,
                                                 uint32_t       numFramesToGenerate,
                                                 bool           hudlessValid )
{
    ( void )frameIndex;
    ( void )numFramesToGenerate;

    if( frameGenEnabled && !impl->prevFrameGenEnabled )
    {
        impl->pendingReset.store( true );
    }
    impl->prevFrameGenEnabled = frameGenEnabled;
    impl->currentSwapchain    = swapchain;

    std::lock_guard< std::mutex > lock( impl->fgMutex );
    if( !impl->fgContext || !impl->swapchainContext )
    {
        return;
    }

    FfxApiResource hudlessRes = {};
    VkImage        hudlessImg = impl->hudlessImages[ impl->lastCapturedHudlessIndex ];
    if( frameGenEnabled && hudlessValid && hudlessImg != VK_NULL_HANDLE )
    {
        VkImageCreateInfo hudlessInfo = {
            .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType   = VK_IMAGE_TYPE_2D,
            .format      = impl->backBufferFormat,
            .extent      = { width, height, 1 },
            .mipLevels   = 1,
            .arrayLayers = 1,
            .samples     = VK_SAMPLE_COUNT_1_BIT,
            .tiling      = VK_IMAGE_TILING_OPTIMAL,
            .usage       = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT,
        };
        hudlessRes = ffxApiGetResourceVK(
            static_cast< void* >( hudlessImg ),
            ffxApiGetImageResourceDescriptionVK( hudlessImg, hudlessInfo, 0 ),
            FFX_API_RESOURCE_STATE_COMPUTE_READ );
    }

    ffxConfigureDescFrameGeneration configDesc = {};
    configDesc.header.type                     = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    configDesc.swapChain                       = reinterpret_cast< void* >( swapchain );
    configDesc.presentCallback                 = nullptr;
    configDesc.frameGenerationCallback =
        []( ffxDispatchDescFrameGeneration* params, void* pUserCtx ) -> ffxReturnCode_t {
        auto* self = static_cast< Impl* >( pUserCtx );

        if( self->pendingReset.exchange( false ) )
        {
            params->reset = true;
        }

        return self->DispatchCall( &self->fgContext, &params->header );
    };
    configDesc.frameGenerationCallbackUserContext = impl.get();
    configDesc.frameGenerationEnabled             = frameGenEnabled;
    configDesc.allowAsyncWorkloads                = impl->allowAsyncCompute;
    configDesc.HUDLessColor                       = hudlessRes;
    configDesc.flags                              = 0;
    configDesc.onlyPresentGenerated               = false;
    configDesc.generationRect                     = { 0, 0, int32_t( width ), int32_t( height ) };
    configDesc.frameID                            = frameId;

    ffxReturnCode_t ret = impl->ConfigureCall( &impl->fgContext, &configDesc.header );
    if( ret != FFX_API_RETURN_OK )
    {
        debug::Warning( "FSR3 FG: ffxConfigure failed, code {}", static_cast< int >( ret ) );
    }
}

#else

struct RTGL1::FSR3FrameGeneration::Impl
{
};

RTGL1::FSR3FrameGeneration::FSR3FrameGeneration( VkDevice                           _device,
                                                 VkPhysicalDevice                   _physDevice,
                                                 std::shared_ptr< MemoryAllocator > _allocator,
                                                 std::shared_ptr< Queues >          _queues,
                                                 VkFormat                           _backBufferFormat,
                                                 float                              _worldScale )
{
}

RTGL1::FSR3FrameGeneration::~FSR3FrameGeneration() {}

bool RTGL1::FSR3FrameGeneration::IsAvailable() const
{
    return false;
}

RTGL1::IFrameGeneratorSwapchain* RTGL1::FSR3FrameGeneration::GetSwapchainHooks()
{
    return nullptr;
}

bool RTGL1::FSR3FrameGeneration::IsActive() const
{
    return false;
}

VkImageLayout RTGL1::FSR3FrameGeneration::GetPresentImageLayout() const
{
    return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
}

VkAccessFlags RTGL1::FSR3FrameGeneration::GetPresentImageAccessMask() const
{
    return 0;
}

VkPipelineStageFlags2 RTGL1::FSR3FrameGeneration::GetPresentImageStageMask() const
{
    return VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
}

void RTGL1::FSR3FrameGeneration::OnFramebuffersSizeChange( const ResolutionState& ) {}

VkResult RTGL1::FSR3FrameGeneration::CreateSwapchain( const VkSwapchainCreateInfoKHR&,
                                                      VkSwapchainKHR* )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

void RTGL1::FSR3FrameGeneration::DestroySwapchain( VkSwapchainKHR, bool ) {}

VkResult RTGL1::FSR3FrameGeneration::AcquireNextImage( VkDevice,
                                                       VkSwapchainKHR,
                                                       uint64_t,
                                                       VkSemaphore,
                                                       uint32_t* )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult RTGL1::FSR3FrameGeneration::QueuePresent( VkQueue, const VkPresentInfoKHR& )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult RTGL1::FSR3FrameGeneration::GetSwapchainImages( VkDevice,
                                                         VkSwapchainKHR,
                                                         uint32_t*,
                                                         VkImage* )
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

void RTGL1::FSR3FrameGeneration::WaitForPresents() {}

void RTGL1::FSR3FrameGeneration::PrepareFrame( VkCommandBuffer,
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

void RTGL1::FSR3FrameGeneration::CaptureHudless( VkCommandBuffer,
                                                 uint32_t,
                                                 VkImage,
                                                 uint32_t,
                                                 uint32_t )
{
}

void RTGL1::FSR3FrameGeneration::ConfigureFrame( VkSwapchainKHR,
                                                 uint32_t,
                                                 uint32_t,
                                                 uint32_t,
                                                 uint32_t,
                                                 bool,
                                                 uint32_t,
                                                 bool )
{
}

#endif
