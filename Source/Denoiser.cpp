#include "Denoiser.h"

#include <cmath>
#include <cstring>
#include "Generated/ShaderCommonC.h"
#include "CmdLabel.h"
#include "LightManager.h"
#include "Utils.h"

#ifdef RG_USE_NVIDIA_NRD
#include <NRDIntegration.hpp>
#endif

RTGL1::Denoiser::Denoiser( VkInstance _instance,
                           VkDevice _device,
                           VkPhysicalDevice _physDevice,
                           uint32_t _graphicsQueueFamilyIndex,
                           std::shared_ptr< Framebuffers > _framebuffers,
                           const ShaderManager& _shaderManager,
                           const GlobalUniform& _uniform,
                           const LightManager& _lightManager )
    : instance( _instance )
    , device( _device )
    , physDevice( _physDevice )
    , queueFamilyIndex( _graphicsQueueFamilyIndex )
    , framebuffers( std::move( _framebuffers ) )
    , pipelineLayout( VK_NULL_HANDLE )
    , prepassPipeline( VK_NULL_HANDLE )
    , postprocessPipeline( VK_NULL_HANDLE )
    , renderWidth( 0 )
    , renderHeight( 0 )
    , prevJitter{}
    , currentMethod( NrdDenoiserMethod::Reblur )
    , initializedMethod( NrdDenoiserMethod::Reblur )
#ifdef RG_USE_NVIDIA_NRD
    , reblurSettings{}
    , relaxSettings{}
    , nrdInitialized( false )
#endif
{
#ifdef RG_USE_NVIDIA_NRD
    reblurSettings.maxAccumulatedFrameNum = 12;
    reblurSettings.maxFastAccumulatedFrameNum = 3;
    reblurSettings.maxStabilizedFrameNum = 0;
    reblurSettings.historyFixFrameNum = 0;
    reblurSettings.diffusePrepassBlurRadius = 30.0f;
    reblurSettings.specularPrepassBlurRadius = 50.0f;
    reblurSettings.antilagSettings.luminanceSigmaScale = 0.5f;
    reblurSettings.antilagSettings.luminanceSensitivity = 0.1f;
    reblurSettings.fastHistoryClampingSigmaScale = 2.0f;
    reblurSettings.enableAntiFirefly = false;
    reblurSettings.hitDistanceParameters.A = 3.0f / 0.025f;
    reblurSettings.hitDistanceParameters.B = 0.1f;
    reblurSettings.hitDistanceParameters.C = 20.0f;

    relaxSettings.diffusePrepassBlurRadius = 30.0f;
    relaxSettings.specularPrepassBlurRadius = 50.0f;
    relaxSettings.diffuseMaxAccumulatedFrameNum = 12;
    relaxSettings.specularMaxAccumulatedFrameNum = 18;
    relaxSettings.diffuseMaxFastAccumulatedFrameNum = 3;
    relaxSettings.specularMaxFastAccumulatedFrameNum = 3;
    relaxSettings.historyFixFrameNum = 2;
    relaxSettings.fastHistoryClampingSigmaScale = 1.2f;
    relaxSettings.confidenceDrivenRelaxationMultiplier = 0.5f;
    relaxSettings.confidenceDrivenLuminanceEdgeStoppingRelaxation = 0.5f;
    relaxSettings.atrousIterationNum = 5;
    relaxSettings.specularLobeAngleSlack = 0.35f;
    relaxSettings.roughnessEdgeStoppingRelaxation = 1.0f;
    relaxSettings.normalEdgeStoppingRelaxation = 0.3f;
    relaxSettings.luminanceEdgeStoppingRelaxation = 0.5f;
    relaxSettings.antilagSettings.accelerationAmount = 0.8f;
    relaxSettings.antilagSettings.spatialSigmaScale = 2.0f;
    relaxSettings.antilagSettings.temporalSigmaScale = 0.35f;
    relaxSettings.antilagSettings.resetAmount = 0.8f;
#endif

    VkDescriptorSetLayout setLayouts[] = {
        framebuffers->GetDescSetLayout(),
        _uniform.GetDescSetLayout(),
        _lightManager.GetDescSetLayout(),
    };

    CreatePipelineLayout( setLayouts, static_cast< uint32_t >( std::size( setLayouts ) ) );
    CreatePipelines( &_shaderManager );
}

RTGL1::Denoiser::~Denoiser()
{
#ifdef RG_USE_NVIDIA_NRD
    if( nrdInitialized )
    {
        nrdIntegration.Destroy();
        nrdInitialized = false;
    }
#endif

    vkDestroyPipelineLayout( device, pipelineLayout, nullptr );
    DestroyPipelines();
}

