#include "Queues.h"
#include <algorithm>

using namespace RTGL1;

uint32_t Queues::GetIndexGraphics() const
{
    return indexGraphics;
}

uint32_t Queues::GetIndexCompute() const
{
    return indexCompute;
}

uint32_t Queues::GetIndexTransfer() const
{
    return indexTransfer;
}

uint32_t Queues::GetIndexPresent() const
{
    return indexPresent;
}

uint32_t Queues::GetIndexImageAcquire() const
{
    return indexAcquire;
}

uint32_t Queues::GetSubIndexGraphics() const
{
    return subIndexGraphics;
}

uint32_t Queues::GetSubIndexCompute() const
{
    return subIndexCompute;
}

uint32_t Queues::GetSubIndexPresent() const
{
    return subIndexPresent;
}

uint32_t Queues::GetSubIndexImageAcquire() const
{
    return subIndexAcquire;
}

bool Queues::HasDedicatedCompute() const
{
    return !( indexCompute == indexGraphics && subIndexCompute == subIndexGraphics );
}

bool Queues::IsPresentQueueAliased() const
{
    return ( indexPresent == indexGraphics && subIndexPresent == subIndexGraphics ) ||
           ( indexPresent == indexCompute && subIndexPresent == subIndexCompute ) ||
           ( indexPresent == indexTransfer && subIndexPresent == subIndexTransfer );
}

bool Queues::IsAcquireQueueAliased() const
{
    return ( indexAcquire == indexGraphics && subIndexAcquire == subIndexGraphics ) ||
           ( indexAcquire == indexCompute && subIndexAcquire == subIndexCompute ) ||
           ( indexAcquire == indexTransfer && subIndexAcquire == subIndexTransfer ) ||
           ( indexAcquire == indexPresent && subIndexAcquire == subIndexPresent );
}

uint32_t Queues::GetSlGraphicsQueueFamily() const
{
    return slGraphicsFamily;
}

uint32_t Queues::GetSlGraphicsQueueIndex() const
{
    return slGraphicsIndex;
}

uint32_t Queues::GetSlComputeQueueFamily() const
{
    return slComputeFamily;
}

uint32_t Queues::GetSlComputeQueueIndex() const
{
    return slComputeIndex;
}

uint32_t Queues::GetSlOpticalFlowQueueFamily() const
{
    return slOpticalFlowFamily;
}

uint32_t Queues::GetSlOpticalFlowQueueIndex() const
{
    return slOpticalFlowIndex;
}

bool Queues::HasSlOpticalFlowQueue() const
{
    return hasSlOpticalFlow;
}

VkQueue Queues::GetGraphics() const
{
    return graphics;
}

VkQueue Queues::GetCompute() const
{
    return compute;
}

VkQueue Queues::GetTransfer() const
{
    return transfer;
}

VkQueue Queues::GetPresentQueue() const
{
    return present;
}

VkQueue Queues::GetImageAcquireQueue() const
{
    return acquire;
}

