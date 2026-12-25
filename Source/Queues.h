#pragma once

#include <vector>
#include "Common.h"

namespace RTGL1
{

struct ExtraQueueRequests
{
    uint32_t graphics    = 0;
    uint32_t compute     = 0;
    uint32_t opticalFlow = 0;
};

class Queues
{
public:
    explicit Queues( VkPhysicalDevice          physDevice,
                     VkSurfaceKHR              surface,
                     bool                      enableFrameGeneration = false,
                     const ExtraQueueRequests& extraQueues           = {} );
    ~Queues() = default;

    Queues( const Queues& other )                  = delete;
    Queues( Queues&& other ) noexcept              = delete;
    Queues&                                operator=( const Queues& other ) = delete;
    Queues&                                operator=( Queues&& other ) noexcept = delete;

    void                                   SetDevice( VkDevice device );

    std::vector< VkDeviceQueueCreateInfo > GetDeviceQueueCreateInfos() const;

    uint32_t                               GetIndexGraphics() const;
    uint32_t                               GetIndexCompute() const;
    uint32_t                               GetIndexTransfer() const;
    uint32_t                               GetIndexPresent() const;
    uint32_t                               GetIndexImageAcquire() const;

    uint32_t                               GetSubIndexGraphics() const;
    uint32_t                               GetSubIndexCompute() const;
    uint32_t                               GetSubIndexPresent() const;
    uint32_t                               GetSubIndexImageAcquire() const;

    bool                                   HasDedicatedCompute() const;
    bool                                   IsPresentQueueAliased() const;
    bool                                   IsAcquireQueueAliased() const;

    uint32_t                               GetSlGraphicsQueueFamily() const;
    uint32_t                               GetSlGraphicsQueueIndex() const;
    uint32_t                               GetSlComputeQueueFamily() const;
    uint32_t                               GetSlComputeQueueIndex() const;
    uint32_t                               GetSlOpticalFlowQueueFamily() const;
    uint32_t                               GetSlOpticalFlowQueueIndex() const;
    bool                                   HasSlOpticalFlowQueue() const;

    VkQueue                                GetGraphics() const;
    VkQueue                                GetCompute() const;
    VkQueue                                GetTransfer() const;
    VkQueue                                GetPresentQueue() const;
    VkQueue                                GetImageAcquireQueue() const;

private:
    std::vector< VkQueueFamilyProperties > queueFamilyProperties;
    std::vector< float >                   queuePriorities[ 16 ];

    uint32_t                               indexGraphics;
    uint32_t                               indexCompute;
    uint32_t                               indexTransfer;
    uint32_t                               indexPresent;
    uint32_t                               indexAcquire;

    uint32_t                               subIndexGraphics;
    uint32_t                               subIndexCompute;
    uint32_t                               subIndexTransfer;
    uint32_t                               subIndexPresent;
    uint32_t                               subIndexAcquire;

    uint32_t                               slGraphicsFamily;
    uint32_t                               slGraphicsIndex;
    uint32_t                               slComputeFamily;
    uint32_t                               slComputeIndex;
    uint32_t                               slOpticalFlowFamily;
    uint32_t                               slOpticalFlowIndex;
    bool                                   hasSlOpticalFlow;

    uint32_t                               requestedQueueCounts[ 16 ];

    VkQueue                                graphics;
    VkQueue                                compute;
    VkQueue                                transfer;
    VkQueue                                present;
    VkQueue                                acquire;
};

}
