#include "Swapchain.h"

#include <algorithm>
#include <thread>
#include <utility>

#include "FrameGenerator.h"
#include "RgException.h"
#include "Utils.h"

namespace
{
bool IsNullExtent( const VkExtent2D& a )
{
    return a.width == 0 || a.height == 0;
}

bool operator==( const VkExtent2D& a, const VkExtent2D& b )
{
    return a.width == b.width && a.height == b.height;
}

bool operator!=( const VkExtent2D& a, const VkExtent2D& b )
{
    return !( a == b );
}
}

RTGL1::Swapchain::Swapchain( VkDevice                                _device,
                             VkSurfaceKHR                            _surface,
                             VkPhysicalDevice                        _physDevice,
                             std::shared_ptr< CommandBufferManager > _cmdManager )
    : device( _device )
    , surface( _surface )
    , physDevice( _physDevice )
    , cmdManager( std::move( _cmdManager ) )
    , fgHooks( nullptr )
    , requestedFgHooks( nullptr )
    , surfaceFormat{}
    , presentModeVsync( VK_PRESENT_MODE_FIFO_KHR )
    , presentModeImmediate( VK_PRESENT_MODE_FIFO_KHR )
    , currentPresentMode( VK_PRESENT_MODE_FIFO_KHR )
    , hasMailbox( false )
    , hasImmediate( false )
    , requestedVsync( true )
    , requestedExtent{ 0, 0 }
    , surfaceExtent{ UINT32_MAX, UINT32_MAX }
    , isVsync( true )
    , isFrameGen( false )
    , swapchain( VK_NULL_HANDLE )
    , currentSwapchainIndex( UINT32_MAX )
    , lastPresentedImageIndex( UINT32_MAX )
    , cachedCapabilities{}
    , capabilitiesDirty( true )
{
    VkResult r;

    {
        uint32_t formatCount = 0;
        r = vkGetPhysicalDeviceSurfaceFormatsKHR( physDevice, surface, &formatCount, nullptr );
        VK_CHECKERROR( r );

        std::vector< VkSurfaceFormatKHR > surfaceFormats;
        surfaceFormats.resize( formatCount );

        r = vkGetPhysicalDeviceSurfaceFormatsKHR(
            physDevice, surface, &formatCount, surfaceFormats.data() );
        VK_CHECKERROR( r );

        std::vector< VkFormat > acceptFormats = { VK_FORMAT_B8G8R8A8_UNORM,
                                                  VK_FORMAT_R8G8B8A8_UNORM };

        for( VkFormat f : acceptFormats )
        {
            for( VkSurfaceFormatKHR sf : surfaceFormats )
            {
                if( sf.format == f && sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
                {
                    surfaceFormat = sf;
                    break;
                }
            }

            if( surfaceFormat.format != VK_FORMAT_UNDEFINED )
            {
                break;
            }
        }

        if( surfaceFormat.format == VK_FORMAT_UNDEFINED )
        {
            for( VkFormat f : acceptFormats )
            {
                for( VkSurfaceFormatKHR sf : surfaceFormats )
                {
                    if( sf.format == f )
                    {
                        surfaceFormat = sf;
                        break;
                    }
                }

                if( surfaceFormat.format != VK_FORMAT_UNDEFINED )
                {
                    break;
                }
            }
        }

        if( surfaceFormat.format == VK_FORMAT_UNDEFINED )
        {
            throw RgException( RG_RESULT_GRAPHICS_API_ERROR,
                               "Failed to find a supported swapchain surface format" );
        }
    }

    {
        uint32_t presentModeCount = 0;
        r                         = vkGetPhysicalDeviceSurfacePresentModesKHR(
            physDevice, surface, &presentModeCount, nullptr );
        VK_CHECKERROR( r );

        std::vector< VkPresentModeKHR > presentModes( presentModeCount );
        r = vkGetPhysicalDeviceSurfacePresentModesKHR(
            physDevice, surface, &presentModeCount, presentModes.data() );
        VK_CHECKERROR( r );

        for( auto p : presentModes )
        {
            if( p == VK_PRESENT_MODE_MAILBOX_KHR )
            {
                hasMailbox = true;
            }

            if( p == VK_PRESENT_MODE_IMMEDIATE_KHR )
            {
                hasImmediate = true;
            }

            if( p == VK_PRESENT_MODE_FIFO_RELAXED_KHR )
            {
                presentModeVsync = p;
            }
        }

        if( hasMailbox )
        {
            presentModeImmediate = VK_PRESENT_MODE_MAILBOX_KHR;
        }
        else if( hasImmediate )
        {
            presentModeImmediate = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
        else
        {
            presentModeImmediate = VK_PRESENT_MODE_FIFO_KHR;
        }
    }
}

bool RTGL1::Swapchain::IsExtentOptimal() const
{
    if( capabilitiesDirty )
    {
        VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
            physDevice, surface, &cachedCapabilities );

        if( r == VK_ERROR_SURFACE_LOST_KHR )
        {
            return false;
        }

        VK_CHECKERROR( r );

        capabilitiesDirty = false;
    }

    return !IsNullExtent( cachedCapabilities.maxImageExtent ) &&
           !IsNullExtent( cachedCapabilities.currentExtent );
}

const VkSurfaceCapabilitiesKHR& RTGL1::Swapchain::GetCapabilities() const
{
    assert( !capabilitiesDirty );
    return cachedCapabilities;
}

void RTGL1::Swapchain::InvalidateCapabilities() const
{
    capabilitiesDirty = true;
}

VkExtent2D RTGL1::Swapchain::GetOptimalExtent() const
{
    if( capabilitiesDirty )
    {
        VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
            physDevice, surface, &cachedCapabilities );
        VK_CHECKERROR( r );

        capabilitiesDirty = false;
    }

    const VkSurfaceCapabilitiesKHR& surfCapabilities = cachedCapabilities;

    if( IsNullExtent( surfCapabilities.maxImageExtent ) ||
        IsNullExtent( surfCapabilities.currentExtent ) )
    {
        throw RgException( RG_RESULT_WRONG_FUNCTION_CALL,
                           "Surface has 0 extent. Prevent calling RTGL1 functions in that case" );
    }

    if( surfCapabilities.currentExtent.width == UINT32_MAX ||
        surfCapabilities.currentExtent.height == UINT32_MAX )
    {
        if( IsNullExtent( requestedExtent ) )
        {
            throw RgException( RG_RESULT_WRONG_FUNCTION_CALL,
                               "Surface has 0 extent. Prevent calling RTGL1 functions in that case" );
        }

        return VkExtent2D{
            std::clamp( requestedExtent.width,
                        surfCapabilities.minImageExtent.width,
                        surfCapabilities.maxImageExtent.width ),
            std::clamp( requestedExtent.height,
                        surfCapabilities.minImageExtent.height,
                        surfCapabilities.maxImageExtent.height ),
        };
    }

    return surfCapabilities.currentExtent;
}

