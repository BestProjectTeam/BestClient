#version 450
#extension GL_ARB_separate_shader_objects : enable

#ifdef TW_TEXTURED
layout(binding = 0) uniform sampler2D gTextureSampler;
// bestclient
layout(push_constant) uniform SPrimitive {
	layout(offset = 32) int gAlphaMask;
} gPrimitive;
// bestclient
#endif

layout(location = 0) noperspective in vec2 texCoord;
layout(location = 1) noperspective in vec4 vertColor;

layout(location = 0) out vec4 FragClr;
void main()
{
#ifdef TW_TEXTURED
	vec4 tex = texture(gTextureSampler, texCoord);
	// bestclient
	if(gPrimitive.gAlphaMask != 0)
		tex.rgb = vec3(1.0);
	// bestclient
	FragClr = tex * vertColor;
#else
	FragClr = vertColor;
#endif
}
