/* Copyright © 2026 BestProject Team */
#include "discord_rpc.h"

#include <base/dbg.h>
#include <base/hash.h>
#include <base/log.h>
#include <base/mem.h>
#include <base/net.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/discord.h>
#include <engine/http.h>
#include <engine/shared/config.h>

#include <array>
#include <memory>
#include <string>

#if defined(CONF_DISCORD)
#if defined(CONF_FAMILY_WINDOWS)
#define IStorage BCDiscordIStorage
#endif
#include <discord_game_sdk.h>
#if defined(CONF_FAMILY_WINDOWS)
#undef IStorage
#endif

typedef enum EDiscordResult(DISCORD_API *FDiscordCreate)(DiscordVersion, struct DiscordCreateParams *, struct IDiscordCore **);

#if defined(CONF_DISCORD_DYNAMIC)
#include <dlfcn.h>
static FDiscordCreate GetDiscordCreate()
{
	void *pSdk = dlopen("discord_game_sdk.so", RTLD_NOW);
	if(!pSdk)
	{
		return nullptr;
	}
	return (FDiscordCreate)dlsym(pSdk, "DiscordCreate");
}
#else
static FDiscordCreate GetDiscordCreate()
{
	return DiscordCreate;
}
#endif

class CDiscord : public IDiscord
{
	struct SActivityVisibility
	{
		bool m_ShowNick;
		bool m_ShowMap;

		bool operator==(const SActivityVisibility &Other) const = default;
	};

	DiscordActivity m_Activity;
	SActivityVisibility m_ActivityVisibility{};
	const char *m_pPublishedLogo = nullptr;
	bool m_UpdateActivity = false;
	int64_t m_LastActivityUpdate = 0;
	bool m_ShowMap = true;

	IDiscordCore *m_pCore = nullptr;
	IDiscordActivityEvents m_ActivityEvents;
	IDiscordActivityManager *m_pActivityManager = nullptr;

	FDiscordCreate m_pfnDiscordCreate = nullptr;
	bool m_Enabled = false;

	static constexpr char SKIN_URL_FALLBACK[] = "https://best-client-api.vercel.app/api/assemble-foot/default.png";

	std::string m_SkinImageUrl;
	bool m_SkinImageChecked = true;
	bool m_SkinImageValid = false;
	bool m_SkinImageCheckCancelled = false;
	size_t m_SkinImageRetries = 0;
	int64_t m_NextSkinImageCheck = 0;
	std::shared_ptr<IHttpRequest> m_pSkinImageCheckRequest;

	void StartSkinImageCheck()
	{
		IHttp *pHttp = Kernel() ? Kernel()->RequestInterface<IHttp>() : nullptr;
		if(!pHttp)
		{
			m_SkinImageChecked = true;
			return;
		}

		m_SkinImageCheckCancelled = false;
		m_pSkinImageCheckRequest = HttpHead(m_SkinImageUrl.c_str());
		m_pSkinImageCheckRequest->Timeout(CTimeout{1500, 3000, 500, 2});
		m_pSkinImageCheckRequest->LogProgress(HTTPLOG::NONE);
		m_pSkinImageCheckRequest->FailOnErrorStatus(false);
		pHttp->Run(m_pSkinImageCheckRequest);
	}

	void CancelSkinImageCheck()
	{
		if(m_pSkinImageCheckRequest && !m_SkinImageCheckCancelled)
		{
			m_SkinImageCheckCancelled = true;
			if(!m_pSkinImageCheckRequest->Done())
				m_pSkinImageCheckRequest->Abort();
		}
	}