void RTGL1::Swapchain::RequestExtent( uint32_t width, uint32_t height )
{
    requestedExtent = { width, height };
}

bool RTGL1::Swapchain::RequestVsync( bool enable )
{
    requestedVsync = enable;
    return requestedVsync != isVsync;
}

bool RTGL1::Swapchain::RequestFrameGeneratorHooks( IFrameGeneratorSwapchain* hooks )
{
    requestedFgHooks = hooks;
    return requestedFgHooks != fgHooks;
}

VkPresentModeKHR RTGL1::Swapchain::GetTargetPresentMode( bool vsync, bool frameGen ) const
{
    if( vsync )
    {
        return frameGen ? VK_PRESENT_MODE_FIFO_KHR : presentModeVsync;
    }

    if( frameGen && hasImmediate )
    {
        return VK_PRESENT_MODE_IMMEDIATE_KHR;
    }

    return presentModeImmediate;
}

void RTGL1::Swapchain::AcquireImage( VkSemaphore imageAvailableSemaphore )
{
    VkExtent2D targetExtent = GetOptimalExtent();

    if( swapchain == VK_NULL_HANDLE ||
        targetExtent != surfaceExtent ||
        requestedFgHooks != fgHooks ||
        GetTargetPresentMode( requestedVsync, requestedFgHooks != nullptr ) != currentPresentMode )
    {
        TryRecreate( targetExtent, requestedVsync, requestedFgHooks );
    }

    uint32_t recreateAttempts = 0;

    while( true )
    {
        VkResult r;
        if( fgHooks && fgHooks->IsActive() )
        {
            r = fgHooks->AcquireNextImage( device,
                                           swapchain,
                                           UINT64_MAX,
                                           imageAvailableSemaphore,
                                           &currentSwapchainIndex );
        }
        else
        {
            r = vkAcquireNextImageKHR( device,
                                       swapchain,
                                       UINT64_MAX,
                                       imageAvailableSemaphore,
                                       VK_NULL_HANDLE,
                                       &currentSwapchainIndex );
        }

        if( r == VK_SUCCESS )
        {
            break;
        }
        else if( r == VK_NOT_READY || r == VK_TIMEOUT )
        {
            std::this_thread::yield();
            continue;
        }
        else if( r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR )
        {
            InvalidateCapabilities();
            TryRecreate( GetOptimalExtent(), requestedVsync, requestedFgHooks );

            if( ++recreateAttempts > 16 )
            {
                throw RgException(
                    RG_RESULT_GRAPHICS_API_ERROR,
                    "Failed to acquire swapchain image: swapchain recreation did not help" );
            }
        }
        else
        {
            throw RgException( RG_RESULT_GRAPHICS_API_ERROR,
                               "Failed to acquire swapchain image" );
        }
    }
}

