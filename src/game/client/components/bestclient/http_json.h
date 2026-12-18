/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_HTTP_JSON_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_HTTP_JSON_H

#include <engine/http.h>
#include <engine/shared/json.h>

namespace BestClient
{
	inline json_value *ParseBoundedJson(const char *pData, size_t Size, unsigned long MaxMemory, int MaxDepth = 16)
	{
		if(!pData || !Size)
			return nullptr;

		int Depth = 0;
		bool InString = false;
		for(size_t i = 0; i < Size; ++i)
		{
			const unsigned char Ch = pData[i];
			if(InString && Ch == '\\')
				++i;
			else if(Ch == '"')
				InString = !InString;
			else if(!InString && (Ch == '{' || Ch == '['))
			{
				if(++Depth > MaxDepth)
					return nullptr;
			}
			else if(!InString && (Ch == '}' || Ch == ']') && --Depth < 0)
				return nullptr;
		}
		if(InString || Depth != 0)
			return nullptr;

		json_settings Settings{};
		Settings.max_memory = MaxMemory;
		return JsonParseEx(&Settings, pData, Size, nullptr);
	}

	inline json_value *ParseHttpJsonBody(const IHttpRequest &Request, unsigned long MaxMemory, int MaxDepth = 16)
	{
		unsigned char *pData;
		size_t Size;
		Request.Result(&pData, &Size);
		return ParseBoundedJson(reinterpret_cast<const char *>(pData), Size, MaxMemory, MaxDepth);
	}

	inline json_value *ParseHttpJson(const IHttpRequest &Request, unsigned long MaxMemory, int MaxDepth = 16)
	{
		return Request.StatusCode() == 200 ? ParseHttpJsonBody(Request, MaxMemory, MaxDepth) : nullptr;
	}
}

#endif