	void ProcessSkinImageCheck(int64_t Now)
	{
		if(!m_pSkinImageCheckRequest || !m_pSkinImageCheckRequest->Done())
			return;

		std::shared_ptr<IHttpRequest> pRequest = std::move(m_pSkinImageCheckRequest);
		if(m_SkinImageCheckCancelled)
			return;

		const EHttpState State = pRequest->State();
		const int Status = State == EHttpState::DONE ? pRequest->StatusCode() : 0;
		constexpr std::array<int, 3> aRetrySeconds = {5, 15, 60};
		if(m_SkinImageRetries < aRetrySeconds.size() &&
			(State == EHttpState::ERROR || Status == 429 || (Status >= 500 && Status < 600)))
		{
			m_NextSkinImageCheck = Now + aRetrySeconds[m_SkinImageRetries++] * time_freq();
			return;
		}
		m_SkinImageChecked = true;
		m_SkinImageValid = Status >= 200 && Status < 300;
		if(m_SkinImageValid)
			m_UpdateActivity = true;
	}

	void SetSkinImageUrl(const char *pUrl)
	{
		if(m_SkinImageUrl == pUrl)
			return;
		CancelSkinImageCheck();
		m_SkinImageUrl = pUrl;
		m_SkinImageChecked = m_SkinImageUrl.empty() || m_SkinImageUrl == SKIN_URL_FALLBACK;
		m_SkinImageValid = false;
		m_SkinImageRetries = 0;
		m_NextSkinImageCheck = 0;
	}

	void SetSkinImage(const char *pSkinName)
	{
		if(!pSkinName || pSkinName[0] == '\0')
		{
			SetSkinImageUrl("");
			return;
		}

		constexpr char aSkinUrlPrefix[] = "https://best-client-api.vercel.app/api/assemble-foot/";
		constexpr char aSkinUrlSuffix[] = ".png";
		const int MaxEscapedSkinNameLength = (int)sizeof(m_Activity.assets.small_image) -
						     (int)sizeof(aSkinUrlPrefix) - (int)sizeof(aSkinUrlSuffix) + 1;
		char aEscapedSkinName[128];
		EscapeUrl(aEscapedSkinName, sizeof(aEscapedSkinName), pSkinName);
		if(aEscapedSkinName[0] == '\0' || str_length(aEscapedSkinName) > MaxEscapedSkinNameLength)
			str_copy(aEscapedSkinName, "default");

		char aUrl[sizeof(m_Activity.assets.small_image)];
		str_format(aUrl, sizeof(aUrl), "%s%s%s", aSkinUrlPrefix, aEscapedSkinName, aSkinUrlSuffix);
		SetSkinImageUrl(aUrl);
	}

public:
	bool Init(FDiscordCreate pfnDiscordCreate)
	{
		m_pfnDiscordCreate = pfnDiscordCreate;
		m_Enabled = false;
		ClearGameInfo();
		return InitDiscord();
	}
	bool InitDiscord()
	{
		if(m_pCore)
		{
			m_pCore->destroy(m_pCore);
			m_pCore = nullptr;
			m_pActivityManager = nullptr;
		}
		if(!m_Enabled)
			return false;

		mem_zero(&m_ActivityEvents, sizeof(m_ActivityEvents));

		m_ActivityEvents.on_activity_join = &CDiscord::OnActivityJoin;
		m_pActivityManager = nullptr;

		DiscordCreateParams Params;
		DiscordCreateParamsSetDefault(&Params);

		Params.client_id = 1444576875774083133;
		Params.flags = EDiscordCreateFlags::DiscordCreateFlags_NoRequireDiscord;
		Params.event_data = this;
		Params.activity_events = &m_ActivityEvents;

		int Error = m_pfnDiscordCreate(DISCORD_VERSION, &Params, &m_pCore);

		if(Error != DiscordResult_Ok)
		{
			m_pCore = nullptr;
			dbg_msg("discord", "error initializing discord instance, error=%d", Error);
			return true;
		}

		if(!m_pCore)
		{
			dbg_msg("discord", "discord initialization returned no core");
			return true;
		}

		m_pActivityManager = m_pCore->get_activity_manager(m_pCore);
		if(!m_pActivityManager)
		{
			dbg_msg("discord", "discord initialization returned no activity manager");
			m_pCore->destroy(m_pCore);
			m_pCore = nullptr;
			return true;
		}

		m_pActivityManager->register_command(m_pActivityManager, CONNECTLINK_DOUBLE_SLASH);
		m_pActivityManager->register_steam(m_pActivityManager, 412220);

		m_UpdateActivity = true;
		log_debug("discord", "initialized custom RPC (app_id=1444576875774083133)");

		return false;
	}

