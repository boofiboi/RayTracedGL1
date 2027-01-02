// Copyright (c) 2020-2021 Sultim Tsyrendashiev
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "PathTracer.h"
#include "Generated/ShaderCommonC.h"
#include "CmdLabel.h"
#include "Utils.h"

using namespace RTGL1;

PathTracer::PathTracer( VkDevice                              _device,
                        std::shared_ptr< RayTracingPipeline > _rtPipeline,
                        const ShaderManager&                  _shaderManager,
                        const Framebuffers&                   _framebuffers,
                        const GlobalUniform&                  _uniform,
                        const BlueNoise&                      _blueNoise,
                        const LightManager&                   _lightManager,
                        const RestirBuffers&                  _restirBuffers )
    : device( _device )
    , rtPipeline( std::move( _rtPipeline ) )
    , indirectFinalPipelineLayout( VK_NULL_HANDLE )
    , indirectFinalPipeline( VK_NULL_HANDLE )
    , initialReservoirsPipelineLayout( VK_NULL_HANDLE )
    , initialReservoirsPipeline( VK_NULL_HANDLE )
{
    VkDescriptorSetLayout setLayouts[] = {
        _framebuffers.GetDescSetLayout(),
        _uniform.GetDescSetLayout(),
        _lightManager.GetDescSetLayout(),
        _restirBuffers.GetDescSetLayout(),
    };

    VkPipelineLayoutCreateInfo layoutInfo = {
        .sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast< uint32_t >( std::size( setLayouts ) ),
        .pSetLayouts    = setLayouts,
    };

    VkResult r = vkCreatePipelineLayout( device, &layoutInfo, nullptr, &indirectFinalPipelineLayout );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME( device,
                    indirectFinalPipelineLayout,
                    VK_OBJECT_TYPE_PIPELINE_LAYOUT,
                    "Indirect Final pipeline layout" );

    VkDescriptorSetLayout initResSetLayouts[] = {
        _framebuffers.GetDescSetLayout(),
        _uniform.GetDescSetLayout(),
        _blueNoise.GetDescSetLayout(),
        _lightManager.GetDescSetLayout(),
    };

    VkPipelineLayoutCreateInfo initResLayoutInfo = {
        .sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast< uint32_t >( std::size( initResSetLayouts ) ),
        .pSetLayouts    = initResSetLayouts,
    };

    r = vkCreatePipelineLayout(
        device, &initResLayoutInfo, nullptr, &initialReservoirsPipelineLayout );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME( device,
                    initialReservoirsPipelineLayout,
                    VK_OBJECT_TYPE_PIPELINE_LAYOUT,
                    "Initial Reservoirs pipeline layout" );

    CreateIndirectFinalPipeline( &_shaderManager );
    CreateInitialReservoirsPipeline( &_shaderManager );
}

PathTracer::~PathTracer()
{
    DestroyIndirectFinalPipeline();
    DestroyInitialReservoirsPipeline();
    vkDestroyPipelineLayout( device, indirectFinalPipelineLayout, nullptr );
    vkDestroyPipelineLayout( device, initialReservoirsPipelineLayout, nullptr );
}

void PathTracer::OnShaderReload( const ShaderManager* shaderManager )
{
    DestroyIndirectFinalPipeline();
    DestroyInitialReservoirsPipeline();
    CreateIndirectFinalPipeline( shaderManager );
    CreateInitialReservoirsPipeline( shaderManager );
}

void PathTracer::CreateIndirectFinalPipeline( const ShaderManager* shaderManager )
{
    VkComputePipelineCreateInfo plInfo = {
        .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage  = shaderManager->GetStageInfo( "CIndirectFinal" ),
        .layout = indirectFinalPipelineLayout,
    };

    VkResult r = vkCreateComputePipelines(
        device, VK_NULL_HANDLE, 1, &plInfo, nullptr, &indirectFinalPipeline );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME(
        device, indirectFinalPipeline, VK_OBJECT_TYPE_PIPELINE, "Indirect Final pipeline" );
}

void PathTracer::DestroyIndirectFinalPipeline()
{
    if( indirectFinalPipeline != VK_NULL_HANDLE )
    {
        vkDestroyPipeline( device, indirectFinalPipeline, nullptr );
        indirectFinalPipeline = VK_NULL_HANDLE;
    }
}

