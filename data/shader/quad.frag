#ifdef TW_QUAD_TEXTURED
uniform sampler2D gTextureSampler;
#endif

noperspective in vec4 QuadColor;
#ifdef TW_QUAD_TEXTURED
noperspective in vec2 TexCoord;
#endif

out vec4 FragClr;
void main()
{
#ifdef TW_QUAD_TEXTURED
	vec4 TexColor = texture(gTextureSampler, TexCoord);
	FragClr = TexColor * QuadColor;
#else
	FragClr = QuadColor;
#endif
}