Queues::Queues( VkPhysicalDevice          physDevice,
                VkSurfaceKHR              surface,
                bool                      enableFrameGeneration,
                const ExtraQueueRequests& extraQueues )
    : indexGraphics( UINT32_MAX )
    , indexCompute( UINT32_MAX )
    , indexTransfer( UINT32_MAX )
    , indexPresent( UINT32_MAX )
    , indexAcquire( UINT32_MAX )
    , subIndexGraphics( 0 )
    , subIndexCompute( 0 )
    , subIndexTransfer( 0 )
    , subIndexPresent( 0 )
    , subIndexAcquire( 0 )
    , slGraphicsFamily( 0 )
    , slGraphicsIndex( 0 )
    , slComputeFamily( 0 )
    , slComputeIndex( 0 )
    , slOpticalFlowFamily( 0 )
    , slOpticalFlowIndex( 0 )
    , hasSlOpticalFlow( false )
    , requestedQueueCounts{}
    , graphics( VK_NULL_HANDLE )
    , compute( VK_NULL_HANDLE )
    , transfer( VK_NULL_HANDLE )
    , present( VK_NULL_HANDLE )
    , acquire( VK_NULL_HANDLE )
{
    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties( physDevice, &queueFamilyCount, nullptr );
    assert( queueFamilyCount > 0 );

    queueFamilyProperties.resize( queueFamilyCount );
    vkGetPhysicalDeviceQueueFamilyProperties(
        physDevice, &queueFamilyCount, queueFamilyProperties.data() );

    uint32_t dedicatedCompute  = UINT32_MAX;
    uint32_t dedicatedTransfer = UINT32_MAX;
    uint32_t opticalFlowFamily = UINT32_MAX;

    std::vector< VkBool32 > presentSupported( queueFamilyCount, VK_FALSE );

    for( uint32_t i = 0; i < queueFamilyProperties.size(); i++ )
    {
        auto flags = queueFamilyProperties[ i ].queueFlags;

        if( surface != VK_NULL_HANDLE )
        {
            VkResult r = vkGetPhysicalDeviceSurfaceSupportKHR(
                physDevice, i, surface, &presentSupported[ i ] );
            VK_CHECKERROR( r );
        }
#ifdef RG_USE_SURFACE_WIN32
        else
        {
            presentSupported[ i ] = vkGetPhysicalDeviceWin32PresentationSupportKHR( physDevice, i );
        }
#endif

        if( indexGraphics == UINT32_MAX && ( flags & VK_QUEUE_GRAPHICS_BIT ) != 0 &&
            ( flags & VK_QUEUE_COMPUTE_BIT ) != 0 && ( flags & VK_QUEUE_TRANSFER_BIT ) != 0 &&
            presentSupported[ i ] )
        {
            indexGraphics = i;
        }

        if( ( flags & VK_QUEUE_GRAPHICS_BIT ) == 0 && ( flags & VK_QUEUE_COMPUTE_BIT ) != 0 )
        {
            dedicatedCompute = i;
        }

        if( ( flags & VK_QUEUE_GRAPHICS_BIT ) == 0 && ( flags & VK_QUEUE_COMPUTE_BIT ) == 0 &&
            ( flags & VK_QUEUE_TRANSFER_BIT ) != 0 )
        {
            dedicatedTransfer = i;
        }

#ifdef VK_QUEUE_OPTICAL_FLOW_BIT_NV
        if( opticalFlowFamily == UINT32_MAX && ( flags & VK_QUEUE_OPTICAL_FLOW_BIT_NV ) != 0 )
        {
            opticalFlowFamily = i;
        }
#endif
    }

    assert( indexGraphics != UINT32_MAX );

    uint32_t allocated[ 16 ] = {};

    auto takeQueue = [ & ]( uint32_t family ) -> uint32_t {
        if( family < 16 && allocated[ family ] < queueFamilyProperties[ family ].queueCount )
        {
            return allocated[ family ]++;
        }
        return 0;
    };

    if( !enableFrameGeneration )
    {
        indexCompute  = ( dedicatedCompute != UINT32_MAX ) ? dedicatedCompute : indexGraphics;
        indexTransfer = ( dedicatedTransfer != UINT32_MAX ) ? dedicatedTransfer : indexGraphics;
        indexPresent  = indexGraphics;
        indexAcquire  = indexGraphics;

        subIndexGraphics = takeQueue( indexGraphics );
        subIndexCompute  = ( indexCompute != indexGraphics ) ? takeQueue( indexCompute ) : subIndexGraphics;
        subIndexTransfer = ( indexTransfer != indexGraphics && indexTransfer != indexCompute )
                               ? takeQueue( indexTransfer )
                               : subIndexGraphics;
        subIndexPresent  = subIndexGraphics;
        subIndexAcquire  = subIndexGraphics;
    }
    else
    {
        subIndexGraphics = takeQueue( indexGraphics );

        if( dedicatedTransfer != UINT32_MAX )
        {
            indexTransfer    = dedicatedTransfer;
            subIndexTransfer = takeQueue( dedicatedTransfer );
        }
        else
        {
            indexTransfer    = indexGraphics;
            subIndexTransfer = takeQueue( indexGraphics );
        }

        if( dedicatedCompute != UINT32_MAX )
        {
            indexCompute    = dedicatedCompute;
            subIndexCompute = takeQueue( dedicatedCompute );
        }
        else
        {
            indexCompute    = indexGraphics;
            subIndexCompute = takeQueue( indexGraphics );
        }

        indexPresent    = UINT32_MAX;
        subIndexPresent = 0;

        if( allocated[ indexGraphics ] < queueFamilyProperties[ indexGraphics ].queueCount &&
            presentSupported[ indexGraphics ] )
        {
            indexPresent    = indexGraphics;
            subIndexPresent = takeQueue( indexGraphics );
        }

        if( indexPresent == UINT32_MAX )
        {
            for( uint32_t i = 0; i < queueFamilyCount; i++ )
            {
                if( i == indexGraphics || i == indexTransfer || i == opticalFlowFamily )
                {
                    continue;
                }
                if( !presentSupported[ i ] )
                {
                    continue;
                }
                if( ( queueFamilyProperties[ i ].queueFlags &
                      ( VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT ) ) !=
                    ( VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT ) )
                {
                    continue;
                }
                if( allocated[ i ] >= queueFamilyProperties[ i ].queueCount )
                {
                    continue;
                }

                indexPresent    = i;
                subIndexPresent = takeQueue( i );
                break;
            }
        }

        if( indexPresent == UINT32_MAX )
        {
            for( uint32_t i = 0; i < queueFamilyCount; i++ )
            {
                if( i == indexGraphics || i == indexTransfer || i == opticalFlowFamily )
                {
                    continue;
                }
                if( !presentSupported[ i ] )
                {
                    continue;
                }
                if( ( queueFamilyProperties[ i ].queueFlags & VK_QUEUE_TRANSFER_BIT ) == 0 )
                {
                    continue;
                }
                if( allocated[ i ] >= queueFamilyProperties[ i ].queueCount )
                {
                    continue;
                }

                indexPresent    = i;
                subIndexPresent = takeQueue( i );
                break;
            }
        }

        if( indexPresent == UINT32_MAX )
        {
            indexPresent    = indexGraphics;
            subIndexPresent = takeQueue( indexGraphics );
        }

        indexAcquire    = UINT32_MAX;
        subIndexAcquire = 0;

        for( uint32_t i = 0; i < queueFamilyCount; i++ )
        {
            if( i == indexGraphics || i == indexTransfer || i == indexCompute ||
                i == indexPresent || i == opticalFlowFamily )
            {
                continue;
            }
            if( allocated[ i ] >= queueFamilyProperties[ i ].queueCount )
            {
                continue;
            }

            indexAcquire    = i;
            subIndexAcquire = takeQueue( i );
            break;
        }

        if( indexAcquire == UINT32_MAX && dedicatedTransfer != UINT32_MAX &&
            allocated[ dedicatedTransfer ] < queueFamilyProperties[ dedicatedTransfer ].queueCount )
        {
            indexAcquire    = dedicatedTransfer;
            subIndexAcquire = takeQueue( dedicatedTransfer );
        }

        if( indexAcquire == UINT32_MAX &&
            allocated[ indexCompute ] < queueFamilyProperties[ indexCompute ].queueCount )
        {
            indexAcquire    = indexCompute;
            subIndexAcquire = takeQueue( indexCompute );
        }

        if( indexAcquire == UINT32_MAX )
        {
            indexAcquire    = indexGraphics;
            subIndexAcquire = takeQueue( indexGraphics );
        }
    }

    slGraphicsFamily = indexGraphics;
    slGraphicsIndex  = subIndexGraphics;
    if( extraQueues.graphics > 0 )
    {
        uint32_t avail = ( allocated[ indexGraphics ] < queueFamilyProperties[ indexGraphics ].queueCount )
                             ? ( queueFamilyProperties[ indexGraphics ].queueCount - allocated[ indexGraphics ] )
                             : 0;
        if( avail >= extraQueues.graphics )
        {
            slGraphicsIndex = allocated[ indexGraphics ];
            allocated[ indexGraphics ] += extraQueues.graphics;
        }
    }

    slComputeFamily = indexCompute;
    slComputeIndex  = subIndexCompute;
    if( extraQueues.compute > 0 )
    {
        uint32_t avail = ( allocated[ indexCompute ] < queueFamilyProperties[ indexCompute ].queueCount )
                             ? ( queueFamilyProperties[ indexCompute ].queueCount - allocated[ indexCompute ] )
                             : 0;
        if( avail >= extraQueues.compute )
        {
            slComputeIndex = allocated[ indexCompute ];
            allocated[ indexCompute ] += extraQueues.compute;
        }
    }

    if( extraQueues.opticalFlow > 0 && opticalFlowFamily != UINT32_MAX &&
        opticalFlowFamily < 16 && allocated[ opticalFlowFamily ] == 0 &&
        queueFamilyProperties[ opticalFlowFamily ].queueCount >= extraQueues.opticalFlow )
    {
        slOpticalFlowFamily            = opticalFlowFamily;
        slOpticalFlowIndex             = 0;
        allocated[ opticalFlowFamily ] = extraQueues.opticalFlow;
        hasSlOpticalFlow               = true;
    }

    for( uint32_t i = 0; i < queueFamilyProperties.size() && i < 16; i++ )
    {
        requestedQueueCounts[ i ] =
            std::min( allocated[ i ], queueFamilyProperties[ i ].queueCount );
    }

    for( uint32_t i = 0; i < queueFamilyProperties.size() && i < 16; i++ )
    {
        if( requestedQueueCounts[ i ] > 0 )
        {
            queuePriorities[ i ].assign( requestedQueueCounts[ i ], 1.0f );
        }
    }
}

void Queues::SetDevice( VkDevice device )
{
    vkGetDeviceQueue( device, indexGraphics, subIndexGraphics, &graphics );
    vkGetDeviceQueue( device, indexCompute, subIndexCompute, &compute );
    vkGetDeviceQueue( device, indexTransfer, subIndexTransfer, &transfer );
    vkGetDeviceQueue( device, indexPresent, subIndexPresent, &present );
    vkGetDeviceQueue( device, indexAcquire, subIndexAcquire, &acquire );
}

std::vector< VkDeviceQueueCreateInfo > Queues::GetDeviceQueueCreateInfos() const
{
    std::vector< VkDeviceQueueCreateInfo > infos;

    for( uint32_t i = 0; i < queueFamilyProperties.size() && i < 16; i++ )
    {
        if( requestedQueueCounts[ i ] > 0 )
        {
            VkDeviceQueueCreateInfo info = {
                .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                .queueFamilyIndex = i,
                .queueCount       = requestedQueueCounts[ i ],
                .pQueuePriorities = queuePriorities[ i ].data(),
            };
            infos.push_back( info );
        }
    }

    return infos;
}
