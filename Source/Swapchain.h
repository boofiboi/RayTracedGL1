#pragma once

#include <list>
#include <vector>

#include "Common.h"
#include "CommandBufferManager.h"
#include "ISwapchainDependency.h"

namespace RTGL1
{

class IFrameGeneratorSwapchain;

class Swapchain
{
public:
    Swapchain( VkDevice                                device,
               VkSurfaceKHR                            surface,
               VkPhysicalDevice                        physDevice,
               std::shared_ptr< CommandBufferManager > cmdManager );
    ~Swapchain();

    Swapchain( const Swapchain& other )     = delete;
    Swapchain( Swapchain&& other ) noexcept = delete;
    Swapchain& operator=( const Swapchain& other ) = delete;
    Swapchain& operator=( Swapchain&& other ) noexcept = delete;

    bool       RequestVsync( bool enable );
    bool       RequestFrameGeneratorHooks( IFrameGeneratorSwapchain* hooks );
    void       RequestExtent( uint32_t width, uint32_t height );

    void       AcquireImage( VkSemaphore imageAvailableSemaphore );
    VkResult   Present( VkQueue queue, const VkPresentInfoKHR* pPresentInfo );
    void       BlitForPresent( VkCommandBuffer cmd,
                               VkImage         srcImage,
                               uint32_t        srcImageWidth,
                               uint32_t        srcImageHeight,
                               VkFilter        filter,
                               VkImageLayout   srcImageLayout = VK_IMAGE_LAYOUT_GENERAL );
    void       BlitPreviousForPresent( VkCommandBuffer cmd );
    void       OnQueuePresent( VkResult queuePresentResult );

    void Subscribe( std::shared_ptr< ISwapchainDependency > subscriber );

    VkFormat                  GetSurfaceFormat() const;
    uint32_t                  GetWidth() const;
    uint32_t                  GetHeight() const;
    uint32_t                  GetCurrentImageIndex() const;
    uint32_t                  GetImageCount() const;
    VkImageView               GetImageView( uint32_t index ) const;
    VkImage                   GetImage( uint32_t index ) const;
    const VkImageView*        GetImageViews() const;
    VkSwapchainKHR            GetHandle() const;
    VkSemaphore               GetCurrentRenderFinishedSemaphore() const;

    bool                      IsExtentOptimal() const;
    bool                      IsFrameGenerationEnabled() const;
    IFrameGeneratorSwapchain* GetActiveFrameGeneratorHooks() const;

private:
    VkExtent2D                      GetOptimalExtent() const;
    const VkSurfaceCapabilitiesKHR& GetCapabilities() const;
    void                            InvalidateCapabilities() const;

    VkPresentModeKHR GetTargetPresentMode( bool vsync, bool frameGen ) const;
    bool             TryRecreate( const VkExtent2D&         newExtent,
                                  bool                      vsync,
                                  IFrameGeneratorSwapchain* newHooks );

    void           Create( uint32_t       newWidth,
                           uint32_t       newHeight,
                           bool           vsync,
                           bool           frameGen,
                           VkSwapchainKHR oldSwapchain = VK_NULL_HANDLE );
    void           Destroy();
    VkSwapchainKHR DestroyWithoutSwapchain( bool isRecreating );

    void           CallCreateSubscribers();
    void           CallDestroySubscribers();

private:
    VkDevice                                           device;
    VkSurfaceKHR                                       surface;
    VkPhysicalDevice                                   physDevice;
    std::shared_ptr< CommandBufferManager >            cmdManager;
    IFrameGeneratorSwapchain*                          fgHooks;
    IFrameGeneratorSwapchain*                          requestedFgHooks;

    VkSurfaceFormatKHR                                 surfaceFormat;
    VkPresentModeKHR                                   presentModeVsync;
    VkPresentModeKHR                                   presentModeImmediate;
    VkPresentModeKHR                                   currentPresentMode;
    bool                                               hasMailbox;
    bool                                               hasImmediate;

    bool                                               requestedVsync;
    VkExtent2D                                         requestedExtent;
    VkExtent2D                                         surfaceExtent;
    bool                                               isVsync;
    bool                                               isFrameGen;

    VkSwapchainKHR                                     swapchain;
    std::vector< VkImage >                             swapchainImages;
    std::vector< VkImageView >                         swapchainViews;
    std::vector< VkSemaphore >                         renderFinishedSemaphores;

    uint32_t                                           currentSwapchainIndex;
    uint32_t                                           lastPresentedImageIndex;

    mutable VkSurfaceCapabilitiesKHR                   cachedCapabilities;
    mutable bool                                       capabilitiesDirty;

    std::list< std::weak_ptr< ISwapchainDependency > > subscribers;
};

}
