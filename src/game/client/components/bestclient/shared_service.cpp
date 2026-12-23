#include "shared_service.h"

#include <base/net.h>
#include <base/secure.h>

#include <engine/http.h>

#include <game/client/gameclient.h>

#include <algorithm>

namespace BestClientService
{
	std::string NormalizeEndpoint(std::string_view Value)
	{
#if defined(CONF_PLATFORM_EMSCRIPTEN)
		return {};
#else
		if(Value.size() > 180)
			return {};
		if(!Value.empty() && Value.back() == '/')
			Value.remove_suffix(1);
		const bool Loopback = Value.compare(0, 7, "http://") == 0;
		if(!Loopback && Value.compare(0, 8, "https://") != 0)
			return {};
		std::string_view Host = Value.substr(Loopback ? 7 : 8);
		std::string_view Port;
		if(!Host.empty() && Host.front() == '[')
		{
			const auto End = Host.find(']');
			if(End == std::string_view::npos)
				return {};
			Port = Host.substr(End + 1);
			Host = Host.substr(0, End + 1);
			const std::string Address(Host);
			NETADDR NetAddr;
			if(net_addr_from_str(&NetAddr, Address.c_str()) != 0 || NetAddr.type != NETTYPE_IPV6)
				return {};
		}
		else
		{
			const auto Colon = Host.find(':');
			if(Colon != std::string_view::npos)
			{
				Port = Host.substr(Colon);
				Host = Host.substr(0, Colon);
			}
			if(Host.empty() || !std::all_of(Host.begin(), Host.end(), [](char C) {
				   return (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '.' || C == '-';
			   }))
				return {};
		}
		if(Loopback && Host != "127.0.0.1" && Host != "[::1]")
			return {};
		if(!Port.empty())
		{
			if(Port.front() != ':' || Port.size() < 2 || Port.size() > 6)
				return {};
			unsigned Number = 0;
			for(char C : Port.substr(1))
			{
				if(C < '0' || C > '9')
					return {};
				Number = Number * 10 + C - '0';
			}
			if(Number == 0 || Number > 65535)
				return {};
		}
		return std::string(Value);
#endif
	}

	std::string NewSession()
	{
		unsigned char aRandom[16];
		secure_random_fill(aRandom, sizeof(aRandom));
		constexpr char aHex[] = "0123456789abcdef";
		std::string Token;
		for(unsigned char Byte : aRandom)
		{
			Token += aHex[Byte >> 4];
			Token += aHex[Byte & 15];
		}
		return Token;
	}

	std::shared_ptr<IHttpRequest> RunRequest(CGameClient &Game, const std::string &Endpoint, std::unique_ptr<IHttpRequest> pRequest, int MaxSize)
	{
		pRequest->Timeout(CTimeout{2000, 5000, 0, 0});
		pRequest->MaxResponseSize(MaxSize);
		pRequest->LogProgress(HTTPLOG::NONE);
		const bool Loopback = Endpoint.compare(0, 7, "http://") == 0;
		pRequest->AllowHttp(Loopback);
		pRequest->DirectConnection(Loopback);
		pRequest->FollowRedirects(false);
		pRequest->FailOnErrorStatus(false);
		std::shared_ptr<IHttpRequest> pShared(std::move(pRequest));
		Game.Http()->Run(pShared);
		return pShared;
	}

	bool IsShallowJson(const unsigned char *pData, size_t Size, int MaxDepth)
	{
		int Depth = 0;
		bool Quoted = false;
		for(size_t Index = 0; Index < Size; ++Index)
		{
			const unsigned char Ch = pData[Index];
			if(Quoted && Ch == '\\')
			{
				++Index;
				continue;
			}
			if(Ch == '"')
				Quoted = !Quoted;
			if(Quoted)
				continue;
			if(Ch == '[' || Ch == '{')
			{
				if(++Depth > MaxDepth)
					return false;
			}
			else if(Ch == ']' || Ch == '}')
			{
				if(--Depth < 0)
					return false;
			}
		}
		return !Quoted && Depth == 0;
	}
}
