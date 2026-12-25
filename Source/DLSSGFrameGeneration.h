#pragma once

#include <memory>
#include <string>
#include <vector>

#include "FrameGenerator.h"
#include "Queues.h"

namespace RTGL1
{

class MemoryAllocator;

class DLSSGFrameGeneration
    : public IFrameGenerator
    , public IFrameGeneratorSwapchain
{
public:
    DLSSGFrameGeneration();
    ~DLSSGFrameGeneration() override;

    DLSSGFrameGeneration( const DLSSGFrameGeneration& )                = delete;
    DLSSGFrameGeneration( DLSSGFrameGeneration&& ) noexcept            = delete;
    DLSSGFrameGeneration& operator=( const DLSSGFrameGeneration& )     = delete;
    DLSSGFrameGeneration& operator=( DLSSGFrameGeneration&& ) noexcept = delete;

    bool InitPreInstance( const char* pAppGuid );
    bool IsLoaded() const;

    const std::vector< std::string >& GetRequiredInstanceExtensions() const;
    const std::vector< std::string >& GetRequiredDeviceExtensions() const;
    const std::vector< std::string >& GetRequiredFeatures12() const;
    const std::vector< std::string >& GetRequiredFeatures13() const;
    bool                              RequiresOpticalFlowFeature() const;
    ExtraQueueRequests                GetExtraQueueRequests() const;

    bool InitDevice( VkInstance                         instance,
                     VkPhysicalDevice                   physDevice,
                     VkDevice                           device,
                     const Queues&                      queues,
                     std::shared_ptr< MemoryAllocator > allocator,
                     VkFormat                           backBufferFormat );
    void SetBackBufferFormat( VkFormat backBufferFormat );

    VkSurfaceKHR CreateWin32Surface( VkInstance instance, void* hinstance, void* hwnd );
    void         DestroySurface( VkInstance instance, VkSurfaceKHR surface );
    bool         OwnsSurface() const;

    void Shutdown();

    bool                      IsAvailable() const override;
    uint32_t                  GetMaxGeneratedFrames() const override;
    IFrameGeneratorSwapchain* GetSwapchainHooks() override;

    void OnFramebuffersSizeChange( const ResolutionState& resolutionState ) override;

    void OnFrameBegin( uint32_t frameId ) override;
    void OnBeforeSubmit( uint32_t frameId ) override;
    void OnAfterSubmit( uint32_t frameId ) override;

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
    VkResult DeviceWaitIdle( VkDevice device ) override;

private:
    struct Impl;
    std::unique_ptr< Impl > impl;
};

}