void RTGL1::Swapchain::BlitForPresent( VkCommandBuffer cmd,
                                       VkImage         srcImage,
                                       uint32_t        srcImageWidth,
                                       uint32_t        srcImageHeight,
                                       VkFilter        filter,
                                       VkImageLayout   srcImageLayout )
{
    if( std::abs( int( srcImageWidth )  - int( surfaceExtent.width  ) ) < 8 &&
        std::abs( int( srcImageHeight ) - int( surfaceExtent.height ) ) < 8 )
    {
        filter = VK_FILTER_NEAREST;
    }

    VkImageBlit region = {};

    region.srcSubresource  = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.srcOffsets[ 0 ] = { 0, 0, 0 };
    region.srcOffsets[ 1 ] = { static_cast< int32_t >( srcImageWidth ),
                               static_cast< int32_t >( srcImageHeight ),
                               1 };

    region.dstSubresource  = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.dstOffsets[ 0 ] = { 0, 0, 0 };
    region.dstOffsets[ 1 ] = { static_cast< int32_t >( surfaceExtent.width ),
                               static_cast< int32_t >( surfaceExtent.height ),
                               1 };

    VkImage       swapchainImage       = swapchainImages[ currentSwapchainIndex ];
    VkImageLayout swapchainImageLayout = ( fgHooks && fgHooks->IsActive() )
                                             ? fgHooks->GetPresentImageLayout()
                                             : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAccessFlags swapchainAccessMask  = ( fgHooks && fgHooks->IsActive() )
                                             ? fgHooks->GetPresentImageAccessMask()
                                             : 0;

    Utils::BarrierImage( cmd,
                         srcImage,
                         VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                         VK_ACCESS_TRANSFER_READ_BIT,
                         srcImageLayout,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );

    Utils::BarrierImage( cmd,
                         swapchainImage,
                         0,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

    vkCmdBlitImage( cmd,
                    srcImage,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    swapchainImage,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1,
                    &region,
                    filter );

    Utils::BarrierImage( cmd,
                         srcImage,
                         VK_ACCESS_TRANSFER_READ_BIT,
                         VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         srcImageLayout );

    Utils::BarrierImage( cmd,
                         swapchainImage,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         swapchainAccessMask,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         swapchainImageLayout );
}

void RTGL1::Swapchain::BlitPreviousForPresent( VkCommandBuffer cmd )
{
    VkImage dst = swapchainImages[ currentSwapchainIndex ];

    VkImageLayout         swapchainImageLayout = ( fgHooks && fgHooks->IsActive() )
                                                     ? fgHooks->GetPresentImageLayout()
                                                     : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAccessFlags         swapchainAccessMask  = ( fgHooks && fgHooks->IsActive() )
                                                     ? fgHooks->GetPresentImageAccessMask()
                                                     : 0;
    VkPipelineStageFlags2 swapchainDstStage    = ( fgHooks && fgHooks->IsActive() )
                                                     ? fgHooks->GetPresentImageStageMask()
                                                     : VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;

    if( lastPresentedImageIndex >= swapchainImages.size() ||
        lastPresentedImageIndex == currentSwapchainIndex )
    {
        Utils::BarrierImage( cmd,
                             dst,
                             0,
                             VK_ACCESS_TRANSFER_WRITE_BIT,
                             VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

        VkClearColorValue       clearColor = { { 0.0f, 0.0f, 0.0f, 1.0f } };
        VkImageSubresourceRange range      = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(
            cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearColor, 1, &range );

        Utils::BarrierImage( cmd,
                             dst,
                             VK_ACCESS_TRANSFER_WRITE_BIT,
                             swapchainAccessMask,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             swapchainImageLayout );
        return;
    }

    VkImage src = swapchainImages[ lastPresentedImageIndex ];

    {
        VkImageMemoryBarrier2 bs[] = {
            {
                .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .pNext               = nullptr,
                .srcStageMask        = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .srcAccessMask       = VK_ACCESS_2_NONE,
                .dstStageMask        = VK_PIPELINE_STAGE_2_COPY_BIT,
                .dstAccessMask       = VK_ACCESS_2_TRANSFER_READ_BIT,
                .oldLayout           = swapchainImageLayout,
                .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image               = src,
                .subresourceRange    = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                         .baseMipLevel   = 0,
                                         .levelCount     = 1,
                                         .baseArrayLayer = 0,
                                         .layerCount     = 1 },
            },
            {
                .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .pNext               = nullptr,
                .srcStageMask        = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .srcAccessMask       = VK_ACCESS_2_NONE,
                .dstStageMask        = VK_PIPELINE_STAGE_2_COPY_BIT,
                .dstAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image               = dst,
                .subresourceRange    = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                         .baseMipLevel   = 0,
                                         .levelCount     = 1,
                                         .baseArrayLayer = 0,
                                         .layerCount     = 1 },
            },
        };

        VkDependencyInfo info = {
            .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .pNext                    = nullptr,
            .dependencyFlags          = 0,
            .memoryBarrierCount       = 0,
            .pMemoryBarriers          = nullptr,
            .bufferMemoryBarrierCount = 0,
            .pBufferMemoryBarriers    = nullptr,
            .imageMemoryBarrierCount  = std::size( bs ),
            .pImageMemoryBarriers     = bs,
        };

        svkCmdPipelineBarrier2KHR( cmd, &info );
    }
    {
        VkImageCopy region = {
            .srcSubresource = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                .mipLevel       = 0,
                                .baseArrayLayer = 0,
                                .layerCount     = 1 },
            .srcOffset      = { 0, 0, 0 },
            .dstSubresource = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                .mipLevel       = 0,
                                .baseArrayLayer = 0,
                                .layerCount     = 1 },
            .dstOffset      = { 0, 0, 0 },
            .extent         = { surfaceExtent.width, surfaceExtent.height, 1 },
        };

        vkCmdCopyImage( cmd,
                        src,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        dst,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        1,
                        &region );
    }
    {
        VkImageMemoryBarrier2 bs[] = {
            {
                .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .pNext               = nullptr,
                .srcStageMask        = VK_PIPELINE_STAGE_2_COPY_BIT,
                .srcAccessMask       = VK_ACCESS_2_TRANSFER_READ_BIT,
                .dstStageMask        = swapchainDstStage,
                .dstAccessMask       = static_cast< VkAccessFlags2 >( swapchainAccessMask ),
                .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .newLayout           = swapchainImageLayout,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image               = src,
                .subresourceRange    = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                         .baseMipLevel   = 0,
                                         .levelCount     = 1,
                                         .baseArrayLayer = 0,
                                         .layerCount     = 1 },
            },
            {
                .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .pNext               = nullptr,
                .srcStageMask        = VK_PIPELINE_STAGE_2_COPY_BIT,
                .srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                .dstStageMask        = swapchainDstStage,
                .dstAccessMask       = static_cast< VkAccessFlags2 >( swapchainAccessMask ),
                .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout           = swapchainImageLayout,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image               = dst,
                .subresourceRange    = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                         .baseMipLevel   = 0,
                                         .levelCount     = 1,
                                         .baseArrayLayer = 0,
                                         .layerCount     = 1 },
            },
        };

        VkDependencyInfo info = {
            .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .pNext                    = nullptr,
            .dependencyFlags          = 0,
            .memoryBarrierCount       = 0,
            .pMemoryBarriers          = nullptr,
            .bufferMemoryBarrierCount = 0,
            .pBufferMemoryBarriers    = nullptr,
            .imageMemoryBarrierCount  = std::size( bs ),
            .pImageMemoryBarriers     = bs,
        };

        svkCmdPipelineBarrier2KHR( cmd, &info );
    }
}

