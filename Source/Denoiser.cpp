#include "Denoiser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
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
                           std::shared_ptr< MemoryAllocator > _allocator,
                           std::shared_ptr< Framebuffers > _framebuffers,
                           const ShaderManager& _shaderManager,
                           const GlobalUniform& _uniform,
                           const LightManager& _lightManager )
    : instance( _instance )
    , device( _device )
    , physDevice( _physDevice )
    , queueFamilyIndex( _graphicsQueueFamilyIndex )
    , framebuffers( std::move( _framebuffers ) )
    , glassPresenceMapped{}
    , glassPresenceDescSetLayout( VK_NULL_HANDLE )
    , glassPresenceDescPool( VK_NULL_HANDLE )
    , glassPresenceDescSets{}
    , glassActiveCountdown( 0 )
    , pipelineLayout( VK_NULL_HANDLE )
    , prepassPipeline( VK_NULL_HANDLE )
    , postprocessPipeline( VK_NULL_HANDLE )
    , renderWidth( 0 )
    , renderHeight( 0 )
    , prevJitter{}
    , currentMethod( NrdDenoiserMethod::Relax )
    , initializedMethod( NrdDenoiserMethod::Relax )
    , adaptiveAccumulation( true )
    , smoothedFrameTimeSec( 1.0f / 60.0f )
#ifdef RG_USE_NVIDIA_NRD
    , reblurSettings{}
    , relaxSettings{}
    , indirReblurSettings{}
    , indirRelaxSettings{}
    , glassReflReblurSettings{}
    , glassReflRelaxSettings{}
    , sigmaSettings{}
    , nrdInitialized( false )
    , needsClearAndRestart( true )
    , prevHasSun( false )
    , prevGlassEnabled( false )
