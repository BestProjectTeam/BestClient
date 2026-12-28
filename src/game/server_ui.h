#ifndef GAME_SERVER_UI_H
#define GAME_SERVER_UI_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ServerUi
{
	constexpr uint32_t VERSION = 1;
	constexpr uint32_t CAPABILITIES = 1; // bounded document + value/disabled deltas
	constexpr size_t MAX_PAGES = 2;
	constexpr size_t MAX_ITEMS = 32;
	constexpr size_t MAX_STRINGS = MAX_PAGES + MAX_ITEMS;
	constexpr size_t MAX_TITLE = 64;
	constexpr size_t MAX_TEXT = 128;
	constexpr size_t MAX_POOL = 4096;
	constexpr size_t MAX_DOCUMENT = 8192;
	constexpr size_t MAX_PAYLOAD = 800;
	constexpr uint32_t MAX_REVISION = 0x7fffffffu;
	using TNonce = std::array<uint8_t, 16>;
	using TBytes = std::span<const uint8_t>;

	enum class EServerOp : uint8_t
	{
		OFFER = 1,
		BEGIN,
		PART,
		COMMIT,
		CLEAR
	};
	enum class EClientOp : uint8_t
	{
		ENABLE = 1,
		DISABLE,
		ACTION,
		RESYNC
	};
	enum class EKind : uint8_t
	{
		LABEL = 0,
		BUTTON,
		CHECKBOX,
		PROGRESS,
		SEPARATOR,
		SECTION
	};
	enum EFlags : uint8_t
	{
		DISABLED = 1,
		EMPHASIS = 2,
		INDENT = 4
	};
	constexpr uint8_t FLAG_MASK = DISABLED | EMPHASIS | INDENT;

	// String indexes are one-based; zero denotes no text. IDs are nonzero and stable
	// within a session, independent of the client-local array index/focus handle.
	struct SString
	{ uint16_t m_Offset, m_Length; };
	struct SPage
	{ uint16_t m_Id, m_Title; };
	struct SItem
	{
		uint16_t m_Id, m_Page, m_Text;
		EKind m_Kind;
		uint8_t m_Flags, m_Value;
	};
	struct SDocument
	{
		std::array<char, MAX_POOL> m_aPool{};
		std::array<SString, MAX_STRINGS> m_aStrings{};
		std::array<SPage, MAX_PAGES> m_aPages{};
		std::array<SItem, MAX_ITEMS> m_aItems{};
		uint16_t m_PoolSize = 0;
		uint8_t m_NumStrings = 0, m_NumPages = 0, m_NumItems = 0;
		const char *Text(uint16_t Ref) const;
		uint16_t AddText(std::string_view Text);
		const SItem *FindItem(uint16_t Page, uint16_t Item) const;
		bool Valid() const;
	};
	static_assert(sizeof(SDocument) < MAX_DOCUMENT);

	class CWriter
	{
		std::span<uint8_t> m_Buffer;
		size_t m_Pos = 0;
		bool m_Error = false;

	public:
		explicit CWriter(std::span<uint8_t> Buffer) : m_Buffer(Buffer) {}
		void Var(uint32_t Value);
		void Bytes(TBytes Data);
		void Nonce(const TNonce &Nonce) { Bytes(Nonce); }
		bool Error() const { return m_Error; }
		TBytes Data() const { return m_Buffer.first(m_Pos); }
	};
	class CReader
	{
		TBytes m_Buffer;
		size_t m_Pos = 0;
		bool m_Error = false;

	public:
		explicit CReader(TBytes Buffer) : m_Buffer(Buffer) {}
		uint32_t Var();
		TBytes Bytes(size_t Size);
		TNonce Nonce();
		bool Done() const { return !m_Error && m_Pos == m_Buffer.size(); }
		bool Error() const { return m_Error; }
	};

	bool ValidText(std::string_view Text, size_t Max);
	bool ValidNonce(const TNonce &Nonce);
	bool EncodeFull(const SDocument &Doc, CWriter &Writer);
	bool DecodeFull(TBytes Bytes, SDocument &Out);
	// Deltas can update only existing value/disabled fields. Layout/text changes
	// require a full replacement. Canonical delta has unique item IDs.
	bool EncodeDelta(const SDocument &Base, const SDocument &Next, CWriter &Writer);
	bool DecodeDelta(TBytes Bytes, const SDocument &Base, SDocument &Out);

	struct SAction
	{
		TNonce m_Nonce{};
		uint32_t m_Revision = 0, m_Sequence = 0;
		uint16_t m_Page = 0, m_Item = 0;
		uint8_t m_Value = 0;
	};
	bool EncodeAction(const SAction &Action, CWriter &Writer);
	bool DecodeAction(CReader &Reader, SAction &Action);
	bool AllowedAction(const SDocument &Doc, const SAction &Action);

	// Millisecond-clock token bucket with bounded integer arithmetic. Callers must
	// use a monotonic clock. No allocation, no deferred queue.
	struct SQuota
	{
		uint64_t m_Last = 0;
		uint32_t m_Credit = 0;
		bool m_Initialized = false;
		bool Take(uint64_t Now, uint32_t Rate, uint32_t Burst, uint32_t Cost = 1);
	};
	struct SStaging
	{
		std::array<uint8_t, MAX_DOCUMENT> m_aBytes{};
		uint64_t m_Deadline = 0;
		uint32_t m_Revision = 0, m_Base = 0;
		uint16_t m_Total = 0, m_Received = 0;
		void Clear()
		{
			m_Revision = 0;
			m_Total = m_Received = 0;
		}
	};
	struct SClientSession
	{
		SDocument m_Active{};
		SStaging m_Stage{};
		TNonce m_Offer{}, m_Nonce{};
		SQuota m_Packets{}, m_Bytes{}, m_Revisions{}, m_Actions{};
		uint32_t m_Revision = 0, m_LastAttemptedRevision = 0, m_Sequence = 0;
		uint64_t m_Epoch = 0;
		bool Offered() const { return ValidNonce(m_Offer); }
		bool Enabled() const { return ValidNonce(m_Nonce); }
		void Reset();
		void Disable();
		void Expire(uint64_t Now);
		bool MayReceive(uint64_t Now, size_t Bytes);
		bool Begin(uint64_t Now, uint32_t Revision, uint32_t Base, uint32_t Total);
		bool Part(uint32_t Revision, uint32_t Offset, TBytes Bytes);
		bool Commit(uint64_t Now, uint32_t Revision);
		bool Clear(uint64_t Now, uint32_t Revision);
		bool BuildAction(uint64_t Now, uint64_t Epoch, uint32_t Revision, uint16_t Page, uint16_t Item, uint8_t Value, SAction &Out);
	};
}
#endif