void RTGL1::Swapchain::OnQueuePresent( VkResult queuePresentResult )
{
    if( queuePresentResult == VK_ERROR_OUT_OF_DATE_KHR || queuePresentResult == VK_SUBOPTIMAL_KHR )
    {
        InvalidateCapabilities();
        TryRecreate( GetOptimalExtent(), requestedVsync, requestedFgHooks );
    }
}

bool RTGL1::Swapchain::TryRecreate( const VkExtent2D&         newExtent,
                                    bool                      vsync,
                                    IFrameGeneratorSwapchain* newHooks )
{
    const bool             hooksChanged      = ( newHooks != fgHooks );
    const VkPresentModeKHR targetPresentMode = GetTargetPresentMode( vsync, newHooks != nullptr );

    if( swapchain != VK_NULL_HANDLE &&
        !hooksChanged &&
        surfaceExtent == newExtent &&
        currentPresentMode == targetPresentMode )
    {
        isVsync    = vsync;
        isFrameGen = ( newHooks != nullptr );
        return false;
    }

    cmdManager->WaitDeviceIdle();

    const bool     isRecreatingSameHooks = !hooksChanged;
    VkSwapchainKHR old                   = DestroyWithoutSwapchain( isRecreatingSameHooks );

    if( hooksChanged && old != VK_NULL_HANDLE )
    {
        vkDestroySwapchainKHR( device, old, nullptr );
        old = VK_NULL_HANDLE;
    }

    fgHooks = newHooks;

    Create( newExtent.width, newExtent.height, vsync, newHooks != nullptr, old );

    return true;
}

