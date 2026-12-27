#version 460
#extension GL_EXT_ray_tracing : require

#include "ShaderCommonGLSLFunc.h"

layout(location = PAYLOAD_INDEX_SHADOW) rayPayloadInEXT ShPayloadShadow g_payloadShadow;

void main()
{
    g_payloadShadow.isShadowed = 1;
    g_payloadShadow.hitDistance = gl_HitTEXT;
}
