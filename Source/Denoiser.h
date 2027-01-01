#pragma once

#include <memory>
#include "Buffer.h"
#include "ShaderManager.h"
#include "Framebuffers.h"
#include "GlobalUniform.h"
#include "IFramebuffersDependency.h"

#ifdef RG_USE_NVIDIA_NRD
#include <NRI.h>
#include <Extensions/NRIRayTracing.h>
#include <Extensions/NRIHelper.h>
#include <Extensions/NRIWrapperVK.h>
#include <NRD.h>
#include <NRDIntegration.h>
#endif

namespace RTGL1
{

class Framebuffers;
class GlobalUniform;
class LightManager;
class ShaderManager;

enum class NrdDenoiserMethod
{
    Reblur,
    Relax
};

class Denoiser final : public IShaderDependency, public IFramebuffersDependency
{
public:
    Denoiser( VkInstance instance,
              VkDevice device,
              VkPhysicalDevice physDevice,
              uint32_t graphicsQueueFamilyIndex,
              std::shared_ptr< MemoryAllocator > allocator,
              std::shared_ptr< Framebuffers > framebuffers,
              const ShaderManager& shaderManager,
              const GlobalUniform& uniform,
              const LightManager& lightManager );
    ~Denoiser() override;

    Denoiser( const Denoiser& other ) = delete;
    Denoiser( Denoiser&& other ) noexcept = delete;
    Denoiser& operator=( const Denoiser& other ) = delete;
    Denoiser& operator=( Denoiser&& other ) noexcept = delete;

    void UpdatePerFrameSettings( double wallTimeDelta, float worldScale );
    void FillUniformHitDistParams( float outParams[ 4 ] ) const;

    void Denoise( VkCommandBuffer cmd,
                  uint32_t frameIndex,
                  const std::shared_ptr< const GlobalUniform >& uniform,
                  const LightManager& lightManager,
                  RgFloat2D jitter,
                  double wallTimeDelta,
                  bool resetAccumulation );

    void OnShaderReload( const ShaderManager* shaderManager ) override;
    void OnFramebuffersPreDestroy() override;
    void OnFramebuffersSizeChange( const ResolutionState& resolutionState ) override;

    void SetMethod( NrdDenoiserMethod method );
    NrdDenoiserMethod GetMethod() const;

    bool& GetAdaptiveAccumulation();

#ifdef RG_USE_NVIDIA_NRD
    nrd::ReblurSettings& GetReblurSettings();
    nrd::RelaxSettings& GetRelaxSettings();
#endif

private:
    void CreateGlassPresenceResources( MemoryAllocator& allocator );
    void DestroyGlassPresenceResources();
    void CreatePipelineLayout( VkDescriptorSetLayout* pSetLayouts, uint32_t setLayoutCount );
    void CreatePipelines( const ShaderManager* shaderManager );
    void DestroyPipelines();
    void RecreateNrd( uint32_t width, uint32_t height );

private:
    VkInstance instance;
    VkDevice device;
    VkPhysicalDevice physDevice;
    uint32_t queueFamilyIndex;

    std::shared_ptr< Framebuffers > framebuffers;

    Buffer glassPresenceBuffers[ MAX_FRAMES_IN_FLIGHT ];
    uint32_t* glassPresenceMapped[ MAX_FRAMES_IN_FLIGHT ];
    VkDescriptorSetLayout glassPresenceDescSetLayout;
    VkDescriptorPool glassPresenceDescPool;
    VkDescriptorSet glassPresenceDescSets[ MAX_FRAMES_IN_FLIGHT ];
    uint32_t glassActiveCountdown;

    VkPipelineLayout pipelineLayout;
    VkPipeline prepassPipeline;
    VkPipeline postprocessPipeline;

    uint32_t renderWidth;
    uint32_t renderHeight;
    RgFloat2D prevJitter;

    NrdDenoiserMethod currentMethod;
    NrdDenoiserMethod initializedMethod;
    bool adaptiveAccumulation;
    float smoothedFrameTimeSec;

#ifdef RG_USE_NVIDIA_NRD
    nrd::Integration nrdIntegration;
    nrd::Integration nrdIntegrationIndir;
    nrd::Integration nrdIntegrationGlass;
    nrd::ReblurSettings reblurSettings;
    nrd::RelaxSettings relaxSettings;
    nrd::ReblurSettings indirReblurSettings;
    nrd::RelaxSettings indirRelaxSettings;
    nrd::ReblurSettings glassReflReblurSettings;
    nrd::RelaxSettings glassReflRelaxSettings;
    nrd::SigmaSettings sigmaSettings;
    bool nrdInitialized;
    bool needsClearAndRestart;
    bool prevHasSun;
    bool prevGlassEnabled;
#endif
};

}