void RTGL1::Denoiser::SetMethod( NrdDenoiserMethod method )
{
    currentMethod = method;
}

RTGL1::NrdDenoiserMethod RTGL1::Denoiser::GetMethod() const
{
    return currentMethod;
}

#ifdef RG_USE_NVIDIA_NRD
nrd::ReblurSettings& RTGL1::Denoiser::GetReblurSettings()
{
    return reblurSettings;
}

nrd::RelaxSettings& RTGL1::Denoiser::GetRelaxSettings()
{
    return relaxSettings;
}
#endif

void RTGL1::Denoiser::RecreateNrd( uint32_t width, uint32_t height )
{
#ifdef RG_USE_NVIDIA_NRD
    if( width == 0 || height == 0 )
    {
        return;
    }

    renderWidth = width;
    renderHeight = height;

    nrd::IntegrationCreationDesc integrationDesc = {};
    constexpr const char nrdName[] = "RayTracedGL1_NRD";
    static_assert( sizeof( nrdName ) <= sizeof( integrationDesc.name ) );
    for( size_t i = 0; i < sizeof( nrdName ); ++i )
    {
        integrationDesc.name[ i ] = nrdName[ i ];
    }
    integrationDesc.resourceWidth = static_cast< uint16_t >( width );
    integrationDesc.resourceHeight = static_cast< uint16_t >( height );
    integrationDesc.queuedFrameNum = MAX_FRAMES_IN_FLIGHT;
    integrationDesc.enableWholeLifetimeDescriptorCaching = true;

    const nrd::DenoiserDesc denoiserDescs[] = {
        { 0,
          currentMethod == NrdDenoiserMethod::Reblur ? nrd::Denoiser::REBLUR_DIFFUSE_SPECULAR
                                                     : nrd::Denoiser::RELAX_DIFFUSE_SPECULAR },
    };

    nrd::InstanceCreationDesc instanceDesc = {};
    instanceDesc.denoisers = denoiserDescs;
    instanceDesc.denoisersNum = static_cast< uint32_t >( std::size( denoiserDescs ) );

    nri::QueueFamilyVKDesc queueFamily = {
        .queueNum = 1,
        .queueType = nri::QueueType::GRAPHICS,
        .familyIndex = queueFamilyIndex,
    };

    const char* instExtensions[] = {
        VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
        VK_KHR_SURFACE_EXTENSION_NAME,
#ifdef RG_USE_SURFACE_WIN32
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#endif
#ifdef RG_USE_SURFACE_WAYLAND
        VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
#endif
#ifdef RG_USE_SURFACE_XCB
        VK_KHR_XCB_SURFACE_EXTENSION_NAME,
#endif
#ifdef RG_USE_SURFACE_XLIB
        VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#endif
    };

    const char* devExtensions[] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
        VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
        VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME,
        VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
        VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
        VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME,
        VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME,
    };

    nri::DeviceCreationVKDesc devDesc = {
        .vkInstance = ( void* )instance,
        .vkDevice = ( void* )device,
        .vkPhysicalDevice = ( void* )physDevice,
        .queueFamilies = &queueFamily,
        .queueFamilyNum = 1,
        .minorVersion = 2,
    };
    devDesc.vkExtensions.instanceExtensions = instExtensions;
    devDesc.vkExtensions.instanceExtensionNum = static_cast< uint32_t >( std::size( instExtensions ) );
    devDesc.vkExtensions.deviceExtensions = devExtensions;
    devDesc.vkExtensions.deviceExtensionNum = static_cast< uint32_t >( std::size( devExtensions ) );

    nrd::Result res = nrdIntegration.RecreateVK( integrationDesc, instanceDesc, devDesc );
    if( res == nrd::Result::SUCCESS )
    {
        nrdInitialized = true;
        initializedMethod = currentMethod;
    }
    else
    {
        nrdInitialized = false;
    }
#endif
}