void RTGL1::Swapchain::Create( uint32_t       newWidth,
                               uint32_t       newHeight,
                               bool           vsync,
                               bool           frameGen,
                               VkSwapchainKHR oldSwapchain )
{
    this->isVsync                 = vsync;
    this->isFrameGen              = frameGen;
    this->surfaceExtent           = { newWidth, newHeight };
    this->currentPresentMode      = GetTargetPresentMode( vsync, frameGen );
    this->lastPresentedImageIndex = UINT32_MAX;

    const VkSurfaceCapabilitiesKHR& surfCapabilities = GetCapabilities();

    VkResult r;

    if( surfCapabilities.currentExtent.width != UINT32_MAX &&
        surfCapabilities.currentExtent.height != UINT32_MAX )
    {
        assert( surfaceExtent == surfCapabilities.currentExtent );
    }
    else
    {
        assert( surfCapabilities.minImageExtent.width <= surfaceExtent.width &&
                surfaceExtent.width <= surfCapabilities.maxImageExtent.width );
        assert( surfCapabilities.minImageExtent.height <= surfaceExtent.height &&
                surfaceExtent.height <= surfCapabilities.maxImageExtent.height );
    }

    assert( swapchain == VK_NULL_HANDLE );
    assert( swapchainImages.empty() );
    assert( swapchainViews.empty() );
    assert( renderFinishedSemaphores.empty() );

    uint32_t imageCount = std::max( 4U, surfCapabilities.minImageCount );
    if( surfCapabilities.maxImageCount > 0 )
    {
        imageCount = std::min( imageCount, surfCapabilities.maxImageCount );
    }

    VkSwapchainCreateInfoKHR swapchainInfo = {
        .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface          = surface,
        .minImageCount    = imageCount,
        .imageFormat      = surfaceFormat.format,
        .imageColorSpace  = surfaceFormat.colorSpace,
        .imageExtent      = surfaceExtent,
        .imageArrayLayers = 1,
        .imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform     = surfCapabilities.currentTransform,
        .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode      = currentPresentMode,
        .clipped          = VK_FALSE,
        .oldSwapchain     = oldSwapchain,
    };

    if( fgHooks != nullptr )
    {
        if( fgHooks->CreateSwapchain( swapchainInfo, &swapchain ) != VK_SUCCESS )
        {
            swapchain        = VK_NULL_HANDLE;
            fgHooks          = nullptr;
            requestedFgHooks = nullptr;
            isFrameGen       = false;
        }
    }

    if( swapchain == VK_NULL_HANDLE )
    {
        r = vkCreateSwapchainKHR( device, &swapchainInfo, nullptr, &swapchain );
        VK_CHECKERROR( r );
    }

    if( oldSwapchain != VK_NULL_HANDLE )
    {
        vkDestroySwapchainKHR( device, oldSwapchain, nullptr );
    }

    if( fgHooks && fgHooks->IsActive() )
    {
        r = fgHooks->GetSwapchainImages( device, swapchain, &imageCount, nullptr );
    }
    else
    {
        r = vkGetSwapchainImagesKHR( device, swapchain, &imageCount, nullptr );
    }
    VK_CHECKERROR( r );

    swapchainImages.resize( imageCount );
    swapchainViews.resize( imageCount );
    renderFinishedSemaphores.resize( imageCount, VK_NULL_HANDLE );

    if( fgHooks && fgHooks->IsActive() )
    {
        r = fgHooks->GetSwapchainImages( device, swapchain, &imageCount, swapchainImages.data() );
    }
    else
    {
        r = vkGetSwapchainImagesKHR( device, swapchain, &imageCount, swapchainImages.data() );
    }
    VK_CHECKERROR( r );

    for( uint32_t i = 0; i < imageCount; i++ )
    {
        VkImageViewCreateInfo viewInfo = {
            .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image            = swapchainImages[ i ],
            .viewType         = VK_IMAGE_VIEW_TYPE_2D,
            .format           = surfaceFormat.format,
            .components       = {},
            .subresourceRange = { .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                                  .baseMipLevel   = 0,
                                  .levelCount     = 1,
                                  .baseArrayLayer = 0,
                                  .layerCount     = 1 },
        };

        r = vkCreateImageView( device, &viewInfo, nullptr, &swapchainViews[ i ] );
        VK_CHECKERROR( r );

        VkSemaphoreCreateInfo semaphoreInfo = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        };
        r = vkCreateSemaphore( device, &semaphoreInfo, nullptr, &renderFinishedSemaphores[ i ] );
        VK_CHECKERROR( r );

        SET_DEBUG_NAME( device, swapchainImages[ i ], VK_OBJECT_TYPE_IMAGE, "Swapchain image" );
        SET_DEBUG_NAME(
            device, swapchainViews[ i ], VK_OBJECT_TYPE_IMAGE_VIEW, "Swapchain image view" );
        SET_DEBUG_NAME( device,
                        renderFinishedSemaphores[ i ],
                        VK_OBJECT_TYPE_SEMAPHORE,
                        "Swapchain render finished semaphore" );
    }

    VkImageLayout initialLayout = ( fgHooks && fgHooks->IsActive() )
                                      ? fgHooks->GetPresentImageLayout()
                                      : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAccessFlags initialAccess = ( fgHooks && fgHooks->IsActive() )
                                      ? fgHooks->GetPresentImageAccessMask()
                                      : 0;

    VkCommandBuffer cmd = cmdManager->StartGraphicsCmd();

    for( uint32_t i = 0; i < imageCount; i++ )
    {
        Utils::BarrierImage( cmd,
                             swapchainImages[ i ],
                             0,
                             initialAccess,
                             VK_IMAGE_LAYOUT_UNDEFINED,
                             initialLayout );
    }

    cmdManager->Submit( cmd );
    cmdManager->WaitGraphicsIdle();

    CallCreateSubscribers();
}