	void Update(bool Enabled) override
	{
		const bool NeedsUpdate = m_Enabled != Enabled;
		m_Enabled = Enabled;

		if(NeedsUpdate)
		{
			log_debug("discord", "rpc %s", m_Enabled ? "enabled" : "disabled");
			InitDiscord();
		}

		const SActivityVisibility Visibility{
			g_Config.m_BcDiscordRPCShowNick != 0,
			g_Config.m_BcDiscordRPCShowMap != 0,
		};
		const bool CanPublish = m_pCore && m_Enabled;
		const bool CanCheckSkin = CanPublish && m_Activity.instance && Visibility.m_ShowNick;
		const int64_t Now = time_get();
		if(!CanCheckSkin)
			CancelSkinImageCheck();
		ProcessSkinImageCheck(Now);
		if(CanCheckSkin && !m_SkinImageChecked && !m_pSkinImageCheckRequest && Now >= m_NextSkinImageCheck)
			StartSkinImageCheck();

		if(CanPublish)
		{
			static constexpr const char *s_apModernLogos[] = {"modern", "modern_gold", "modern_pink", "modern_blue", "modern_purple"};
			const char *pLogo = g_Config.m_BcDiscordRPCModernLogo ? s_apModernLogos[g_Config.m_BcDiscordRPCLogoStyle] : "bestclientlogo";
			if(m_pPublishedLogo != pLogo || (m_Activity.instance && m_ActivityVisibility != Visibility))
				m_UpdateActivity = true;

			if(m_UpdateActivity && Now > m_LastActivityUpdate + time_freq() * 5)
			{
				m_UpdateActivity = false;
				m_LastActivityUpdate = Now;
				m_ActivityVisibility = Visibility;
				m_pPublishedLogo = pLogo;

				DiscordActivity Activity = m_Activity;
				str_copy(Activity.assets.large_image, pLogo);
				if(!Visibility.m_ShowNick)
					Activity.assets.small_text[0] = '\0';
				else if(!m_SkinImageUrl.empty())
					str_copy(Activity.assets.small_image, m_SkinImageValid ? m_SkinImageUrl.c_str() : SKIN_URL_FALLBACK);
				if(!Visibility.m_ShowMap)
				{
					Activity.state[0] = '\0';
					Activity.party.size = {};
				}
				m_pActivityManager->update_activity(m_pActivityManager, &Activity, nullptr, nullptr);
			}

			m_pCore->run_callbacks(m_pCore);
		}
	}

	void ClearGameInfo() override
	{
		SetSkinImageUrl("");

		mem_zero(&m_Activity, sizeof(DiscordActivity));

		str_copy(m_Activity.assets.large_text, "discord.gg/bestclient");
		str_copy(m_Activity.details, "discord.gg/bestclient");
		m_Activity.timestamps.start = 0;
		m_Activity.instance = false;

		m_UpdateActivity = true;
	}

	void SetGameInfo(const CServerInfo &ServerInfo, const char *pMapName, const char *pPlayerName, const char *pSkinName, bool ShowMap, bool Registered) override
	{
		mem_zero(&m_Activity, sizeof(DiscordActivity));

		str_copy(m_Activity.assets.large_text, "discord.gg/bestclient");
		m_Activity.timestamps.start = time_timestamp();
		m_Activity.instance = true;
		m_ShowMap = ShowMap;

		SetSkinImage(pSkinName);

		if(pPlayerName && pPlayerName[0] != '\0')
		{
			str_copy(m_Activity.assets.small_text, pPlayerName);
		}
		else
		{
			str_copy(m_Activity.assets.small_text, "BestClient player");
		}

		str_copy(m_Activity.details, "discord.gg/bestclient");
		UpdateMapName(ServerInfo, pMapName);
		m_Activity.party.size.current_size = ServerInfo.m_NumClients;
		m_Activity.party.size.max_size = ServerInfo.m_MaxClients;
		m_Activity.party.privacy = Registered ? DiscordActivityPartyPrivacy_Public : DiscordActivityPartyPrivacy_Private;

		if(!Registered)
		{
			char aPartyId[sizeof(m_Activity.party.id)];
			secure_random_password(aPartyId, sizeof(aPartyId), 64);
			str_copy(m_Activity.party.id, aPartyId);
		}
		UpdateServerIp(ServerInfo);

		m_UpdateActivity = true;
	}