void PathTracer::CreateInitialReservoirsPipeline( const ShaderManager* shaderManager )
{
    VkComputePipelineCreateInfo plInfo = {
        .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage  = shaderManager->GetStageInfo( "CInitialReservoirs" ),
        .layout = initialReservoirsPipelineLayout,
    };

    VkResult r = vkCreateComputePipelines(
        device, VK_NULL_HANDLE, 1, &plInfo, nullptr, &initialReservoirsPipeline );
    VK_CHECKERROR( r );
    SET_DEBUG_NAME(
        device, initialReservoirsPipeline, VK_OBJECT_TYPE_PIPELINE, "Initial Reservoirs pipeline" );
}

void PathTracer::DestroyInitialReservoirsPipeline()
{
    if( initialReservoirsPipeline != VK_NULL_HANDLE )
    {
        vkDestroyPipeline( device, initialReservoirsPipeline, nullptr );
        initialReservoirsPipeline = VK_NULL_HANDLE;
    }
}

PathTracer::TraceParams PathTracer::Bind( VkCommandBuffer                  cmd,
                                          uint32_t                         frameIndex,
                                          uint32_t                         width,
                                          uint32_t                         height,
                                          Scene&                           scene,
                                          const GlobalUniform&             uniform,
                                          const TextureManager&            textureManager,
                                          std::shared_ptr< Framebuffers >  framebuffers,
                                          std::shared_ptr< RestirBuffers > restirBuffers,
                                          const BlueNoise&                 blueNoise,
                                          const LightManager&              lightManager,
                                          const CubemapManager&            cubemapManager,
                                          const RenderCubemap&             renderCubemap,
                                          const PortalList&                portalList,
                                          const Volumetric&                volumetric )
{
    rtPipeline->Bind( cmd );

    VkDescriptorSet sets[] = {
        // ray tracing acceleration structures
        scene.GetASManager()->GetTLASDescSet( frameIndex ),
        // storage images
        framebuffers->GetDescSet( frameIndex ),
        // uniform
        uniform.GetDescSet( frameIndex ),
        // vertex data
        scene.GetASManager()->GetBuffersDescSet( frameIndex ),
        // textures
        textureManager.GetDescSet( frameIndex ),
        // uniform random
        blueNoise.GetDescSet(),
        // light sources
        lightManager.GetDescSet( frameIndex ),
        // cubemaps
        cubemapManager.GetDescSet( frameIndex ),
        // dynamic cubemaps
        renderCubemap.GetDescSet(),
        // portals
        portalList.GetDescSet( frameIndex ),
        // device local buffers for restir
        restirBuffers->GetDescSet( frameIndex ),
        // device local buffers for volumetrics
        volumetric.GetDescSet( frameIndex ),
    };

    vkCmdBindDescriptorSets( cmd,
                             VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                             rtPipeline->GetLayout(),
                             0,
                             std::size( sets ),
                             sets,
                             0,
                             nullptr );

    TraceParams p         = {};
    p.cmd                 = cmd;
    p.frameIndex          = frameIndex;
    p.width               = width;
    p.height              = height;
    p.framebuffers        = std::move( framebuffers );
    p.restirBuffers       = std::move( restirBuffers );
    p.uniformDescSet      = uniform.GetDescSet( frameIndex );
    p.blueNoiseDescSet    = blueNoise.GetDescSet();
    p.lightManagerDescSet = lightManager.GetDescSet( frameIndex );

    return p;
}

void PathTracer::TraceRays(
    VkCommandBuffer cmd, uint32_t sbtRayGenIndex, uint32_t width, uint32_t height, uint32_t depth )
{
    VkStridedDeviceAddressRegionKHR raygenEntry, missEntry, hitEntry, callableEntry;
    rtPipeline->GetEntries( sbtRayGenIndex, raygenEntry, missEntry, hitEntry, callableEntry );

    svkCmdTraceRaysKHR(
        cmd, &raygenEntry, &missEntry, &hitEntry, &callableEntry, width, height, depth );
}