void RTGL1::Swapchain::Destroy()
{
    VkSwapchainKHR old = DestroyWithoutSwapchain( false );
    if( old != VK_NULL_HANDLE )
    {
        vkDestroySwapchainKHR( device, old, nullptr );
    }
}

VkSwapchainKHR RTGL1::Swapchain::DestroyWithoutSwapchain( bool isRecreating )
{
    if( fgHooks && fgHooks->IsActive() )
    {
        fgHooks->WaitForPresents();
        fgHooks->DeviceWaitIdle( device );
    }
    else
    {
        vkDeviceWaitIdle( device );
    }

    if( swapchain != VK_NULL_HANDLE )
    {
        CallDestroySubscribers();
    }

    for( VkSemaphore s : renderFinishedSemaphores )
    {
        if( s != VK_NULL_HANDLE )
        {
            vkDestroySemaphore( device, s, nullptr );
        }
    }
    renderFinishedSemaphores.clear();

    for( VkImageView v : swapchainViews )
    {
        vkDestroyImageView( device, v, nullptr );
    }

    swapchainViews.clear();
    swapchainImages.clear();
    lastPresentedImageIndex = UINT32_MAX;

    VkSwapchainKHR old = swapchain;
    swapchain          = VK_NULL_HANDLE;

    if( fgHooks && fgHooks->IsActive() && old != VK_NULL_HANDLE )
    {
        fgHooks->DestroySwapchain( old, isRecreating );
        old = VK_NULL_HANDLE;
    }

    return old;
}