#endif
{
#ifdef RG_USE_NVIDIA_NRD
    reblurSettings.maxAccumulatedFrameNum = 25;
    reblurSettings.maxFastAccumulatedFrameNum = 5;
    reblurSettings.maxStabilizedFrameNum = 25;
    reblurSettings.historyFixFrameNum = 1;
    reblurSettings.historyFixBasePixelStride = 4;
    reblurSettings.historyFixAlternatePixelStride = 4;
    reblurSettings.minBlurRadius = 1.0f;
    reblurSettings.maxBlurRadius = 12.0f;
    reblurSettings.convergenceSettings.s = 2.0f;
    reblurSettings.convergenceSettings.b = 0.7f;
    reblurSettings.diffusePrepassBlurRadius = 15.0f;
    reblurSettings.specularPrepassBlurRadius = 30.0f;
    reblurSettings.usePrepassOnlyForSpecularMotionEstimation = true;
    reblurSettings.minHitDistanceWeight = 0.002f;
    reblurSettings.antilagSettings.luminanceSigmaScale = 2.0f;
    reblurSettings.antilagSettings.luminanceSensitivity = 3.0f;
    reblurSettings.fastHistoryClampingSigmaScale = 1.5f;
    reblurSettings.enableAntiFirefly = true;
    reblurSettings.responsiveAccumulationSettings.roughnessThreshold = 0.1f;
    reblurSettings.responsiveAccumulationSettings.minAccumulatedFrameNum = 2;
    reblurSettings.minMaterialForDiffuse = 2.0f;
    reblurSettings.minMaterialForSpecular = 1.0f;
    reblurSettings.hitDistanceParameters.A = 3.0f / 0.025f;
    reblurSettings.hitDistanceParameters.B = 0.1f;
    reblurSettings.hitDistanceParameters.C = 20.0f;

    relaxSettings.diffusePrepassBlurRadius = 15.0f;
    relaxSettings.specularPrepassBlurRadius = 30.0f;
    relaxSettings.diffuseMaxAccumulatedFrameNum = 25;
    relaxSettings.specularMaxAccumulatedFrameNum = 25;
    relaxSettings.diffuseMaxFastAccumulatedFrameNum = 5;
    relaxSettings.specularMaxFastAccumulatedFrameNum = 5;
    relaxSettings.historyFixFrameNum = 2;
    relaxSettings.historyFixBasePixelStride = 3;
    relaxSettings.historyFixAlternatePixelStride = 3;
    relaxSettings.fastHistoryClampingSigmaScale = 1.5f;
    relaxSettings.minHitDistanceWeight = 0.1f;
    relaxSettings.confidenceDrivenRelaxationMultiplier = 1.0f;
    relaxSettings.confidenceDrivenLuminanceEdgeStoppingRelaxation = 0.85f;
    relaxSettings.diffuseMinLuminanceWeight = 0.02f;
    relaxSettings.atrousIterationNum = 5;
    relaxSettings.specularLobeAngleSlack = 0.15f;
    relaxSettings.roughnessEdgeStoppingRelaxation = 1.0f;
    relaxSettings.normalEdgeStoppingRelaxation = 0.3f;
    relaxSettings.luminanceEdgeStoppingRelaxation = 0.5f;
    relaxSettings.antilagSettings.accelerationAmount = 0.3f;
    relaxSettings.antilagSettings.spatialSigmaScale = 4.5f;
    relaxSettings.antilagSettings.temporalSigmaScale = 0.5f;
    relaxSettings.antilagSettings.resetAmount = 0.5f;
    relaxSettings.minMaterialForDiffuse = 2.0f;
    relaxSettings.minMaterialForSpecular = 1.0f;
    relaxSettings.enableAntiFirefly = true;

    indirReblurSettings.maxAccumulatedFrameNum = 25;
    indirReblurSettings.maxFastAccumulatedFrameNum = 5;
    indirReblurSettings.maxStabilizedFrameNum = 25;
    indirReblurSettings.historyFixFrameNum = 3;
    indirReblurSettings.historyFixBasePixelStride = 14;
    indirReblurSettings.historyFixAlternatePixelStride = 14;
    indirReblurSettings.minBlurRadius = 1.0f;
    indirReblurSettings.maxBlurRadius = 30.0f;
    indirReblurSettings.convergenceSettings.s = 1.0f;
    indirReblurSettings.convergenceSettings.b = 0.2f;
    indirReblurSettings.diffusePrepassBlurRadius = 30.0f;
    indirReblurSettings.minHitDistanceWeight = 0.1f;
    indirReblurSettings.antilagSettings.luminanceSigmaScale = 2.0f;
    indirReblurSettings.antilagSettings.luminanceSensitivity = 3.0f;
    indirReblurSettings.fastHistoryClampingSigmaScale = 2.0f;
    indirReblurSettings.enableAntiFirefly = true;
    indirReblurSettings.minMaterialForDiffuse = 2.0f;
    indirReblurSettings.hitDistanceParameters.A = 3.0f / 0.025f;
    indirReblurSettings.hitDistanceParameters.B = 0.1f;
    indirReblurSettings.hitDistanceParameters.C = 20.0f;

    indirRelaxSettings = relaxSettings;
    indirRelaxSettings.diffusePrepassBlurRadius = 30.0f;
    indirRelaxSettings.specularPrepassBlurRadius = 0.0f;
    indirRelaxSettings.diffuseMaxAccumulatedFrameNum = 25;
    indirRelaxSettings.diffuseMaxFastAccumulatedFrameNum = 5;
    indirRelaxSettings.historyFixFrameNum = 3;
    indirRelaxSettings.historyFixBasePixelStride = 14;
    indirRelaxSettings.historyFixAlternatePixelStride = 14;
    indirRelaxSettings.fastHistoryClampingSigmaScale = 2.0f;
    indirRelaxSettings.minHitDistanceWeight = 0.1f;
    indirRelaxSettings.confidenceDrivenRelaxationMultiplier = 1.0f;
    indirRelaxSettings.confidenceDrivenLuminanceEdgeStoppingRelaxation = 0.4f;
    indirRelaxSettings.atrousIterationNum = 5;
    indirRelaxSettings.enableAntiFirefly = true;

    glassReflReblurSettings = reblurSettings;
    glassReflReblurSettings.diffusePrepassBlurRadius = 30.0f;
    glassReflReblurSettings.maxAccumulatedFrameNum = 12;
    glassReflReblurSettings.maxFastAccumulatedFrameNum = 3;
    glassReflReblurSettings.historyFixFrameNum = 2;
    glassReflReblurSettings.historyFixBasePixelStride = 8;
    glassReflReblurSettings.historyFixAlternatePixelStride = 8;
    glassReflReblurSettings.minBlurRadius = 2.0f;
    glassReflReblurSettings.maxBlurRadius = 20.0f;
    glassReflReblurSettings.convergenceSettings.s = 2.0f;
    glassReflReblurSettings.convergenceSettings.b = 0.4f;

    glassReflRelaxSettings = relaxSettings;
    glassReflRelaxSettings.diffusePrepassBlurRadius = 30.0f;
    glassReflRelaxSettings.diffuseMaxAccumulatedFrameNum = 12;
    glassReflRelaxSettings.diffuseMaxFastAccumulatedFrameNum = 3;
    glassReflRelaxSettings.historyFixFrameNum = 2;
    glassReflRelaxSettings.historyFixBasePixelStride = 8;
    glassReflRelaxSettings.historyFixAlternatePixelStride = 8;
    glassReflRelaxSettings.atrousIterationNum = 5;
    glassReflRelaxSettings.enableAntiFirefly = true;

    sigmaSettings.planeDistanceSensitivity = 0.02f;
    sigmaSettings.maxStabilizedFrameNum = 5;
#endif

    CreateGlassPresenceResources( *_allocator );

    VkDescriptorSetLayout setLayouts[] = {
        framebuffers->GetDescSetLayout(),
        _uniform.GetDescSetLayout(),
        _lightManager.GetDescSetLayout(),
        glassPresenceDescSetLayout,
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
        nrdIntegrationIndir.Destroy();
        nrdIntegrationGlass.Destroy();
        nrdInitialized = false;
    }
#endif

    vkDestroyPipelineLayout( device, pipelineLayout, nullptr );
    DestroyPipelines();
    DestroyGlassPresenceResources();
}

