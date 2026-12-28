#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_CLIENTINDICATOR_RELEASE_SESSION_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_CLIENTINDICATOR_RELEASE_SESSION_H

#include <engine/shared/uuid_manager.h>

#include <cstddef>
#include <cstdint>
#include <memory>

class IEngine;
class IHttp;
class IHttpRequest;
class IStorage;
class CReleaseFileJob;

class CReleaseSession
{
	std::shared_ptr<CReleaseFileJob> m_pHash;
	std::shared_ptr<CReleaseFileJob> m_pProof;
	std::shared_ptr<IHttpRequest> m_pRequest;
	int64_t m_NextAttempt = 0;
	int64_t m_Expires = 0;
	bool m_Rejected = false;
	CUuid m_Id{};
	char m_aSecret[65] = {};

	void Post(IHttp *pHttp, const char *pUrl, const unsigned char *pData, size_t Size);

public:
	void Reset();
	void Update(IEngine *pEngine, IHttp *pHttp, IStorage *pStorage, const CUuid &Instance);
	bool Active() const { return m_aSecret[0] != 0; }
	bool Rejected() const { return m_Rejected; }
	const CUuid &Id() const { return m_Id; }
	const char *Secret() const { return m_aSecret; }
};

#endif
