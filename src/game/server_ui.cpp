#include "server_ui.h"

#include <base/str.h>

#include <engine/shared/compression.h>
#include <engine/shared/packer.h>

#include <algorithm>
#include <cstring>

namespace ServerUi
{
	namespace
	{
		class CReader
		{
		public:
			std::span<const unsigned char> m_Data;

			// DDNet's general unpacker also accepts redundant bytes and ignores high bits.
			bool Read(int &Value)
			{
				const auto *pEnd = CVariableInt::Unpack(m_Data.data(), &Value, m_Data.size());
				if(!pEnd || Value < 0)
					return false;
				unsigned char aCanonical[CVariableInt::MAX_BYTES_PACKED];
				auto *pCanonicalEnd = CVariableInt::Pack(aCanonical, Value, sizeof(aCanonical));
				if(!std::equal(aCanonical, pCanonicalEnd, m_Data.data(), pEnd))
					return false;
				m_Data = m_Data.subspan(pEnd - m_Data.data());
				return true;
			}
		};

		bool ValidText(const char *pText)
		{
			while(*pText)
			{
				const int Code = str_utf8_decode(&pText);
				if(Code < 32 || (Code >= 127 && Code <= 159) || (Code >= 0x2028 && Code <= 0x202e) || (Code >= 0x2066 && Code <= 0x2069))
					return false;
			}
			return true;
		}
	}

	bool ReadFields(std::span<const unsigned char> Data, std::span<int> Fields)
	{
		if(Data.size() > MAX_PAYLOAD)
			return false;
		CReader Reader{Data};
		for(int &Field : Fields)
			if(!Reader.Read(Field))
				return false;
		return Reader.m_Data.empty();
	}

	bool CBudget::Take(TClock::time_point Now, int Cost)
	{
		if(Now > m_Last)
		{
			m_Tokens = std::min(m_Burst, m_Tokens + std::chrono::duration<double>(Now - m_Last).count() * m_Rate);
			m_Last = Now;
		}
		if(Cost <= 0 || m_Tokens < Cost)
			return false;
		m_Tokens -= Cost;
		return true;
	}

	bool CTraffic::Accept(TClock::time_point Now, int Size)
	{
		return Size > 0 && Size <= MAX_PAYLOAD && m_Messages.Take(Now) && m_Bytes.Take(Now, Size);
	}

	int CDocument::Intern(std::string_view Text, int Limit)
	{
		if(Text.empty() || Text.size() > static_cast<size_t>(Limit) || Text.find('\0') != Text.npos)
			return -1;
		for(int i = 0; i < m_NumStrings; ++i)
			if(Text == this->Text(i))
				return i;
		if(Text.size() > static_cast<size_t>(MAX_TEXT - m_TextBytes))
			return -1;
		const int Offset = m_TextBytes + m_NumStrings;
		std::memcpy(m_aText + Offset, Text.data(), Text.size());
		m_aText[Offset + Text.size()] = 0;
		if(!ValidText(m_aText + Offset))
			return -1;
		m_TextBytes += Text.size();
		m_aOffsets[m_NumStrings] = Offset;
		return m_NumStrings++;
	}

	bool CDocument::AddPage(int Id, std::string_view Title)
	{
		if(Id <= 0 || m_NumPages == MAX_PAGES)
			return false;
		for(const auto &Page : Pages())
			if(Page.m_Id == Id)
				return false;
		const int Index = Intern(Title, MAX_TITLE);
		if(Index < 0)
			return false;
		m_aPages[m_NumPages++] = {Id, Index, 0};
		return true;
	}

	bool CDocument::AddItem(int Id, EKind Kind, std::string_view Caption, int Value)
	{
		if(Id <= 0 || !m_NumPages || m_NumItems == MAX_ITEMS)
			return false;
		for(const auto &Item : Items())
			if(Item.m_Id == Id)
				return false;
		if(Kind < EKind::LABEL || Kind > EKind::SEPARATOR)
			return false;
		int MaxValue = 0;
		if(Kind == EKind::PROGRESS)
			MaxValue = 100;
		else if(Kind == EKind::CHECKBOX)
			MaxValue = 1;
		if(Value < 0 || Value > MaxValue || (Kind == EKind::SEPARATOR) != Caption.empty())
			return false;
		const int Index = Kind == EKind::SEPARATOR ? -1 : Intern(Caption, MAX_CAPTION);
		if(Index < 0 && Kind != EKind::SEPARATOR)
			return false;
		m_aItems[m_NumItems++] = {Id, Kind, Index, Value};
		++m_aPages[m_NumPages - 1].m_NumItems;
		return true;
	}

