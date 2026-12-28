#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_CURSOR_PALETTE_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_CURSOR_PALETTE_H

#include <engine/graphics.h>

namespace BestClientCursor
{
	struct SPalette
	{
		ColorRGBA m_Outline{0x000000};
		ColorRGBA m_Tip{0xffda28};
		ColorRGBA m_Base{0xff9000};
		ColorRGBA m_Middle{0xffb000};
		ColorRGBA m_ActiveTip{0xfff59c};
		ColorRGBA m_ActiveBase{0xffc000};
	};

	const SPalette &Palette();
	IGraphics::CTextureHandle Load(IGraphics *pGraphics, const char *pName, bool AsDir, const char *pDefault);
}

#endif