void RTGL1::Denoiser::SetMethod( NrdDenoiserMethod method )
{
    currentMethod = method;
}

RTGL1::NrdDenoiserMethod RTGL1::Denoiser::GetMethod() const
{
    return currentMethod;
}

bool& RTGL1::Denoiser::GetAdaptiveAccumulation()
{
    return adaptiveAccumulation;
}

void RTGL1::Denoiser::UpdatePerFrameSettings( double wallTimeDelta, float worldScale )
{
#ifdef RG_USE_NVIDIA_NRD
    const float safeWorldScale = worldScale > 1e-5f ? worldScale : 0.025f;
    reblurSettings.hitDistanceParameters.A = 3.0f / safeWorldScale;
    indirReblurSettings.hitDistanceParameters.A = 3.0f / safeWorldScale;
    glassReflReblurSettings.hitDistanceParameters.A = 3.0f / safeWorldScale;

    const float clampedDt = static_cast< float >( std::clamp( wallTimeDelta, 0.002, 0.25 ) );
    smoothedFrameTimeSec = smoothedFrameTimeSec * 0.9f + clampedDt * 0.1f;

    if( adaptiveAccumulation )
    {
        const float realFps = std::clamp( 1.0f / std::max( smoothedFrameTimeSec, 0.002f ), 15.0f, 121.0f );
        const uint32_t maxAccum = std::clamp( nrd::GetMaxAccumulatedFrameNum( 0.45f, realFps ), 16u, 30u );
        const uint32_t maxFast = std::clamp( maxAccum / 5u, 3u, maxAccum - 1u );
        const uint32_t directHistFix = std::min( 2u, maxFast - 1u );
        const uint32_t indirHistFix = std::min( 3u, maxFast - 1u );

        reblurSettings.maxAccumulatedFrameNum = maxAccum;
        reblurSettings.maxFastAccumulatedFrameNum = maxFast;
        reblurSettings.maxStabilizedFrameNum = maxAccum;
        reblurSettings.historyFixFrameNum = directHistFix;

        relaxSettings.diffuseMaxAccumulatedFrameNum = maxAccum;
        relaxSettings.specularMaxAccumulatedFrameNum = maxAccum;
        relaxSettings.diffuseMaxFastAccumulatedFrameNum = maxFast;
        relaxSettings.specularMaxFastAccumulatedFrameNum = maxFast;
        relaxSettings.historyFixFrameNum = directHistFix;

        indirReblurSettings.maxAccumulatedFrameNum = maxAccum;
        indirReblurSettings.maxFastAccumulatedFrameNum = maxFast;
        indirReblurSettings.maxStabilizedFrameNum = maxAccum;
        indirReblurSettings.historyFixFrameNum = indirHistFix;

        indirRelaxSettings.diffuseMaxAccumulatedFrameNum = maxAccum;
        indirRelaxSettings.diffuseMaxFastAccumulatedFrameNum = maxFast;
        indirRelaxSettings.historyFixFrameNum = indirHistFix;

        glassReflReblurSettings.maxAccumulatedFrameNum = maxAccum;
        glassReflReblurSettings.maxFastAccumulatedFrameNum = maxFast;
        glassReflReblurSettings.maxStabilizedFrameNum = maxAccum;
        glassReflReblurSettings.historyFixFrameNum = std::min( 2u, maxFast - 1u );

        glassReflRelaxSettings.diffuseMaxAccumulatedFrameNum = maxAccum;
        glassReflRelaxSettings.diffuseMaxFastAccumulatedFrameNum = maxFast;
        glassReflRelaxSettings.historyFixFrameNum = std::min( 2u, maxFast - 1u );
    }
#else
    ( void )wallTimeDelta;
    ( void )worldScale;
#endif
}

