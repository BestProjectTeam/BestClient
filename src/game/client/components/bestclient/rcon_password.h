#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_RCON_PASSWORD_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_RCON_PASSWORD_H

#include <base/hash_ctxt.h>
#include <base/secure.h>
#include <base/str.h>

#include <engine/shared/jobs.h>

#include <memory>
#include <string>
#include <vector>

#define SALT_BYTES 8

extern "C" void bc_hash_rcon_password(const char *pPassword, const unsigned char *pSalt, unsigned char *pDigest);
extern "C" bool bc_verify_rcon_password(const char *pPassword, const unsigned char *pSalt, const unsigned char *pDigest);

class CRconPassword
{
	unsigned char m_aSalt[16]{};
	unsigned char m_aDigest[32]{};
	MD5_DIGEST m_LegacyHash{};
	bool m_Legacy = false;

public:
	static std::shared_ptr<const CRconPassword> Create(const char *pPassword)
	{
		auto pKey = std::make_shared<CRconPassword>();
		secure_random_fill(pKey->m_aSalt, sizeof(pKey->m_aSalt));
		bc_hash_rcon_password(pPassword, pKey->m_aSalt, pKey->m_aDigest);
		return pKey;
	}

	static std::shared_ptr<const CRconPassword> Parse(const char *pHash, const char *pSalt)
	{
		auto pKey = std::make_shared<CRconPassword>();
		if(const char *pDigest = str_startswith(pHash, "pbkdf2_sha256$600000$"))
		{
			if(str_hex_decode(pKey->m_aDigest, sizeof(pKey->m_aDigest), pDigest) ||
				str_hex_decode(pKey->m_aSalt, sizeof(pKey->m_aSalt), pSalt))
				return nullptr;
		}
		else
		{
			if(md5_from_str(&pKey->m_LegacyHash, pHash) || str_hex_decode(pKey->m_aSalt, SALT_BYTES, pSalt))
				return nullptr;
			pKey->m_Legacy = true;
		}
		return pKey;
	}

	bool Verify(const char *pPassword) const
	{
		if(!m_Legacy)
			return bc_verify_rcon_password(pPassword, m_aSalt, m_aDigest);
		MD5_CTX Md5;
		md5_init(&Md5);
		md5_update(&Md5, pPassword, str_length(pPassword));
		md5_update(&Md5, m_aSalt, SALT_BYTES);
		return md5_finish(&Md5) == m_LegacyHash;
	}
};

class CRconPasswordJob : public IJob
{
	std::string m_Password;
	std::vector<std::pair<int, std::shared_ptr<const CRconPassword>>> m_vKeys;

	void Run() override
	{
		for(const auto &[Slot, pKey] : m_vKeys)
		{
			if(pKey->Verify(m_Password.c_str()))
			{
				m_Slot = Slot;
				m_pKey = pKey;
				break;
			}
		}
		m_Password.clear();
	}

public:
	std::shared_ptr<const CRconPassword> m_pKey;
	int m_Slot = -1;
	bool m_SendCommands;
	std::string m_ReservedLevel;

	CRconPasswordJob(const char *pPassword, bool SendCommands, const char *pReservedLevel = "") :
		m_Password(pPassword), m_SendCommands(SendCommands), m_ReservedLevel(pReservedLevel)
	{
		Abortable(true);
	}

	void Add(int Slot, const std::shared_ptr<const CRconPassword> &pKey)
	{
		m_vKeys.emplace_back(Slot, pKey);
	}
};

#endif
