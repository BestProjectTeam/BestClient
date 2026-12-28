#ifndef GAME_SERVER_UI_H
#define GAME_SERVER_UI_H

#include <chrono>
#include <span>
#include <string_view>

namespace ServerUi
{
	constexpr int VERSION = 1;
	constexpr int MAX_PAGES = 2;
	constexpr int MAX_ITEMS = 32;
	constexpr int MAX_TITLE = 64;
	constexpr int MAX_CAPTION = 128;
	constexpr int MAX_TEXT = 4096;
	constexpr int MAX_DOCUMENT = 8192;
	constexpr int MAX_PAYLOAD = 800;

	constexpr int CAP_MENU = 1;
	constexpr int CAP_HUD = 1 << 1;
	constexpr int CAP_NOTICES = 1 << 2;
	constexpr int CAP_WORLD = 1 << 3;
	constexpr int CAP_CONTEXT = 1 << 4;
	constexpr int CAP_INTERACT = 1 << 5;
	constexpr int CAP_TUTORIAL = 1 << 6;
	constexpr int CAP_FX = 1 << 7;
	constexpr int CAP_COSMETIC = 1 << 8;
	constexpr int CAP_CAMERA = 1 << 9;
	constexpr int ALL_CAPS = (1 << 10) - 1;
	constexpr int MODULE_VERSION = 1;
	constexpr int BEACON_RADIUS = 150;
	enum class EEvent
	{
		INITIAL,
		SCORE,
		CLAIM,
		PROFILE,
		CAMERA
	};
	struct CModules
	{
		int m_Revision = 0;
		int m_Score = 0;
		bool m_Claimed = false;
		EEvent m_Event = EEvent::INITIAL;
		int m_Value = 0;
		bool Decode(std::span<const unsigned char> Data, int Nonce, int Revision, int Caps);
	};
	struct CWorld
	{
		int m_Generation = 0;
		int m_X = 0;
		int m_Y = 0;
		int m_Target = -1;
		int m_TargetGeneration = 0;
		bool Decode(std::span<const unsigned char> Data, int Nonce, int Revision, int Caps);
	};

	using TClock = std::chrono::steady_clock;
	bool ReadFields(std::span<const unsigned char> Data, std::span<int> Fields);

	class CBudget
	{
		TClock::time_point m_Last{};
		double m_Tokens = 0;
		double m_Rate;
		double m_Burst;

	public:
		CBudget(int Rate, int Burst) : m_Tokens(Burst), m_Rate(Rate), m_Burst(Burst) {}
		bool Take(TClock::time_point Now, int Cost = 1);
	};

	struct CTraffic
	{
		CBudget m_Messages{64, 16};
		CBudget m_Bytes{32768, 12800};
		CBudget m_Updates{4, 2};
		CBudget m_Clicks{5, 2};
		bool Accept(TClock::time_point Now, int Size);
	};

	enum class EKind
	{
		LABEL = 1,
		BUTTON,
		CHECKBOX,
		PROGRESS,
		SEPARATOR,
	};

	struct CPage
	{
		int m_Id;
		int m_Title;
		int m_NumItems;
	};

	struct CItem
	{
		int m_Id;
		EKind m_Kind;
		int m_Caption;
		int m_Value;
	};

	class CDocument
	{
		friend class CSession;
		char m_aText[MAX_TEXT + MAX_ITEMS + MAX_PAGES]{};
		int m_aOffsets[MAX_ITEMS + MAX_PAGES]{};
		int m_NumStrings = 0;
		int m_TextBytes = 0;
		CPage m_aPages[MAX_PAGES]{};
		CItem m_aItems[MAX_ITEMS]{};
		int m_NumPages = 0;
		int m_NumItems = 0;

		int Intern(std::string_view Text, int Limit);

	public:
		bool AddPage(int Id, std::string_view Title);
		bool AddItem(int Id, EKind Kind, std::string_view Caption = {}, int Value = 0);
		std::span<const CPage> Pages() const { return {m_aPages, static_cast<size_t>(m_NumPages)}; }
		std::span<const CItem> Items() const { return {m_aItems, static_cast<size_t>(m_NumItems)}; }
		const char *Text(int Index) const { return Index >= 0 && Index < m_NumStrings ? m_aText + m_aOffsets[Index] : ""; }

		// Returns the encoded size or zero on failure.
		int Encode(std::span<unsigned char> Buffer) const;
		// Leaves this document unchanged on failure.
		bool Decode(std::span<const unsigned char> Data);
	};

	enum class EMessage
	{
		BEGIN,
		CHUNK,
		COMMIT,
	};

	// One instance per connection. The caller supplies the negotiated nonce and monotonic time.
	class CSession
	{
		using TTime = std::chrono::steady_clock::time_point;
		CDocument m_Active;
		int m_Nonce = 0;
		int m_Revision = 0;
		int m_Pending = 0;
		int m_Expected = 0;
		int m_Received = 0;
		TTime m_Deadline{};
		unsigned char m_aStaging[MAX_DOCUMENT]{};

	public:
		void Reset(int Nonce = 0);
		void Expire(TTime Now);
		bool ApplyDelta(std::span<const unsigned char> Payload);
		bool Receive(EMessage Message, std::span<const unsigned char> Payload, TTime Now);
		int Revision() const { return m_Revision; }
		const CDocument &Active() const { return m_Active; }
	};
}

#endif
