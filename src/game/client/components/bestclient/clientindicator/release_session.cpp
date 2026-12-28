#include "release_session.h"

#include "../version.h"
#include "indicator_server_ca.h"

#include <base/hash_ctxt.h>
#include <base/io.h>
#include <base/log.h>
#include <base/time.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <generated/engine/shared/indicator_signature.h>

#include <algorithm>
#include <cstring>
#include <string>

#if defined(CONF_PLATFORM_ANDROID)
#include <dlfcn.h>
#elif defined(CONF_PLATFORM_IOS)
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#endif

static IOHANDLE OpenReleaseFile()
{
#if defined(CONF_PLATFORM_ANDROID)
	static const unsigned char s_LibraryMarker = 0;
	Dl_info Info{};
	if(!dladdr(&s_LibraryMarker, &Info) || !Info.dli_fname)
		return nullptr;
	return io_open(Info.dli_fname, IOFLAG_READ);
#else
	return io_current_exe();
#endif
}

class CReleaseFileJob : public IJob
{
	static constexpr unsigned BLOCK_SIZE = 65536;
	unsigned char m_aChallenge[64] = {};
	bool m_Answer = false;
	std::string m_KeyPath;

	bool Calculate(IOHANDLE File)
	{
		m_Size = io_length(File);
		if(m_Size <= 0)
			return false;
		int64_t Start = 0;
#if defined(CONF_PLATFORM_IOS)
		const auto *pCode = getsectbyname("__TEXT", "__text");
		unsigned long TextSize = 0;
		if(!pCode || !getsegmentdata(&_mh_execute_header, "__TEXT", &TextSize) || TextSize > (uint64_t)m_Size ||
			pCode->offset >= TextSize || !pCode->size || pCode->size > TextSize - pCode->offset)
			return false;
		Start = pCode->offset;
		m_Size = (int64_t)TextSize - Start;
		if(io_seek(File, Start, EIoSeekOrigin::START))
			return false;
#endif
		unsigned char aBlock[BLOCK_SIZE];
		SHA256_CTX Hash;
		sha256_init(&Hash);
		if(m_Answer)
		{
			sha256_update(&Hash, m_aChallenge, 32);
			for(unsigned i = 32; i < sizeof(m_aChallenge); i += 4)
			{
				int64_t Index = 0;
				for(unsigned j = 0; j < 4; ++j)
					Index = Index * 256 + m_aChallenge[i + j];
				const int64_t Offset = Index * BLOCK_SIZE;
				if(Offset >= m_Size || io_seek(File, Start + Offset, EIoSeekOrigin::START))
					return false;
				const auto Size = (unsigned)std::min<int64_t>(BLOCK_SIZE, m_Size - Offset);
				if(io_read(File, aBlock, Size) != Size)
					return false;
				char aDigest[SHA256_MAXSTRSIZE];
				sha256_str(sha256(aBlock, Size), aDigest, sizeof(aDigest));
				sha256_update(&Hash, aDigest, sizeof(aDigest) - 1);
			}
			std::memcpy(m_aResponse, m_aChallenge, 32);
			std::memcpy(m_aResponse + 32, sha256_finish(&Hash).data, 32);
			const bool Signed = RustSignIndicatorInstallation(
				rust::Slice<const uint8_t>(reinterpret_cast<const uint8_t *>(m_KeyPath.data()), m_KeyPath.size()),
				rust::Slice<uint8_t>(m_aResponse, sizeof(m_aResponse)));
			if(!Signed)
				log_warn("indicator", "installation key unavailable; release verification not completed");
			return Signed;
		}
		else
		{
			for(int64_t Left = m_Size; Left > 0;)
			{
				const auto Size = (unsigned)std::min<int64_t>(BLOCK_SIZE, Left);
				if(io_read(File, aBlock, Size) != Size)
					return false;
				sha256_update(&Hash, aBlock, Size);
				Left -= Size;
			}
			sha256_str(sha256_finish(&Hash), m_aDigest, sizeof(m_aDigest));
		}
		return true;
	}

	void Run() override
	{
		if(IOHANDLE File = OpenReleaseFile())
		{
			m_Success = Calculate(File);
			io_close(File);
		}
	}

public:
	bool m_Success = false;
	int64_t m_Size = 0;
	char m_aDigest[SHA256_MAXSTRSIZE] = {};
	unsigned char m_aResponse[160] = {};