void RTGL1::Denoiser::FillUniformHitDistParams( float outParams[ 4 ] ) const
{
#ifdef RG_USE_NVIDIA_NRD
    outParams[ 0 ] = reblurSettings.hitDistanceParameters.A;
    outParams[ 1 ] = reblurSettings.hitDistanceParameters.B;
    outParams[ 2 ] = reblurSettings.hitDistanceParameters.C;

    const uint32_t histFix = currentMethod == NrdDenoiserMethod::Reblur
                                 ? reblurSettings.historyFixFrameNum
                                 : relaxSettings.historyFixFrameNum;
    const uint32_t maxAccum = currentMethod == NrdDenoiserMethod::Reblur
                                  ? reblurSettings.maxAccumulatedFrameNum
                                  : relaxSettings.diffuseMaxAccumulatedFrameNum;
    outParams[ 3 ] = maxAccum > 0 ? static_cast< float >( histFix ) / static_cast< float >( maxAccum ) : 0.0f;
#else
    outParams[ 0 ] = 120.0f;
    outParams[ 1 ] = 0.1f;
    outParams[ 2 ] = 20.0f;
    outParams[ 3 ] = 0.0f;
#endif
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

    auto recreateOne = [ & ]( nrd::Integration& integ, const char* name, std::span< const nrd::DenoiserDesc > descs ) {
        nrd::IntegrationCreationDesc integrationDesc = {};
        const size_t nameLen = std::min( std::strlen( name ) + 1, sizeof( integrationDesc.name ) );
        std::memcpy( integrationDesc.name, name, nameLen );
        integrationDesc.name[ sizeof( integrationDesc.name ) - 1 ] = '\0';
        integrationDesc.resourceWidth = static_cast< uint16_t >( width );
        integrationDesc.resourceHeight = static_cast< uint16_t >( height );
        integrationDesc.queuedFrameNum = MAX_FRAMES_IN_FLIGHT;
        integrationDesc.enableWholeLifetimeDescriptorCaching = true;

        nrd::InstanceCreationDesc instanceDesc = {};
        instanceDesc.denoisers = descs.data();
        instanceDesc.denoisersNum = static_cast< uint32_t >( descs.size() );

        return integ.RecreateVK( integrationDesc, instanceDesc, devDesc );
    };

    const nrd::DenoiserDesc primaryDescs[] = {
        { 0,
          currentMethod == NrdDenoiserMethod::Reblur ? nrd::Denoiser::REBLUR_DIFFUSE_SPECULAR_SH
                                                     : nrd::Denoiser::RELAX_DIFFUSE_SPECULAR_SH },
        { 1, nrd::Denoiser::SIGMA_SHADOW },
    };
    const nrd::DenoiserDesc indirDescs[] = {
        { 3,
          currentMethod == NrdDenoiserMethod::Reblur ? nrd::Denoiser::REBLUR_DIFFUSE
                                                     : nrd::Denoiser::RELAX_DIFFUSE },
    };
    const nrd::DenoiserDesc glassDescs[] = {
        { 2,
          currentMethod == NrdDenoiserMethod::Reblur ? nrd::Denoiser::REBLUR_DIFFUSE
                                                     : nrd::Denoiser::RELAX_DIFFUSE },
    };

    nrd::Result resPrimary = recreateOne( nrdIntegration, "RayTracedGL1_NRD", primaryDescs );
    nrd::Result resIndir   = recreateOne( nrdIntegrationIndir, "RayTracedGL1_NRD_Indir", indirDescs );
    nrd::Result resGlass   = recreateOne( nrdIntegrationGlass, "RayTracedGL1_NRD_Glass", glassDescs );

    if( resPrimary == nrd::Result::SUCCESS && resIndir == nrd::Result::SUCCESS &&
        resGlass == nrd::Result::SUCCESS )
    {
        nrdInitialized = true;
        initializedMethod = currentMethod;
        needsClearAndRestart = true;
        prevHasSun = false;
        prevGlassEnabled = false;
    }
    else
    {
        nrdIntegration.Destroy();
        nrdIntegrationIndir.Destroy();
        nrdIntegrationGlass.Destroy();
        nrdInitialized = false;
    }
#endif
}

