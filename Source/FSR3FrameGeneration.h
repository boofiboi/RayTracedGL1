#pragma once

#include <memory>

#include "FrameGenerator.h"

namespace RTGL1
{

class MemoryAllocator;
class Queues;

class FSR3FrameGeneration
    : public IFrameGenerator
    , public IFrameGeneratorSwapchain
{
public:
    FSR3FrameGeneration( VkDevice                           device,
                         VkPhysicalDevice                   physDevice,
                         std::shared_ptr< MemoryAllocator > allocator,
                         std::shared_ptr< Queues >          queues,
                         VkFormat                           backBufferFormat,
                         float                              worldScale );
    ~FSR3FrameGeneration() override;

    FSR3FrameGeneration( const FSR3FrameGeneration& )                = delete;
    FSR3FrameGeneration( FSR3FrameGeneration&& ) noexcept            = delete;
    FSR3FrameGeneration& operator=( const FSR3FrameGeneration& )     = delete;
    FSR3FrameGeneration& operator=( FSR3FrameGeneration&& ) noexcept = delete;

    bool                      IsAvailable() const override;
    IFrameGeneratorSwapchain* GetSwapchainHooks() override;

    void OnFramebuffersSizeChange( const ResolutionState& resolutionState ) override;

    void PrepareFrame( VkCommandBuffer                        cmd,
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
                       uint32_t                               frameId ) override;

    void CaptureHudless( VkCommandBuffer cmd,
                         uint32_t        frameIndex,
                         VkImage         srcImage,
                         uint32_t        width,
                         uint32_t        height ) override;

    void ConfigureFrame( VkSwapchainKHR swapchain,
                         uint32_t       frameIndex,
                         uint32_t       width,
                         uint32_t       height,
                         uint32_t       frameId,
                         bool           frameGenEnabled,
                         uint32_t       numFramesToGenerate,
                         bool           hudlessValid ) override;

    bool                  IsActive() const override;
    VkImageLayout         GetPresentImageLayout() const override;
    VkAccessFlags         GetPresentImageAccessMask() const override;
    VkPipelineStageFlags2 GetPresentImageStageMask() const override;

    VkResult CreateSwapchain( const VkSwapchainCreateInfoKHR& createInfo,
                              VkSwapchainKHR*                 outSwapchain ) override;
    void     DestroySwapchain( VkSwapchainKHR swapchain, bool isRecreating ) override;
    VkResult AcquireNextImage( VkDevice       device,
                               VkSwapchainKHR swapchain,
                               uint64_t       timeout,
                               VkSemaphore    semaphore,
                               uint32_t*      outImageIndex ) override;
    VkResult QueuePresent( VkQueue queue, const VkPresentInfoKHR& presentInfo ) override;
    VkResult GetSwapchainImages( VkDevice       device,
                                 VkSwapchainKHR swapchain,
                                 uint32_t*      pCount,
                                 VkImage*       pImages ) override;
    void     WaitForPresents() override;

private:
    struct Impl;
    std::unique_ptr< Impl > impl;
};

}