	void UpdateServerInfo(const CServerInfo &ServerInfo, const char *pMapName, const char *pPlayerName, const char *pSkinName) override
	{
		if(!m_Activity.instance)
			return;

		UpdateServerIp(ServerInfo);

		SetSkinImage(pSkinName);
		if(pPlayerName && pPlayerName[0] != '\0')
		{
			str_copy(m_Activity.assets.small_text, pPlayerName);
		}

		UpdateMapName(ServerInfo, pMapName);
		m_Activity.party.size.max_size = ServerInfo.m_MaxClients;
		m_UpdateActivity = true;
	}

	void UpdatePlayerCount(int Count) override
	{
		if(!m_Activity.instance)
			return;

		if(m_Activity.party.size.current_size == Count)
			return;

		m_Activity.party.size.current_size = Count;
		m_UpdateActivity = true;
	}

	void UpdateMapName(const CServerInfo &ServerInfo, const char *pMapName)
	{
		if(m_ShowMap)
		{
			const char *pDisplayMap = (pMapName && pMapName[0] != '\0') ? pMapName : ServerInfo.m_aMap;
			if(pDisplayMap[0] != '\0')
				str_copy(m_Activity.state, pDisplayMap);
		}
	}

	void UpdateServerIp(const CServerInfo &ServerInfo)
	{
		if(!m_Activity.instance)
			return;

		if(str_length(ServerInfo.m_aAddress) < (int)sizeof(m_Activity.secrets.join))
		{
			str_copy(m_Activity.secrets.join, ServerInfo.m_aAddress);
		}
		else
		{
			char aAddr[NETADDR_MAXSTRSIZE];
			net_addr_str(&ServerInfo.m_aAddresses[0], aAddr, sizeof(aAddr), true);
			str_copy(m_Activity.secrets.join, aAddr);
		}

		if(m_Activity.party.privacy == DiscordActivityPartyPrivacy_Public)
		{
			char aPartyId[SHA256_MAXSTRSIZE];
			SHA256_DIGEST PartyIdSha256 = sha256(m_Activity.secrets.join, str_length(m_Activity.secrets.join));
			sha256_str(PartyIdSha256, aPartyId, sizeof(aPartyId));
			str_copy(m_Activity.party.id, aPartyId);
		}
	}

	static void DISCORD_CALLBACK OnActivityJoin(void *pEventData, const char *pSecret)
	{
		if(!pEventData || !pSecret || pSecret[0] == '\0')
			return;

		CDiscord *pSelf = static_cast<CDiscord *>(pEventData);
		IClient *pClient = pSelf->Kernel()->RequestInterface<IClient>();
		if(pClient)
			pClient->Connect(pSecret);
	}

	~CDiscord() override
	{
		CancelSkinImageCheck();
		if(m_pCore)
			m_pCore->destroy(m_pCore);
	}
};

static IDiscord *CreateBestClientDiscordImpl()
{
	FDiscordCreate pfnDiscordCreate = GetDiscordCreate();
	if(!pfnDiscordCreate)
	{
		return nullptr;
	}
	CDiscord *pDiscord = new CDiscord();
	if(pDiscord->Init(pfnDiscordCreate))
	{
		delete pDiscord;
		return nullptr;
	}
	return pDiscord;
}
#else
static IDiscord *CreateBestClientDiscordImpl()
{
	return nullptr;
}
#endif

IDiscord *CreateBestClientDiscord()
{
	return CreateBestClientDiscordImpl();
}
