uniform sampler2D gTextureSampler;
// bestclient
uniform bool gAlphaMask;
// bestclient

noperspective in vec2 texCoord;
noperspective in vec4 vertColor;

out vec4 FragClr;
void main()
{
#ifdef TW_TEXTURED
	vec4 tex = texture(gTextureSampler, texCoord);
	// bestclient
	if(gAlphaMask)
		tex.rgb = vec3(1.0);
	// bestclient
	FragClr = tex * vertColor;
#else
	FragClr = vertColor;
#endif
}