	int CDocument::Encode(std::span<unsigned char> Buffer) const
	{
		if(!m_NumPages || Buffer.empty())
			return 0;
		struct CWriter : CAbstractPacker
		{
			CWriter(unsigned char *pData, size_t Size) : CAbstractPacker(pData, Size) { Reset(); }
		} Writer(Buffer.data(), std::min<size_t>(Buffer.size(), MAX_DOCUMENT));
		Writer.AddInt(VERSION);
		Writer.AddInt(m_NumStrings);
		for(int i = 0; i < m_NumStrings; ++i)
		{
			const int Size = std::strlen(Text(i));
			Writer.AddInt(Size);
			if(Writer.Error() || Buffer.size() - Writer.Size() < static_cast<size_t>(Size))
				return 0;
			Writer.AddRaw(Text(i), Size);
		}
		Writer.AddInt(m_NumPages);
		int Next = 0;
		for(const auto &Page : Pages())
		{
			Writer.AddInt(Page.m_Id);
			Writer.AddInt(Page.m_Title);
			Writer.AddInt(Page.m_NumItems);
			for(int i = 0; i < Page.m_NumItems; ++i)
			{
				const auto &Item = m_aItems[Next++];
				Writer.AddInt(Item.m_Id);
				Writer.AddInt(static_cast<int>(Item.m_Kind));
				if(Item.m_Kind != EKind::SEPARATOR)
					Writer.AddInt(Item.m_Caption);
				if(Item.m_Kind == EKind::CHECKBOX || Item.m_Kind == EKind::PROGRESS)
					Writer.AddInt(Item.m_Value);
			}
		}
		return Writer.Error() ? 0 : Writer.Size();
	}

	bool CDocument::Decode(std::span<const unsigned char> Data)
	{
		if(Data.size() > MAX_DOCUMENT)
			return false;
		CReader Reader{Data};
		int Version, NumStrings;
		if(!Reader.Read(Version) || Version != VERSION || !Reader.Read(NumStrings) || NumStrings > MAX_PAGES + MAX_ITEMS)
			return false;
		std::string_view aStrings[MAX_PAGES + MAX_ITEMS];
		int Bytes = 0;
		for(int i = 0; i < NumStrings; ++i)
		{
			int Size;
			if(!Reader.Read(Size) || !Size || Size > MAX_CAPTION || Size > MAX_TEXT - Bytes || static_cast<size_t>(Size) > Reader.m_Data.size())
				return false;
			aStrings[i] = {reinterpret_cast<const char *>(Reader.m_Data.data()), static_cast<size_t>(Size)};
			Reader.m_Data = Reader.m_Data.subspan(Size);
			Bytes += Size;
		}
		// Rebuild through the same checks as the producer. Matching the assigned
		// indices enforces unique strings ordered by first use.
		CDocument Next;
		int NumPages;
		if(!Reader.Read(NumPages) || !NumPages || NumPages > MAX_PAGES)
			return false;
		for(int p = 0; p < NumPages; ++p)
		{
			int PageId, Title, Count;
			if(!Reader.Read(PageId) || !Reader.Read(Title) || Title >= NumStrings || !Reader.Read(Count) || Count > MAX_ITEMS - Next.m_NumItems)
				return false;
			if(!Next.AddPage(PageId, aStrings[Title]) || Next.m_aPages[p].m_Title != Title)
				return false;
			for(int i = 0; i < Count; ++i)
			{
				int Id, Tag;
				if(!Reader.Read(Id) || !Reader.Read(Tag))
					return false;
				const auto Kind = static_cast<EKind>(Tag);
				int Caption = -1;
				int Value = 0;
				if(Kind != EKind::SEPARATOR && (!Reader.Read(Caption) || Caption >= NumStrings))
					return false;
				if((Kind == EKind::CHECKBOX || Kind == EKind::PROGRESS) && !Reader.Read(Value))
					return false;
				const auto Text = Caption < 0 ? std::string_view{} : aStrings[Caption];
				if(!Next.AddItem(Id, Kind, Text, Value) || Next.m_aItems[Next.m_NumItems - 1].m_Caption != Caption)
					return false;
			}
		}
		if(!Reader.m_Data.empty() || Next.m_NumStrings != NumStrings)
			return false;
		*this = Next;
		return true;
	}

	void CSession::Reset(int Nonce)
	{
		*this = {};
		m_Nonce = Nonce;
	}

	void CSession::Expire(TTime Now)
	{
		if(Now >= m_Deadline)
			m_Pending = 0;
	}