void PathTracer::TracePrimaryRays( const TraceParams& params )
{
    CmdLabel label( params.cmd, "Primary rays" );

    using FI = FramebufferImageIndex;
    FI fs[]  = {
        FI::FB_IMAGE_INDEX_ALBEDO,
        FI::FB_IMAGE_INDEX_NORMAL,
        FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
        FI::FB_IMAGE_INDEX_DEPTH_WORLD,
        FI::FB_IMAGE_INDEX_DEPTH_GRAD,
        FI::FB_IMAGE_INDEX_DEPTH_NDC,
        FI::FB_IMAGE_INDEX_MOTION,
        FI::FB_IMAGE_INDEX_SURFACE_POSITION,
        FI::FB_IMAGE_INDEX_VISIBILITY_BUFFER,
        FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
        FI::FB_IMAGE_INDEX_THROUGHPUT,
        FI::FB_IMAGE_INDEX_GLASS_REFLECTION,
        FI::FB_IMAGE_INDEX_GLASS_REFL_WEIGHT,
        FI::FB_IMAGE_INDEX_PRIMARY_TO_REFL_REFR,
        FI::FB_IMAGE_INDEX_WATER_PARAMS,
    };
    params.framebuffers->BarrierMultiple( params.cmd, params.frameIndex, fs );


    TraceRays( params.cmd, SBT_INDEX_RAYGEN_PRIMARY, params.width, params.height );
}

void PathTracer::TraceReflectionRefractionRays( const TraceParams& params )
{
    CmdLabel label( params.cmd, "Reflection/refraction rays" );

    using FI = FramebufferImageIndex;
    FI fs[]  = {
        FI::FB_IMAGE_INDEX_ALBEDO,
        FI::FB_IMAGE_INDEX_IS_SKY,
        FI::FB_IMAGE_INDEX_NORMAL,
        FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
        FI::FB_IMAGE_INDEX_DEPTH_WORLD,
        FI::FB_IMAGE_INDEX_MOTION,
        FI::FB_IMAGE_INDEX_MOTION_DLSS,
        FI::FB_IMAGE_INDEX_REACTIVITY,
        FI::FB_IMAGE_INDEX_SURFACE_POSITION,
        FI::FB_IMAGE_INDEX_VISIBILITY_BUFFER,
        FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
        FI::FB_IMAGE_INDEX_THROUGHPUT,
        FI::FB_IMAGE_INDEX_GLASS_REFLECTION,
        FI::FB_IMAGE_INDEX_GLASS_REFL_RADIANCE,
        FI::FB_IMAGE_INDEX_GLASS_REFL_WEIGHT,
        FI::FB_IMAGE_INDEX_GLASS_REFL_NORMAL_ROUGHNESS,
        FI::FB_IMAGE_INDEX_GLASS_REFL_VIEW_Z,
        FI::FB_IMAGE_INDEX_GLASS_REFL_MOTION,
        FI::FB_IMAGE_INDEX_PRIMARY_TO_REFL_REFR,
        FI::FB_IMAGE_INDEX_WATER_PARAMS,
        FI::FB_IMAGE_INDEX_SCREEN_EMIS_R_T,
        FI::FB_IMAGE_INDEX_ACID_FOG_R_T,
        FI::FB_IMAGE_INDEX_NRD_NORMAL_ROUGHNESS,
        FI::FB_IMAGE_INDEX_NRD_VIEW_Z,
        FI::FB_IMAGE_INDEX_PRE_FINAL_PREV,
    };
    params.framebuffers->BarrierMultiple( params.cmd, params.frameIndex, fs );


    TraceRays( params.cmd, SBT_INDEX_RAYGEN_REFL_REFR, params.width, params.height );
}

void PathTracer::CalculateInitialReservoirs( const TraceParams& params )
{
    CmdLabel label( params.cmd, "Initial reservoirs" );


    using FI = FramebufferImageIndex;
    FI fs[]  = {
        FI::FB_IMAGE_INDEX_ALBEDO,
        FI::FB_IMAGE_INDEX_SURFACE_POSITION,
        FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
        FI::FB_IMAGE_INDEX_NORMAL,
        FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
    };
    params.framebuffers->BarrierMultiple( params.cmd, params.frameIndex, fs );


    VkDescriptorSet sets[] = {
        params.framebuffers->GetDescSet( params.frameIndex ),
        params.uniformDescSet,
        params.blueNoiseDescSet,
        params.lightManagerDescSet,
    };

    vkCmdBindDescriptorSets( params.cmd,
                             VK_PIPELINE_BIND_POINT_COMPUTE,
                             initialReservoirsPipelineLayout,
                             0,
                             static_cast< uint32_t >( std::size( sets ) ),
                             sets,
                             0,
                             nullptr );

    vkCmdBindPipeline( params.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, initialReservoirsPipeline );

    uint32_t wgCountX = Utils::GetWorkGroupCount( params.width, COMPUTE_COMPOSE_GROUP_SIZE_X );
    uint32_t wgCountY = Utils::GetWorkGroupCount( params.height, COMPUTE_COMPOSE_GROUP_SIZE_Y );
    vkCmdDispatch( params.cmd, wgCountX, wgCountY, 1 );
}

