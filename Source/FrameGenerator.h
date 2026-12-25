#pragma once

#include <memory>

#include "Framebuffers.h"

namespace RTGL1
{

class RenderResolutionHelper;

class IFrameGeneratorSwapchain
{
public:
    virtual ~IFrameGeneratorSwapchain() = default;

    virtual bool IsActive() const = 0;

    virtual VkImageLayout GetPresentImageLayout() const
    {
        return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    virtual VkAccessFlags GetPresentImageAccessMask() const
    {
        return 0;
    }
    virtual VkPipelineStageFlags2 GetPresentImageStageMask() const
    {
        return VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
    }

    virtual VkResult CreateSwapchain( const VkSwapchainCreateInfoKHR& createInfo,
                                      VkSwapchainKHR*                 outSwapchain ) = 0;
    virtual void     DestroySwapchain( VkSwapchainKHR swapchain, bool isRecreating ) = 0;

    virtual VkResult AcquireNextImage( VkDevice       device,
                                       VkSwapchainKHR swapchain,
                                       uint64_t       timeout,
                                       VkSemaphore    semaphore,
                                       uint32_t*      outImageIndex )                = 0;
    virtual VkResult QueuePresent( VkQueue queue, const VkPresentInfoKHR& presentInfo ) = 0;
    virtual VkResult GetSwapchainImages( VkDevice       device,
                                         VkSwapchainKHR swapchain,
                                         uint32_t*      pCount,
                                         VkImage*       pImages )                    = 0;

    virtual void     WaitForPresents() = 0;

    virtual VkResult DeviceWaitIdle( VkDevice device )
    {
        return vkDeviceWaitIdle( device );
    }
};

class IFrameGenerator : public IFramebuffersDependency
{
public:
    virtual bool                      IsAvailable() const = 0;
    virtual uint32_t                  GetMaxGeneratedFrames() const { return 1; }
    virtual IFrameGeneratorSwapchain* GetSwapchainHooks() = 0;

    virtual void OnFrameBegin( uint32_t frameId ) {}
    virtual void OnBeforeSubmit( uint32_t frameId ) {}
    virtual void OnAfterSubmit( uint32_t frameId ) {}

    virtual void PrepareFrame( VkCommandBuffer                        cmd,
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
                               uint32_t                               frameId ) = 0;

    virtual void CaptureHudless( VkCommandBuffer cmd,
                                 uint32_t        frameIndex,
                                 VkImage         srcImage,
                                 uint32_t        width,
                                 uint32_t        height ) = 0;

    virtual void ConfigureFrame( VkSwapchainKHR swapchain,
                                 uint32_t       frameIndex,
                                 uint32_t       width,
                                 uint32_t       height,
                                 uint32_t       frameId,
                                 bool           frameGenEnabled,
                                 uint32_t       numFramesToGenerate,
                                 bool           hudlessValid ) = 0;
};

}