	bool CSession::Receive(EMessage Message, std::span<const unsigned char> Payload, TTime Now)
	{
		Expire(Now);
		CReader Reader{Payload};
		int Nonce, Revision;
		if(m_Nonce <= 0 || Payload.size() > MAX_PAYLOAD || !Reader.Read(Nonce) || Nonce != m_Nonce || !Reader.Read(Revision) || Revision <= m_Revision)
			return false;
		if(Message == EMessage::BEGIN)
		{
			int Size;
			if(m_Pending || !Reader.Read(Size) || !Size || Size > MAX_DOCUMENT || !Reader.m_Data.empty())
				return false;
			m_Pending = Revision;
			m_Expected = Size;
			m_Received = 0;
			m_Deadline = Now + std::chrono::seconds(2);
			return true;
		}
		if(Revision != m_Pending)
			return false;
		if(Message == EMessage::CHUNK)
		{
			int Offset;
			if(Reader.Read(Offset) && Offset == m_Received && !Reader.m_Data.empty() && Reader.m_Data.size() <= static_cast<size_t>(m_Expected - m_Received))
			{
				std::memcpy(m_aStaging + m_Received, Reader.m_Data.data(), Reader.m_Data.size());
				m_Received += Reader.m_Data.size();
				return true;
			}
		}
		m_Pending = 0;
		if(Message != EMessage::COMMIT || !Reader.m_Data.empty() || m_Received != m_Expected || !m_Active.Decode({m_aStaging, static_cast<size_t>(m_Received)}))
			return false;
		m_Revision = Revision;
		return true;
	}
}

namespace ServerUi
{
	bool CModules::Decode(std::span<const unsigned char> Data, int Nonce, int Revision, int Caps)
	{
		int aFields[8];
		if(!ReadFields(Data, aFields))
			return false;
		const auto &[Version, N, R, Mask, Score, Claimed, Event, Value] = aFields;
		if(Version != MODULE_VERSION || !Nonce || N != Nonce || R != Revision || R <= m_Revision || Mask != Caps || (Mask & ~ALL_CAPS) || !(Mask & CAP_MENU) || Score > 100 || Claimed > 1 || (Claimed && !(Mask & CAP_INTERACT)) || Event > static_cast<int>(EEvent::CAMERA))
			return false;
		const auto Kind = static_cast<EEvent>(Event);
		if((Kind == EEvent::CAMERA && !(Caps & CAP_CAMERA)) || (Kind == EEvent::CLAIM && !Claimed) || (Kind == EEvent::PROFILE && !(Caps & CAP_CONTEXT)) || (Kind == EEvent::PROFILE ? Value > 100 : Value != 0))
			return false;
		*this = {R, Score, Claimed != 0, Kind, Value};
		return true;
	}

	bool CWorld::Decode(std::span<const unsigned char> Data, int Nonce, int Revision, int Caps)
	{
		int aFields[8];
		if(!ReadFields(Data, aFields))
			return false;
		const auto &[Version, N, R, Generation, X, Y, Target, TargetGeneration] = aFields;
		if(Version != MODULE_VERSION || !Nonce || N != Nonce || !R || R != Revision || !(Caps & (CAP_WORLD | CAP_CONTEXT | CAP_INTERACT)) ||
			X > 1048576 || Y > 1048576 || Target > 128 || (!Target != !TargetGeneration) || (Target && !(Caps & CAP_CONTEXT)) ||
			(Generation && !(Caps & (CAP_WORLD | CAP_INTERACT))) || (!Generation && (X || Y)))
			return false;
		*this = {Generation, X, Y, Target - 1, TargetGeneration};
		return true;
	}

	bool CSession::ApplyDelta(std::span<const unsigned char> Payload)
	{
		// One atomic pair of progress updates for the two demo pages.
		int aFields[7];
		if(!ReadFields(Payload, aFields))
			return false;
		const auto &[Nonce, Base, Revision, Id1, Value1, Id2, Value2] = aFields;
		if(!m_Nonce || Nonce != m_Nonce || !Base || Base != m_Revision || Revision <= Base || m_Pending || Id1 == Id2 || Value1 > 100 || Value2 > 100)
			return false;
		CItem *pFirst = nullptr, *pSecond = nullptr;
		for(int i = 0; i < m_Active.m_NumItems; ++i)
		{
			auto &Item = m_Active.m_aItems[i];
			if(Item.m_Kind != EKind::PROGRESS)
				continue;
			if(Item.m_Id == Id1)
				pFirst = &Item;
			if(Item.m_Id == Id2)
				pSecond = &Item;
		}
		if(!pFirst || !pSecond)
			return false;
		pFirst->m_Value = Value1;
		pSecond->m_Value = Value2;
		m_Revision = Revision;
		return true;
	}
}