void RTGL1::Denoiser::Denoise( VkCommandBuffer cmd,
                               uint32_t frameIndex,
                               const std::shared_ptr< const GlobalUniform >& uniform,
                               const LightManager& lightManager,
                               RgFloat2D jitter,
                               bool resetAccumulation )
{
    typedef FramebufferImageIndex FI;

    uint32_t currentWidth = static_cast< uint32_t >( uniform->GetData()->renderWidth );
    uint32_t currentHeight = static_cast< uint32_t >( uniform->GetData()->renderHeight );

#ifdef RG_USE_NVIDIA_NRD
    if( currentWidth != renderWidth || currentHeight != renderHeight || !nrdInitialized ||
        currentMethod != initializedMethod )
    {
        RecreateNrd( currentWidth, currentHeight );
    }

    if( !nrdInitialized )
    {
        return;
    }

    uint32_t denoiserType = ( currentMethod == NrdDenoiserMethod::Reblur ) ? 0 : 1;

    {
        CmdLabel label( cmd, "NRD Prepass" );

        FI inBarriers[] = {
            FI::FB_IMAGE_INDEX_IS_SKY,
            FI::FB_IMAGE_INDEX_SURFACE_POSITION,
            FI::FB_IMAGE_INDEX_SURFACE_POSITION_PREV,
            FI::FB_IMAGE_INDEX_NORMAL,
            FI::FB_IMAGE_INDEX_NORMAL_PREV,
            FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
            FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS_PREV,
            FI::FB_IMAGE_INDEX_DEPTH_WORLD,
            FI::FB_IMAGE_INDEX_DEPTH_WORLD_PREV,
            FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
            FI::FB_IMAGE_INDEX_UNFILTERED_DIRECT,
            FI::FB_IMAGE_INDEX_UNFILTERED_INDIR,
            FI::FB_IMAGE_INDEX_UNFILTERED_SPECULAR,
            FI::FB_IMAGE_INDEX_NRD_DIFFUSE_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_SPECULAR_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS,
            FI::FB_IMAGE_INDEX_NRD_VIEW_Z,
            FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE,
            FI::FB_IMAGE_INDEX_NRD_SPEC_CONFIDENCE,
        };
        framebuffers->BarrierMultiple( cmd, frameIndex, inBarriers );

        VkDescriptorSet sets[] = {
            framebuffers->GetDescSet( frameIndex ),
            uniform->GetDescSet( frameIndex ),
            lightManager.GetDescSet( frameIndex ),
        };

        vkCmdBindDescriptorSets( cmd,
                                 VK_PIPELINE_BIND_POINT_COMPUTE,
                                 pipelineLayout,
                                 0,
                                 static_cast< uint32_t >( std::size( sets ) ),
                                 sets,
                                 0,
                                 nullptr );

        vkCmdPushConstants( cmd,
                            pipelineLayout,
                            VK_SHADER_STAGE_COMPUTE_BIT,
                            0,
                            sizeof( uint32_t ),
                            &denoiserType );

        vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, prepassPipeline );

        uint32_t wgCountX = Utils::GetWorkGroupCount( currentWidth, COMPUTE_COMPOSE_GROUP_SIZE_X );
        uint32_t wgCountY = Utils::GetWorkGroupCount( currentHeight, COMPUTE_COMPOSE_GROUP_SIZE_Y );
        vkCmdDispatch( cmd, wgCountX, wgCountY, 1 );
    }

    {
        CmdLabel label( cmd, "NRD Denoiser" );

        FI nrdInBarriers[] = {
            FI::FB_IMAGE_INDEX_NRD_DIFFUSE_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_SPECULAR_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS,
            FI::FB_IMAGE_INDEX_NRD_VIEW_Z,
            FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE,
            FI::FB_IMAGE_INDEX_NRD_SPEC_CONFIDENCE,
            FI::FB_IMAGE_INDEX_MOTION_DLSS,
            FI::FB_IMAGE_INDEX_NRD_OUT_DIFFUSE,
            FI::FB_IMAGE_INDEX_NRD_OUT_SPECULAR,
        };
        framebuffers->BarrierMultiple( cmd, frameIndex, nrdInBarriers );

        nrdIntegration.NewFrame();

        nrd::CommonSettings commonSettings = {};
        memcpy( commonSettings.viewToClipMatrix, uniform->GetData()->projection, sizeof( float ) * 16 );
        memcpy( commonSettings.viewToClipMatrixPrev, uniform->GetData()->projectionPrev, sizeof( float ) * 16 );
        for( int i : { 1, 5, 9, 13 } )
        {
            commonSettings.viewToClipMatrix[ i ]     = -commonSettings.viewToClipMatrix[ i ];
            commonSettings.viewToClipMatrixPrev[ i ] = -commonSettings.viewToClipMatrixPrev[ i ];
        }
        memcpy( commonSettings.worldToViewMatrix, uniform->GetData()->view, sizeof( float ) * 16 );
        memcpy( commonSettings.worldToViewMatrixPrev, uniform->GetData()->viewPrev, sizeof( float ) * 16 );

        commonSettings.cameraJitter[ 0 ] = jitter.data[ 0 ];
        commonSettings.cameraJitter[ 1 ] = jitter.data[ 1 ];
        commonSettings.cameraJitterPrev[ 0 ] = prevJitter.data[ 0 ];
        commonSettings.cameraJitterPrev[ 1 ] = prevJitter.data[ 1 ];

        commonSettings.resourceSize[ 0 ] = static_cast< uint16_t >( currentWidth );
        commonSettings.resourceSize[ 1 ] = static_cast< uint16_t >( currentHeight );
        commonSettings.resourceSizePrev[ 0 ] = static_cast< uint16_t >( currentWidth );
        commonSettings.resourceSizePrev[ 1 ] = static_cast< uint16_t >( currentHeight );
        commonSettings.rectSize[ 0 ] = static_cast< uint16_t >( currentWidth );
        commonSettings.rectSize[ 1 ] = static_cast< uint16_t >( currentHeight );
        commonSettings.rectSizePrev[ 0 ] = static_cast< uint16_t >( currentWidth );
        commonSettings.rectSizePrev[ 1 ] = static_cast< uint16_t >( currentHeight );

        commonSettings.motionVectorScale[ 0 ] = 1.0f;
        commonSettings.motionVectorScale[ 1 ] = 1.0f;
        commonSettings.motionVectorScale[ 2 ] = 1.0f;
        commonSettings.isMotionVectorInWorldSpace = false;

        const bool hasChangedLights =
            uniform->GetData()->frameId != 0 &&
            ( uniform->GetData()->changedLightCountCur > 0 ||
              uniform->GetData()->changedLightCountPrev > 0 );

        commonSettings.timeDeltaBetweenFrames = std::max( uniform->GetData()->timeDelta * 1000.0f, 0.0f );
        commonSettings.frameIndex = uniform->GetData()->frameId;
        commonSettings.isHistoryConfidenceAvailable = hasChangedLights;
        commonSettings.accumulationMode =
            resetAccumulation ? nrd::AccumulationMode::RESTART : nrd::AccumulationMode::CONTINUE;

        nrdIntegration.SetCommonSettings( commonSettings );

        if( currentMethod == NrdDenoiserMethod::Reblur )
        {
            nrdIntegration.SetDenoiserSettings( 0, &reblurSettings );
        }
        else
        {
            nrdIntegration.SetDenoiserSettings( 0, &relaxSettings );
        }

        nrd::ResourceSnapshot snapshot = {};

        auto setupResource = [ & ]( nrd::ResourceType type, FramebufferImageIndex fbIndex ) {
            auto [ img, view, fmt ] = framebuffers->GetImageHandles( fbIndex, frameIndex );
            nrd::Resource r = {};
            r.vk.image = ( uint64_t )img;
            r.vk.format = ( int32_t )fmt;
            r.state.layout = nri::Layout::GENERAL;
            r.state.stages = nri::StageBits::COMPUTE_SHADER;
            r.state.access = nri::AccessBits::SHADER_RESOURCE_STORAGE;
            snapshot.SetResource( type, r );
        };

        setupResource( nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_DIFFUSE_HIT_DIST );
        setupResource( nrd::ResourceType::IN_SPEC_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_SPECULAR_HIT_DIST );
        setupResource( nrd::ResourceType::IN_NORMAL_ROUGHNESS, FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS );
        setupResource( nrd::ResourceType::IN_VIEWZ, FI::FB_IMAGE_INDEX_NRD_VIEW_Z );
        setupResource( nrd::ResourceType::IN_MV, FI::FB_IMAGE_INDEX_MOTION_DLSS );
        if( hasChangedLights )
        {
            setupResource( nrd::ResourceType::IN_DIFF_CONFIDENCE, FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE );
            setupResource( nrd::ResourceType::IN_SPEC_CONFIDENCE, FI::FB_IMAGE_INDEX_NRD_SPEC_CONFIDENCE );
        }
        setupResource( nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_OUT_DIFFUSE );
        setupResource( nrd::ResourceType::OUT_SPEC_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_OUT_SPECULAR );

        snapshot.restoreInitialState = true;

        nri::CommandBufferVKDesc cbDesc = {
            .vkCommandBuffer = ( void* )cmd,
            .queueType = nri::QueueType::GRAPHICS,
        };

        nrd::Identifier denoiserId = 0;
        nrdIntegration.DenoiseVK( &denoiserId, 1, cbDesc, snapshot );
    }

    {
        CmdLabel label( cmd, "NRD Postprocess" );

        FI outBarriers[] = {
            FI::FB_IMAGE_INDEX_NRD_OUT_DIFFUSE,
            FI::FB_IMAGE_INDEX_NRD_OUT_SPECULAR,
            FI::FB_IMAGE_INDEX_ALBEDO,
            FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
            FI::FB_IMAGE_INDEX_THROUGHPUT,
            FI::FB_IMAGE_INDEX_GLASS_REFLECTION,
            FI::FB_IMAGE_INDEX_IS_SKY,
            FI::FB_IMAGE_INDEX_ACID_FOG_R_T,
            FI::FB_IMAGE_INDEX_PRE_FINAL,
            FI::FB_IMAGE_INDEX_HISTOGRAM_INPUT,
        };
        framebuffers->BarrierMultiple( cmd, frameIndex, outBarriers );

        VkDescriptorSet sets[] = {
            framebuffers->GetDescSet( frameIndex ),
            uniform->GetDescSet( frameIndex ),
            lightManager.GetDescSet( frameIndex ),
        };

        vkCmdBindDescriptorSets( cmd,
                                 VK_PIPELINE_BIND_POINT_COMPUTE,
                                 pipelineLayout,
                                 0,
                                 static_cast< uint32_t >( std::size( sets ) ),
                                 sets,
                                 0,
                                 nullptr );

        vkCmdPushConstants( cmd,
                            pipelineLayout,
                            VK_SHADER_STAGE_COMPUTE_BIT,
                            0,
                            sizeof( uint32_t ),
                            &denoiserType );

        vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, postprocessPipeline );

        uint32_t wgCountX = Utils::GetWorkGroupCount( currentWidth, COMPUTE_COMPOSE_GROUP_SIZE_X );
        uint32_t wgCountY = Utils::GetWorkGroupCount( currentHeight, COMPUTE_COMPOSE_GROUP_SIZE_Y );
        vkCmdDispatch( cmd, wgCountX, wgCountY, 1 );

        FI postBarriers[] = {
            FI::FB_IMAGE_INDEX_PRE_FINAL,
            FI::FB_IMAGE_INDEX_HISTOGRAM_INPUT,
        };
        framebuffers->BarrierMultiple( cmd, frameIndex, postBarriers );
    }

    prevJitter = jitter;