void RTGL1::Denoiser::Denoise( VkCommandBuffer cmd,
                               uint32_t frameIndex,
                               const std::shared_ptr< const GlobalUniform >& uniform,
                               const LightManager& lightManager,
                               RgFloat2D jitter,
                               double wallTimeDelta,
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

    bool hadGlass = false;
    if( glassPresenceMapped[ frameIndex ] != nullptr )
    {
        hadGlass = ( *glassPresenceMapped[ frameIndex ] != 0u );
        *glassPresenceMapped[ frameIndex ] = 0u;
    }
    if( hadGlass )
    {
        glassActiveCountdown = MAX_FRAMES_IN_FLIGHT + 4u;
    }
    else if( glassActiveCountdown > 0u )
    {
        glassActiveCountdown--;
    }
    const bool runGlassNrd =
        ( uniform->GetData()->reflectRefractMaxDepth > 0 ) && ( glassActiveCountdown > 0u );

    uint32_t denoiserType = ( currentMethod == NrdDenoiserMethod::Reblur ) ? 0 : 1;
    const uint32_t activeMaxAccum =
        currentMethod == NrdDenoiserMethod::Reblur ? reblurSettings.maxAccumulatedFrameNum
                                                 : relaxSettings.diffuseMaxAccumulatedFrameNum;
    struct NrdPushData
    {
        uint32_t denoiserType;
        float confRecoveryStep;
        uint32_t glassDenoised;
    } pushData = {
        denoiserType,
        1.0f / static_cast< float >( std::max( activeMaxAccum, 1u ) ),
        runGlassNrd ? 1u : 0u,
    };

    {
        CmdLabel label( cmd, "NRD Prepass" );

        FI inBarriers[] = {
            FI::FB_IMAGE_INDEX_ALBEDO,
            FI::FB_IMAGE_INDEX_IS_SKY,
            FI::FB_IMAGE_INDEX_THROUGHPUT,
            FI::FB_IMAGE_INDEX_SURFACE_POSITION,
            FI::FB_IMAGE_INDEX_SURFACE_POSITION_PREV,
            FI::FB_IMAGE_INDEX_NORMAL,
            FI::FB_IMAGE_INDEX_NORMAL_PREV,
            FI::FB_IMAGE_INDEX_DEPTH_WORLD,
            FI::FB_IMAGE_INDEX_DEPTH_WORLD_PREV,
            FI::FB_IMAGE_INDEX_MOTION,
            FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
            FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
            FI::FB_IMAGE_INDEX_DIRECT_HIT_DIST,
            FI::FB_IMAGE_INDEX_INDIR_LIGHT_DIR,
            FI::FB_IMAGE_INDEX_UNFILTERED_DIRECT,
            FI::FB_IMAGE_INDEX_UNFILTERED_INDIR,
            FI::FB_IMAGE_INDEX_UNFILTERED_SPECULAR,
            FI::FB_IMAGE_INDEX_NRD_DIFFUSE_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_SPECULAR_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_INDIR_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_DIFF_SH1,
            FI::FB_IMAGE_INDEX_NRD_SPEC_SH1,
            FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS,
            FI::FB_IMAGE_INDEX_NRD_VIEW_Z,
            FI::FB_IMAGE_INDEX_NRD_CONFIDENCE_RAW,
            FI::FB_IMAGE_INDEX_NRD_CONF_HISTORY,
            FI::FB_IMAGE_INDEX_NRD_CONF_HISTORY_PREV,
            FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE,
            FI::FB_IMAGE_INDEX_NRD_SPEC_CONFIDENCE,
            FI::FB_IMAGE_INDEX_NRD_PENUMBRA_RAW,
            FI::FB_IMAGE_INDEX_NRD_PENUMBRA,
            FI::FB_IMAGE_INDEX_GLASS_REFL_RADIANCE,
            FI::FB_IMAGE_INDEX_GLASS_REFL_WEIGHT,
            FI::FB_IMAGE_INDEX_GLASS_REFL_NORMAL_ROUGHNESS,
            FI::FB_IMAGE_INDEX_GLASS_REFL_VIEW_Z,
            FI::FB_IMAGE_INDEX_GLASS_REFL_MOTION,
        };
        framebuffers->BarrierMultiple( cmd, frameIndex, inBarriers );

        VkDescriptorSet sets[] = {
            framebuffers->GetDescSet( frameIndex ),
            uniform->GetDescSet( frameIndex ),
            lightManager.GetDescSet( frameIndex ),
            glassPresenceDescSets[ frameIndex ],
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
                            sizeof( pushData ),
                            &pushData );

        vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, prepassPipeline );

        uint32_t wgCountX = Utils::GetWorkGroupCount( currentWidth, COMPUTE_COMPOSE_GROUP_SIZE_X );
        uint32_t wgCountY = Utils::GetWorkGroupCount( currentHeight, COMPUTE_COMPOSE_GROUP_SIZE_Y );
        vkCmdDispatch( cmd, wgCountX, wgCountY, 1 );
    }

    {
        CmdLabel label( cmd, "NRD Denoiser" );

        const bool enableValidation =
            ( uniform->GetData()->debugShowFlags & DEBUG_SHOW_FLAG_NRD_VALIDATION ) != 0;

        FI nrdInBarriers[] = {
            FI::FB_IMAGE_INDEX_NRD_DIFFUSE_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_SPECULAR_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_INDIR_HIT_DIST,
            FI::FB_IMAGE_INDEX_NRD_DIFF_SH1,
            FI::FB_IMAGE_INDEX_NRD_SPEC_SH1,
            FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS,
            FI::FB_IMAGE_INDEX_NRD_VIEW_Z,
            FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE,
            FI::FB_IMAGE_INDEX_NRD_SPEC_CONFIDENCE,
            FI::FB_IMAGE_INDEX_MOTION_DLSS,
            FI::FB_IMAGE_INDEX_NRD_OUT_DIFFUSE,
            FI::FB_IMAGE_INDEX_NRD_OUT_SPECULAR,
            FI::FB_IMAGE_INDEX_NRD_OUT_INDIR,
            FI::FB_IMAGE_INDEX_NRD_OUT_DIFF_SH1,
            FI::FB_IMAGE_INDEX_NRD_OUT_SPEC_SH1,
            FI::FB_IMAGE_INDEX_NRD_PENUMBRA,
            FI::FB_IMAGE_INDEX_NRD_OUT_SHADOW,
            FI::FB_IMAGE_INDEX_NRD_VALIDATION,
            FI::FB_IMAGE_INDEX_GLASS_REFL_RADIANCE,
            FI::FB_IMAGE_INDEX_GLASS_REFL_NORMAL_ROUGHNESS,
            FI::FB_IMAGE_INDEX_GLASS_REFL_VIEW_Z,
            FI::FB_IMAGE_INDEX_GLASS_REFL_MOTION,
            FI::FB_IMAGE_INDEX_NRD_GLASS_REFL_OUT,
        };
        framebuffers->BarrierMultiple( cmd, frameIndex, nrdInBarriers );

        nrdIntegration.NewFrame();
        nrdIntegrationIndir.NewFrame();
        nrdIntegrationGlass.NewFrame();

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

        const bool isConfidenceAvailable = uniform->GetData()->frameId != 0;

        const float safeWorldScale =
            uniform->GetData()->waterWorldScale > 1e-5f ? uniform->GetData()->waterWorldScale : 0.025f;

        commonSettings.timeDeltaBetweenFrames = static_cast< float >( std::max( wallTimeDelta * 1000.0, 0.5 ) );
        commonSettings.denoisingRange = uniform->GetData()->rayLength;
        commonSettings.strandThickness = 80e-6f / safeWorldScale;
        commonSettings.historyFixAlternatePixelStrideMaterialID = 2.0f;
        commonSettings.frameIndex = uniform->GetData()->frameId;
        commonSettings.isHistoryConfidenceAvailable = isConfidenceAvailable;
        commonSettings.enableValidation = enableValidation;
        commonSettings.accumulationMode =
            needsClearAndRestart
                ? nrd::AccumulationMode::CLEAR_AND_RESTART
                : ( resetAccumulation ? nrd::AccumulationMode::RESTART : nrd::AccumulationMode::CONTINUE );
        needsClearAndRestart = false;

        nrdIntegration.SetCommonSettings( commonSettings );

        const bool hasSun = uniform->GetData()->directionalLightExists != 0;

        if( currentMethod == NrdDenoiserMethod::Reblur )
        {
            nrdIntegration.SetDenoiserSettings( 0, &reblurSettings );
        }
        else
        {
            nrdIntegration.SetDenoiserSettings( 0, &relaxSettings );
        }

        if( hasSun )
        {
            float sunDir[ 3 ];
            lightManager.GetDirectionalLightDirection( sunDir );
            sigmaSettings.lightDirection[ 0 ] = -sunDir[ 0 ];
            sigmaSettings.lightDirection[ 1 ] = -sunDir[ 1 ];
            sigmaSettings.lightDirection[ 2 ] = -sunDir[ 2 ];
            sigmaSettings.maxStabilizedFrameNum = prevHasSun ? 5 : 0;
            nrdIntegration.SetDenoiserSettings( 1, &sigmaSettings );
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

        setupResource( nrd::ResourceType::IN_DIFF_SH0, FI::FB_IMAGE_INDEX_NRD_DIFFUSE_HIT_DIST );
        setupResource( nrd::ResourceType::IN_DIFF_SH1, FI::FB_IMAGE_INDEX_NRD_DIFF_SH1 );
        setupResource( nrd::ResourceType::IN_SPEC_SH0, FI::FB_IMAGE_INDEX_NRD_SPECULAR_HIT_DIST );
        setupResource( nrd::ResourceType::IN_SPEC_SH1, FI::FB_IMAGE_INDEX_NRD_SPEC_SH1 );
        setupResource( nrd::ResourceType::IN_NORMAL_ROUGHNESS, FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS );
        setupResource( nrd::ResourceType::IN_VIEWZ, FI::FB_IMAGE_INDEX_NRD_VIEW_Z );
        setupResource( nrd::ResourceType::IN_MV, FI::FB_IMAGE_INDEX_MOTION_DLSS );
        if( isConfidenceAvailable )
        {
            setupResource( nrd::ResourceType::IN_DIFF_CONFIDENCE, FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE );
            setupResource( nrd::ResourceType::IN_SPEC_CONFIDENCE, FI::FB_IMAGE_INDEX_NRD_SPEC_CONFIDENCE );
        }
        setupResource( nrd::ResourceType::OUT_DIFF_SH0, FI::FB_IMAGE_INDEX_NRD_OUT_DIFFUSE );
        setupResource( nrd::ResourceType::OUT_DIFF_SH1, FI::FB_IMAGE_INDEX_NRD_OUT_DIFF_SH1 );
        setupResource( nrd::ResourceType::OUT_SPEC_SH0, FI::FB_IMAGE_INDEX_NRD_OUT_SPECULAR );
        setupResource( nrd::ResourceType::OUT_SPEC_SH1, FI::FB_IMAGE_INDEX_NRD_OUT_SPEC_SH1 );
        if( hasSun )
        {
            setupResource( nrd::ResourceType::IN_PENUMBRA, FI::FB_IMAGE_INDEX_NRD_PENUMBRA );
            setupResource( nrd::ResourceType::OUT_SHADOW_TRANSLUCENCY, FI::FB_IMAGE_INDEX_NRD_OUT_SHADOW );
        }
        if( enableValidation )
        {
            setupResource( nrd::ResourceType::OUT_VALIDATION, FI::FB_IMAGE_INDEX_NRD_VALIDATION );
        }

        snapshot.restoreInitialState = true;

        nri::CommandBufferVKDesc cbDesc = {
            .vkCommandBuffer = ( void* )cmd,
            .queueType = nri::QueueType::GRAPHICS,
        };

        {
            CmdLabel primaryLabel( cmd, "NRD Primary" );
            const nrd::Identifier denoiserIds[] = { 0, 1 };
            nrdIntegration.DenoiseVK( denoiserIds, hasSun ? 2 : 1, cbDesc, snapshot );
            prevHasSun = hasSun;
        }

        {
            CmdLabel indirLabel( cmd, "NRD Indirect" );
            nrd::CommonSettings indirCommonSettings = commonSettings;
            indirCommonSettings.enableValidation = false;
            nrdIntegrationIndir.SetCommonSettings( indirCommonSettings );

            if( currentMethod == NrdDenoiserMethod::Reblur )
            {
                nrdIntegrationIndir.SetDenoiserSettings( 3, &indirReblurSettings );
            }
            else
            {
                nrdIntegrationIndir.SetDenoiserSettings( 3, &indirRelaxSettings );
            }

            nrd::ResourceSnapshot indirSnapshot = {};
            auto setupIndirResource = [ & ]( nrd::ResourceType type, FramebufferImageIndex fbIndex ) {
                auto [ img, view, fmt ] = framebuffers->GetImageHandles( fbIndex, frameIndex );
                nrd::Resource r = {};
                r.vk.image = ( uint64_t )img;
                r.vk.format = ( int32_t )fmt;
                r.state.layout = nri::Layout::GENERAL;
                r.state.stages = nri::StageBits::COMPUTE_SHADER;
                r.state.access = nri::AccessBits::SHADER_RESOURCE_STORAGE;
                indirSnapshot.SetResource( type, r );
            };

            setupIndirResource( nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_INDIR_HIT_DIST );
            setupIndirResource( nrd::ResourceType::IN_NORMAL_ROUGHNESS, FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS );
            setupIndirResource( nrd::ResourceType::IN_VIEWZ, FI::FB_IMAGE_INDEX_NRD_VIEW_Z );
            setupIndirResource( nrd::ResourceType::IN_MV, FI::FB_IMAGE_INDEX_MOTION_DLSS );
            if( isConfidenceAvailable )
            {
                setupIndirResource( nrd::ResourceType::IN_DIFF_CONFIDENCE, FI::FB_IMAGE_INDEX_NRD_DIFF_CONFIDENCE );
            }
            setupIndirResource( nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_OUT_INDIR );
            indirSnapshot.restoreInitialState = true;

            const nrd::Identifier indirDenoiserIds[] = { 3 };
            nrdIntegrationIndir.DenoiseVK( indirDenoiserIds, 1, cbDesc, indirSnapshot );
        }

        if( runGlassNrd )
        {
            CmdLabel glassLabel( cmd, "NRD Glass" );
            nrd::CommonSettings glassCommonSettings = commonSettings;
            glassCommonSettings.isHistoryConfidenceAvailable = false;
            glassCommonSettings.enableValidation = false;
            if( !prevGlassEnabled && glassCommonSettings.accumulationMode == nrd::AccumulationMode::CONTINUE )
            {
                glassCommonSettings.accumulationMode = nrd::AccumulationMode::RESTART;
            }
            nrdIntegrationGlass.SetCommonSettings( glassCommonSettings );

            if( currentMethod == NrdDenoiserMethod::Reblur )
            {
                nrdIntegrationGlass.SetDenoiserSettings( 2, &glassReflReblurSettings );
            }
            else
            {
                nrdIntegrationGlass.SetDenoiserSettings( 2, &glassReflRelaxSettings );
            }

            nrd::ResourceSnapshot glassSnapshot = {};
            auto setupGlassResource = [ & ]( nrd::ResourceType type, FramebufferImageIndex fbIndex ) {
                auto [ img, view, fmt ] = framebuffers->GetImageHandles( fbIndex, frameIndex );
                nrd::Resource r = {};
                r.vk.image = ( uint64_t )img;
                r.vk.format = ( int32_t )fmt;
                r.state.layout = nri::Layout::GENERAL;
                r.state.stages = nri::StageBits::COMPUTE_SHADER;
                r.state.access = nri::AccessBits::SHADER_RESOURCE_STORAGE;
                glassSnapshot.SetResource( type, r );
            };

            setupGlassResource( nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_GLASS_REFL_RADIANCE );
            setupGlassResource( nrd::ResourceType::IN_NORMAL_ROUGHNESS, FI::FB_IMAGE_INDEX_GLASS_REFL_NORMAL_ROUGHNESS );
            setupGlassResource( nrd::ResourceType::IN_VIEWZ, FI::FB_IMAGE_INDEX_GLASS_REFL_VIEW_Z );
            setupGlassResource( nrd::ResourceType::IN_MV, FI::FB_IMAGE_INDEX_GLASS_REFL_MOTION );
            setupGlassResource( nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST, FI::FB_IMAGE_INDEX_NRD_GLASS_REFL_OUT );
            glassSnapshot.restoreInitialState = true;

            const nrd::Identifier glassDenoiserIds[] = { 2 };
            nrdIntegrationGlass.DenoiseVK( glassDenoiserIds, 1, cbDesc, glassSnapshot );
            prevGlassEnabled = true;
        }
        else
        {
            prevGlassEnabled = false;
        }
    }

    {
        CmdLabel label( cmd, "NRD Postprocess" );

        FI outBarriers[] = {
            FI::FB_IMAGE_INDEX_NRD_OUT_DIFFUSE,
            FI::FB_IMAGE_INDEX_NRD_OUT_SPECULAR,
            FI::FB_IMAGE_INDEX_NRD_OUT_INDIR,
            FI::FB_IMAGE_INDEX_NRD_OUT_DIFF_SH1,
            FI::FB_IMAGE_INDEX_NRD_OUT_SPEC_SH1,
            FI::FB_IMAGE_INDEX_NRD_OUT_SHADOW,
            FI::FB_IMAGE_INDEX_NRD_VIEW_Z,
            FI::FB_IMAGE_INDEX_ALBEDO,
            FI::FB_IMAGE_INDEX_NORMAL,
            FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
            FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
            FI::FB_IMAGE_INDEX_THROUGHPUT,
            FI::FB_IMAGE_INDEX_GLASS_REFLECTION,
            FI::FB_IMAGE_INDEX_GLASS_REFL_RADIANCE,
            FI::FB_IMAGE_INDEX_GLASS_REFL_WEIGHT,
            FI::FB_IMAGE_INDEX_NRD_GLASS_REFL_OUT,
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
            glassPresenceDescSets[ frameIndex ],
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
                            sizeof( pushData ),
                            &pushData );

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

void RTGL1::Denoiser::OnFramebuffersPreDestroy()
{
#ifdef RG_USE_NVIDIA_NRD
    if( nrdInitialized )
    {
        nrdIntegration.DestroyCachedDescriptors();
        nrdIntegrationIndir.DestroyCachedDescriptors();
        nrdIntegrationGlass.DestroyCachedDescriptors();
    }
#endif
}

void RTGL1::Denoiser::OnFramebuffersSizeChange( const ResolutionState& resolutionState )
{
    RecreateNrd( resolutionState.renderWidth, resolutionState.renderHeight );
}

void RTGL1::Denoiser::CreateGlassPresenceResources( MemoryAllocator& allocator )
{
    VkDescriptorSetLayoutBinding binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
    };

    VkDescriptorSetLayoutCreateInfo layoutInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &binding,
    };

    VkResult r = vkCreateDescriptorSetLayout( device, &layoutInfo, nullptr, &glassPresenceDescSetLayout );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME( device, glassPresenceDescSetLayout, VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, "NRD Glass Presence desc set layout" );

    VkDescriptorPoolSize poolSize = {
        .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = MAX_FRAMES_IN_FLIGHT,
    };

    VkDescriptorPoolCreateInfo poolInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = MAX_FRAMES_IN_FLIGHT,
        .poolSizeCount = 1,
        .pPoolSizes = &poolSize,
    };

    r = vkCreateDescriptorPool( device, &poolInfo, nullptr, &glassPresenceDescPool );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME( device, glassPresenceDescPool, VK_OBJECT_TYPE_DESCRIPTOR_POOL, "NRD Glass Presence desc pool" );

    VkDescriptorSetLayout layouts[ MAX_FRAMES_IN_FLIGHT ];
    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        layouts[ i ] = glassPresenceDescSetLayout;
    }

    VkDescriptorSetAllocateInfo allocInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = glassPresenceDescPool,
        .descriptorSetCount = MAX_FRAMES_IN_FLIGHT,
        .pSetLayouts = layouts,
    };

    r = vkAllocateDescriptorSets( device, &allocInfo, glassPresenceDescSets );
    VK_CHECKERROR( r );

    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        glassPresenceBuffers[ i ].Init( allocator,
                                        sizeof( uint32_t ),
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        "NRD Glass Presence buffer" );
        glassPresenceMapped[ i ] = static_cast< uint32_t* >( glassPresenceBuffers[ i ].Map() );
        *glassPresenceMapped[ i ] = 0u;

        VkDescriptorBufferInfo bufInfo = {
            .buffer = glassPresenceBuffers[ i ].GetBuffer(),
            .offset = 0,
            .range = sizeof( uint32_t ),
        };

        VkWriteDescriptorSet write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = glassPresenceDescSets[ i ],
            .dstBinding = 0,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &bufInfo,
        };

        vkUpdateDescriptorSets( device, 1, &write, 0, nullptr );
    }
}

void RTGL1::Denoiser::DestroyGlassPresenceResources()
{
    for( uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++ )
    {
        glassPresenceBuffers[ i ].TryUnmap();
        glassPresenceBuffers[ i ].Destroy();
        glassPresenceMapped[ i ] = nullptr;
    }
    if( glassPresenceDescPool != VK_NULL_HANDLE )
    {
        vkDestroyDescriptorPool( device, glassPresenceDescPool, nullptr );
        glassPresenceDescPool = VK_NULL_HANDLE;
    }
    if( glassPresenceDescSetLayout != VK_NULL_HANDLE )
    {
        vkDestroyDescriptorSetLayout( device, glassPresenceDescSetLayout, nullptr );
        glassPresenceDescSetLayout = VK_NULL_HANDLE;
    }
}

void RTGL1::Denoiser::CreatePipelineLayout( VkDescriptorSetLayout* pSetLayouts, uint32_t setLayoutCount )
{
    VkPushConstantRange pushConst = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = sizeof( uint32_t ) * 2 + sizeof( float ),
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