void PathTracer::TraceDirectllumination( const TraceParams& params )
{
    CmdLabel label( params.cmd, "Direct illumination" );


    using FI = FramebufferImageIndex;
    FI fs[]  = {
        FI::FB_IMAGE_INDEX_RESERVOIRS_INITIAL,
        FI::FB_IMAGE_INDEX_ALBEDO,
        FI::FB_IMAGE_INDEX_NORMAL,
        FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS,
        FI::FB_IMAGE_INDEX_DEPTH_WORLD,
        FI::FB_IMAGE_INDEX_DEPTH_GRAD,
        FI::FB_IMAGE_INDEX_SURFACE_POSITION,
        FI::FB_IMAGE_INDEX_SURFACE_POSITION_PREV,
        FI::FB_IMAGE_INDEX_NORMAL_PREV,
        FI::FB_IMAGE_INDEX_DEPTH_WORLD_PREV,
        FI::FB_IMAGE_INDEX_METALLIC_ROUGHNESS_PREV,
        FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
        FI::FB_IMAGE_INDEX_DIRECT_HIT_DIST,
        FI::FB_IMAGE_INDEX_DIRECT_HIT_DIST_PREV,
        FI::FB_IMAGE_INDEX_RESERVOIRS_PREV,
        FI::FB_IMAGE_INDEX_NRD_CONFIDENCE_RAW,
        FI::FB_IMAGE_INDEX_NRD_PENUMBRA_RAW,
    };
    params.framebuffers->BarrierMultiple( params.cmd, params.frameIndex, fs );


    TraceRays( params.cmd, SBT_INDEX_RAYGEN_DIRECT, params.width, params.height );
}

void PathTracer::TraceIndirectllumination( const TraceParams& params )
{
    using FI = FramebufferImageIndex;
    {
        CmdLabel label( params.cmd, "Indirect illumination - Init" );

        FI       fs[] = {
            FI::FB_IMAGE_INDEX_UNFILTERED_SPECULAR,
        };
        params.framebuffers->BarrierMultiple( params.cmd, params.frameIndex, fs );


        TraceRays( params.cmd,
                   SBT_INDEX_RAYGEN_INDIRECT_INIT,
                   ( params.width + 1u ) / 2u,
                   ( params.height + 1u ) / 2u );
    }
    {
        CmdLabel label( params.cmd, "Indirect illumination - Final" );

        FI fsFinal[] = {
            FI::FB_IMAGE_INDEX_UNFILTERED_SPECULAR,
            FI::FB_IMAGE_INDEX_UNFILTERED_INDIR,
            FI::FB_IMAGE_INDEX_VIEW_DIRECTION,
            FI::FB_IMAGE_INDEX_INDIR_LIGHT_DIR,
            FI::FB_IMAGE_INDEX_NRD_CONFIDENCE_RAW,
            FI::FB_IMAGE_INDEX_NRD_CONF_HISTORY_PREV,
        };
        params.framebuffers->BarrierMultiple( params.cmd, params.frameIndex, fsFinal );

        params.restirBuffers->BarrierInitial( params.cmd );

        VkDescriptorSet sets[] = {
            params.framebuffers->GetDescSet( params.frameIndex ),
            params.uniformDescSet,
            params.lightManagerDescSet,
            params.restirBuffers->GetDescSet( params.frameIndex ),
        };

        vkCmdBindDescriptorSets( params.cmd,
                                 VK_PIPELINE_BIND_POINT_COMPUTE,
                                 indirectFinalPipelineLayout,
                                 0,
                                 static_cast< uint32_t >( std::size( sets ) ),
                                 sets,
                                 0,
                                 nullptr );

        vkCmdBindPipeline( params.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, indirectFinalPipeline );

        uint32_t wgCountX = Utils::GetWorkGroupCount( params.width, COMPUTE_COMPOSE_GROUP_SIZE_X );
        uint32_t wgCountY = Utils::GetWorkGroupCount( params.height, COMPUTE_COMPOSE_GROUP_SIZE_Y );
        vkCmdDispatch( params.cmd, wgCountX, wgCountY, 1 );
    }
}

void PathTracer::TraceVolumetric( const TraceParams& params )
{
    CmdLabel label( params.cmd, "Volumetric illumination" );

    TraceRays( params.cmd,
               SBT_INDEX_RAYGEN_VOLUMETRIC,
               VOLUMETRIC_SIZE_X,
               VOLUMETRIC_SIZE_Y,
               VOLUMETRIC_SIZE_Z );
}