void RTGL1::Swapchain::CallCreateSubscribers()
{
    for( auto& ws : subscribers )
    {
        if( auto s = ws.lock() )
        {
            s->OnSwapchainCreate( this );
        }
    }
}

void RTGL1::Swapchain::CallDestroySubscribers()
{
    for( auto& ws : subscribers )
    {
        if( auto s = ws.lock() )
        {
            s->OnSwapchainDestroy();
        }
    }
}

RTGL1::Swapchain::~Swapchain()
{
    Destroy();
}

VkResult RTGL1::Swapchain::Present( VkQueue queue, const VkPresentInfoKHR* pPresentInfo )
{
    VkResult r;
    if( fgHooks && fgHooks->IsActive() )
    {
        r = fgHooks->QueuePresent( queue, *pPresentInfo );
    }
    else
    {
        r = vkQueuePresentKHR( queue, pPresentInfo );
    }

    if( r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR )
    {
        lastPresentedImageIndex = currentSwapchainIndex;
    }

    return r;
}

bool RTGL1::Swapchain::IsFrameGenerationEnabled() const
{
    return fgHooks && fgHooks->IsActive();
}

RTGL1::IFrameGeneratorSwapchain* RTGL1::Swapchain::GetActiveFrameGeneratorHooks() const
{
    return fgHooks;
}

void RTGL1::Swapchain::Subscribe( std::shared_ptr< ISwapchainDependency > subscriber )
{
    subscribers.emplace_back( subscriber );
}

VkFormat RTGL1::Swapchain::GetSurfaceFormat() const
{
    return surfaceFormat.format;
}

uint32_t RTGL1::Swapchain::GetWidth() const
{
    return surfaceExtent.width;
}

uint32_t RTGL1::Swapchain::GetHeight() const
{
    return surfaceExtent.height;
}

uint32_t RTGL1::Swapchain::GetCurrentImageIndex() const
{
    return currentSwapchainIndex;
}

uint32_t RTGL1::Swapchain::GetImageCount() const
{
    assert( swapchainViews.size() == swapchainImages.size() );
    return uint32_t( swapchainViews.size() );
}

VkImageView RTGL1::Swapchain::GetImageView( uint32_t index ) const
{
    assert( index < swapchainViews.size() );
    return swapchainViews[ index ];
}

VkImage RTGL1::Swapchain::GetImage( uint32_t index ) const
{
    assert( index < swapchainImages.size() );
    return swapchainImages[ index ];
}

const VkImageView* RTGL1::Swapchain::GetImageViews() const
{
    if( !swapchainViews.empty() )
    {
        return swapchainViews.data();
    }

    return nullptr;
}

VkSwapchainKHR RTGL1::Swapchain::GetHandle() const
{
    assert( swapchain );
    return swapchain;
}

VkSemaphore RTGL1::Swapchain::GetCurrentRenderFinishedSemaphore() const
{
    assert( currentSwapchainIndex < renderFinishedSemaphores.size() );
    return renderFinishedSemaphores[ currentSwapchainIndex ];
}