#endif
}

void RTGL1::Denoiser::OnShaderReload( const ShaderManager* shaderManager )
{
    DestroyPipelines();
    CreatePipelines( shaderManager );
}

void RTGL1::Denoiser::OnFramebuffersSizeChange( const ResolutionState& resolutionState )
{
    RecreateNrd( resolutionState.renderWidth, resolutionState.renderHeight );
}

void RTGL1::Denoiser::CreatePipelineLayout( VkDescriptorSetLayout* pSetLayouts, uint32_t setLayoutCount )
{
    VkPushConstantRange pushConst = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = sizeof( uint32_t ),
    };

    VkPipelineLayoutCreateInfo plLayoutInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = setLayoutCount,
        .pSetLayouts = pSetLayouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pushConst,
    };

    VkResult r = vkCreatePipelineLayout( device, &plLayoutInfo, nullptr, &pipelineLayout );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME( device, pipelineLayout, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "NRD Denoiser pipeline layout" );
}

void RTGL1::Denoiser::DestroyPipelines()
{
    if( prepassPipeline != VK_NULL_HANDLE )
    {
        vkDestroyPipeline( device, prepassPipeline, nullptr );
        prepassPipeline = VK_NULL_HANDLE;
    }
    if( postprocessPipeline != VK_NULL_HANDLE )
    {
        vkDestroyPipeline( device, postprocessPipeline, nullptr );
        postprocessPipeline = VK_NULL_HANDLE;
    }
}

void RTGL1::Denoiser::CreatePipelines( const ShaderManager* shaderManager )
{
    {
        VkComputePipelineCreateInfo plInfo = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = shaderManager->GetStageInfo( "CNrdPrepass" ),
            .layout = pipelineLayout,
        };

        VkResult r = vkCreateComputePipelines( device, VK_NULL_HANDLE, 1, &plInfo, nullptr, &prepassPipeline );
        VK_CHECKERROR( r );
        SET_DEBUG_NAME( device, prepassPipeline, VK_OBJECT_TYPE_PIPELINE, "NRD Prepass pipeline" );
    }

    {
        VkComputePipelineCreateInfo plInfo = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = shaderManager->GetStageInfo( "CNrdPostprocess" ),
            .layout = pipelineLayout,
        };

        VkResult r = vkCreateComputePipelines( device, VK_NULL_HANDLE, 1, &plInfo, nullptr, &postprocessPipeline );
        VK_CHECKERROR( r );
        SET_DEBUG_NAME( device, postprocessPipeline, VK_OBJECT_TYPE_PIPELINE, "NRD Postprocess pipeline" );
    }
}