	CReleaseFileJob() = default;
	CReleaseFileJob(const unsigned char *pChallenge, const char *pKeyPath) :
		m_Answer(true),
		m_KeyPath(pKeyPath)
	{
		std::memcpy(m_aChallenge, pChallenge, sizeof(m_aChallenge));
	}
};

void CReleaseSession::Post(IHttp *pHttp, const char *pUrl, const unsigned char *pData, size_t Size)
{
	m_pRequest = HttpPost(pUrl, pData, Size);
	m_pRequest->MaxResponseSize(256);
	m_pRequest->FollowRedirects(false);
	m_pRequest->IpResolve(IPRESOLVE::V4);
	m_pRequest->VerifyPeer(true);
	m_pRequest->CaInfoBlob(INDICATOR_SERVER_CA, sizeof(INDICATOR_SERVER_CA) - 1);
	m_pRequest->FailOnErrorStatus(false);
	m_pRequest->LogProgress(HTTPLOG::SENSITIVE);
	pHttp->Run(m_pRequest);
}

void CReleaseSession::Reset()
{
	if(m_pRequest)
		m_pRequest->Abort();
	m_pRequest.reset();
	m_pProof.reset();
	m_NextAttempt = 0;
	m_Expires = 0;
	m_Id = {};
	std::memset(m_aSecret, 0, sizeof(m_aSecret));
	m_Rejected = false;
}

void CReleaseSession::Update(IEngine *pEngine, IHttp *pHttp, IStorage *pStorage, const CUuid &Instance)
{
	const int64_t Now = time_get();
	if(Active() && Now >= m_Expires)
		Reset();
	if(Now < m_NextAttempt)
		return;
	if(!m_pHash)
	{
		m_pHash = std::make_shared<CReleaseFileJob>();
		pEngine->AddJob(m_pHash);
		return;
	}
	if(!m_pHash->Done())
		return;
	if(m_pHash->State() != IJob::STATE_DONE || !m_pHash->m_Success)
	{
		m_pHash.reset();
		m_NextAttempt = Now + time_freq() * 60;
		return;
	}
	if(!m_pRequest)
	{
		if(!m_pProof)
		{
			std::string Body((const char *)Instance.m_aData, sizeof(Instance.m_aData));
			Body += m_pHash->m_aDigest;
			Body += " " + std::to_string(m_pHash->m_Size) + " " BESTCLIENT_VERSION;
			Post(pHttp, "https://150.241.70.188:8779/v4/challenge", (const unsigned char *)Body.data(), Body.size());
		}
		else if(m_pProof->Done())
		{
			if(m_pProof->State() == IJob::STATE_DONE && m_pProof->m_Success)
				Post(pHttp, "https://150.241.70.188:8779/v4/answer", m_pProof->m_aResponse, sizeof(m_pProof->m_aResponse));
			else
			{
				m_pProof.reset();
				m_NextAttempt = Now + time_freq() * 30;
			}
		}
		return;
	}
	if(!m_pRequest->Done())
		return;
	auto pRequest = std::move(m_pRequest);
	const bool Answer = m_pProof != nullptr;
	m_pProof.reset();
	m_NextAttempt = Now + time_freq() * 30;
	if(pRequest->State() != EHttpState::DONE)
		return;
	if(pRequest->StatusCode() == 403)
	{
		Reset();
		m_Rejected = true;
		m_NextAttempt = Now + time_freq() * 300;
		return;
	}
	if(pRequest->StatusCode() != 200)
		return;
	unsigned char *pData = nullptr;
	size_t Size = 0;
	pRequest->Result(&pData, &Size);
	if(!Answer && Size == 64)
	{
		if(!pStorage)
			return;
		char aKeyPath[IO_MAX_PATH_LENGTH];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, "bestclient-indicator.key", aKeyPath, sizeof(aKeyPath));
		m_pProof = std::make_shared<CReleaseFileJob>(pData, aKeyPath);
		pEngine->AddJob(m_pProof);
		m_NextAttempt = 0;
	}
	else if(Answer && Size == 80)
	{
		char aKey[SHA256_MAXSTRSIZE] = {};
		std::memcpy(aKey, pData + 16, 64);
		SHA256_DIGEST Digest;
		if(sha256_from_str(&Digest, aKey) != 0)
			return;
		std::memcpy(m_Id.m_aData, pData, 16);
		std::memcpy(m_aSecret, aKey, sizeof(aKey));
		m_Expires = Now + time_freq() * 895;
		m_NextAttempt = Now + time_freq() * 720;
		m_Rejected = false;
	}
}
