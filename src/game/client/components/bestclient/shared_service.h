#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_SHARED_SERVICE_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_SHARED_SERVICE_H

#include <memory>
#include <string>
#include <string_view>

class CGameClient;
class IHttpRequest;

namespace BestClientService
{
	std::string NormalizeEndpoint(std::string_view Value);
	std::string NewSession();
	std::shared_ptr<IHttpRequest> RunRequest(CGameClient &Game, const std::string &Endpoint, std::unique_ptr<IHttpRequest> pRequest, int MaxSize);
	bool IsShallowJson(const unsigned char *pData, size_t Size, int MaxDepth = 3);
}

#endif
