#include "server_ui.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace ServerUi
{
	bool ValidText(std::string_view Text, size_t Max)
	{
		if(Text.empty() || Text.size() > Max)
			return false;
		for(size_t i = 0; i < Text.size();)
		{
			const uint8_t First = static_cast<uint8_t>(Text[i++]);
			uint32_t Cp = First;
			unsigned Extra = 0;
			if(First >= 0xc2 && First <= 0xdf)
			{
				Cp = First & 0x1f;
				Extra = 1;
			}
			else if(First >= 0xe0 && First <= 0xef)
			{
				Cp = First & 0xf;
				Extra = 2;
			}
			else if(First >= 0xf0 && First <= 0xf4)
			{
				Cp = First & 7;
				Extra = 3;
			}
			else if(First >= 0x80)
				return false;
			if(Extra > Text.size() - i)
				return false;
			for(unsigned j = 0; j < Extra; ++j)
			{
				const uint8_t C = static_cast<uint8_t>(Text[i++]);
				if((C & 0xc0) != 0x80)
					return false;
				Cp = (Cp << 6) | (C & 0x3f);
			}
			if((Extra == 1 && Cp < 0x80) || (Extra == 2 && Cp < 0x800) || (Extra == 3 && Cp < 0x10000) ||
				Cp > 0x10ffff || (Cp >= 0xd800 && Cp <= 0xdfff) || Cp < 0x20 || (Cp >= 0x7f && Cp <= 0x9f) ||
				(Cp >= 0x2028 && Cp <= 0x202e) || (Cp >= 0x2066 && Cp <= 0x2069) || Cp == 0xfeff)
				return false;
		}
		return true;
	}

	bool ValidNonce(const TNonce &Nonce)
	{
		return std::any_of(Nonce.begin(), Nonce.end(), [](uint8_t Byte) { return Byte != 0; });
	}

	const char *SDocument::Text(uint16_t Ref) const
	{
		return Ref > 0 && Ref <= m_NumStrings && Ref <= MAX_STRINGS ? m_aPool.data() + m_aStrings[Ref - 1].m_Offset : "";
	}
	uint16_t SDocument::AddText(std::string_view Text)
	{
		if(m_NumStrings > MAX_STRINGS || m_PoolSize > MAX_POOL || !ValidText(Text, MAX_TEXT))
			return 0;
		for(uint16_t i = 1; i <= m_NumStrings; ++i)
			if(Text == std::string_view(this->Text(i), m_aStrings[i - 1].m_Length))
				return i;
		if(m_NumStrings >= MAX_STRINGS || Text.size() + 1 > MAX_POOL - m_PoolSize)
			return 0;
		m_aStrings[m_NumStrings] = {m_PoolSize, static_cast<uint16_t>(Text.size())};
		std::memcpy(m_aPool.data() + m_PoolSize, Text.data(), Text.size());
		m_PoolSize += static_cast<uint16_t>(Text.size() + 1);
		m_aPool[m_PoolSize - 1] = '\0';
		return ++m_NumStrings;
	}
	const SItem *SDocument::FindItem(uint16_t Page, uint16_t Item) const
	{
		for(size_t i = 0; i < m_NumItems; ++i)
			if(m_aItems[i].m_Page == Page && m_aItems[i].m_Id == Item)
				return &m_aItems[i];
		return nullptr;
	}
	namespace
	{
		bool Interactive(EKind Kind) { return Kind == EKind::BUTTON || Kind == EKind::CHECKBOX; }
		bool Valued(EKind Kind) { return Kind == EKind::CHECKBOX || Kind == EKind::PROGRESS; }
		bool ValidValue(EKind Kind, uint32_t Value)
		{
			return Kind == EKind::CHECKBOX ? Value <= 1 : Kind == EKind::PROGRESS ? Value <= 100 :
												Value == 0;
		}
		bool ValidRevision(uint32_t Rev) { return Rev > 0 && Rev <= MAX_REVISION; }
		bool Fits16(uint32_t Value) { return Value > 0 && Value <= std::numeric_limits<uint16_t>::max(); }
	}
	bool SDocument::Valid() const
	{
		if(m_NumPages == 0 || m_NumPages > MAX_PAGES || m_NumItems > MAX_ITEMS || m_NumStrings > MAX_STRINGS || m_PoolSize > MAX_POOL)
			return false;
		size_t End = 0;
		for(size_t i = 0; i < m_NumStrings; ++i)
		{
			const auto &S = m_aStrings[i];
			if(S.m_Offset != End || S.m_Length == 0 || static_cast<size_t>(S.m_Length) + 1 > m_PoolSize - End || m_aPool[End + S.m_Length] != '\0' ||
				!ValidText(std::string_view(m_aPool.data() + End, S.m_Length), MAX_TEXT))
				return false;
			for(size_t j = 0; j < i; ++j)
			{
				const auto &Prev = m_aStrings[j];
				if(Prev.m_Length == S.m_Length && std::memcmp(m_aPool.data() + Prev.m_Offset, m_aPool.data() + S.m_Offset, S.m_Length) == 0)
					return false;
			}
			End += S.m_Length + 1;
		}
		if(End != m_PoolSize)
			return false;
		for(size_t i = 0; i < m_NumPages; ++i)
		{
			const auto &P = m_aPages[i];
			if(!P.m_Id || !P.m_Title || P.m_Title > m_NumStrings || m_aStrings[P.m_Title - 1].m_Length > MAX_TITLE)
				return false;
			for(size_t j = 0; j < i; ++j)
				if(m_aPages[j].m_Id == P.m_Id)
					return false;
		}
		std::array<bool, MAX_PAGES> aSection{};
		for(size_t i = 0; i < m_NumItems; ++i)
		{
			const auto &I = m_aItems[i];
			if(!I.m_Id || static_cast<uint8_t>(I.m_Kind) > static_cast<uint8_t>(EKind::SECTION) || I.m_Flags & ~FLAG_MASK || !ValidValue(I.m_Kind, I.m_Value))
				return false;
			if(I.m_Kind == EKind::SEPARATOR ? I.m_Text != 0 : I.m_Text == 0 || I.m_Text > m_NumStrings)
				return false;
			if((I.m_Flags & DISABLED) && !Interactive(I.m_Kind))
				return false;
			if((I.m_Flags & EMPHASIS) && I.m_Kind != EKind::LABEL && I.m_Kind != EKind::BUTTON)
				return false;
			size_t Page = 0;
			while(Page < m_NumPages && m_aPages[Page].m_Id != I.m_Page)
				++Page;
			if(Page == m_NumPages)
				return false;
			if(I.m_Flags & INDENT)
			{
				if(!aSection[Page] || I.m_Kind == EKind::SECTION)
					return false;
			}
			else
				aSection[Page] = I.m_Kind == EKind::SECTION;
			for(size_t j = 0; j < i; ++j)
				if(m_aItems[j].m_Id == I.m_Id)
					return false;
		}
		return true;
	}
	void CWriter::Bytes(TBytes Data)
	{
		if(m_Error || Data.size() > m_Buffer.size() - m_Pos)
		{
			m_Error = true;
			return;
		}
		std::copy(Data.begin(), Data.end(), m_Buffer.begin() + m_Pos);
		m_Pos += Data.size();
	}
	void CWriter::Var(uint32_t Value)
	{
		do
		{
			const uint8_t Byte = (Value & 0x7f) | (Value >= 128 ? 0x80 : 0);
			Bytes(TBytes(&Byte, 1));
			Value >>= 7;
		} while(Value);
	}
	TBytes CReader::Bytes(size_t Size)
	{
		if(m_Error || Size > m_Buffer.size() - m_Pos)
		{
			m_Error = true;
			return {};
		}
		const auto Result = m_Buffer.subspan(m_Pos, Size);
		m_Pos += Size;
		return Result;
	}
	uint32_t CReader::Var()
	{
		uint32_t Result = 0;
		for(unsigned i = 0; i < 5; ++i)
		{
			const auto Data = Bytes(1);
			if(Data.empty())
				return 0;
			const uint8_t Byte = Data[0];
			if(i == 4 && Byte > 15)
				break;
			Result |= static_cast<uint32_t>(Byte & 0x7f) << (7 * i);
			if(!(Byte & 0x80))
			{
				if(i && Byte == 0)
					break;
				return Result;
			}
		}
		m_Error = true;
		return 0;
	}
	TNonce CReader::Nonce()
	{
		TNonce Result{};
		const auto Data = Bytes(Result.size());
		if(!Data.empty())
			std::copy(Data.begin(), Data.end(), Result.begin());
		return Result;
	}

	bool EncodeFull(const SDocument &Doc, CWriter &W)
	{
		if(!Doc.Valid())
			return false;
		W.Var(Doc.m_NumStrings);
		for(size_t i = 0; i < Doc.m_NumStrings; ++i)
		{
			const auto &S = Doc.m_aStrings[i];
			W.Var(S.m_Length);
			W.Bytes(TBytes(reinterpret_cast<const uint8_t *>(Doc.m_aPool.data() + S.m_Offset), S.m_Length));
		}
		W.Var(Doc.m_NumPages);
		for(size_t i = 0; i < Doc.m_NumPages; ++i)
		{
			W.Var(Doc.m_aPages[i].m_Id);
			W.Var(Doc.m_aPages[i].m_Title);
		}
		W.Var(Doc.m_NumItems);
		for(size_t i = 0; i < Doc.m_NumItems; ++i)
		{
			const auto &I = Doc.m_aItems[i];
			W.Var(I.m_Id);
			W.Var(I.m_Page);
			W.Var(static_cast<uint32_t>(I.m_Kind) | (static_cast<uint32_t>(I.m_Flags) << 3) | (I.m_Value ? 64u : 0u));
			if(I.m_Kind != EKind::SEPARATOR)
				W.Var(I.m_Text);
			if(I.m_Value)
				W.Var(I.m_Value);
		}
		return !W.Error();
	}

	bool DecodeFull(TBytes Bytes, SDocument &Out)
	{
		if(Bytes.empty() || Bytes.size() > MAX_DOCUMENT)
			return false;
		SDocument Doc{};
		CReader R(Bytes);
		const uint32_t NumStrings = R.Var();
		if(NumStrings > MAX_STRINGS)
			return false;
		for(uint32_t i = 0; i < NumStrings; ++i)
		{
			const uint32_t Length = R.Var();
			if(Length == 0 || Length > MAX_TEXT)
				return false;
			const auto Data = R.Bytes(Length);
			if(Data.size() != Length)
				return false;
			if(Doc.AddText(std::string_view(reinterpret_cast<const char *>(Data.data()), Data.size())) != i + 1)
				return false;
		}
		const uint32_t NumPages = R.Var();
		if(NumPages == 0 || NumPages > MAX_PAGES)
			return false;
		for(uint32_t i = 0; i < NumPages; ++i)
		{
			const uint32_t Id = R.Var(), Title = R.Var();
			if(!Fits16(Id) || !Fits16(Title))
				return false;
			Doc.m_aPages[Doc.m_NumPages++] = {static_cast<uint16_t>(Id), static_cast<uint16_t>(Title)};
		}
		const uint32_t NumItems = R.Var();
		if(NumItems > MAX_ITEMS)
			return false;
		for(uint32_t i = 0; i < NumItems; ++i)
		{
			const uint32_t Id = R.Var(), Page = R.Var(), Tag = R.Var();
			if(!Fits16(Id) || !Fits16(Page) || Tag > 127 || (Tag & 7) > static_cast<uint32_t>(EKind::SECTION))
				return false;
			const auto Kind = static_cast<EKind>(Tag & 7);
			const uint32_t Text = Kind == EKind::SEPARATOR ? 0 : R.Var();
			const uint32_t Value = Tag & 64 ? R.Var() : 0;
			if(Text > MAX_STRINGS || !ValidValue(Kind, Value) || ((Tag & 64) && (!Valued(Kind) || Value == 0)))
				return false;
			Doc.m_aItems[Doc.m_NumItems++] = {static_cast<uint16_t>(Id), static_cast<uint16_t>(Page), static_cast<uint16_t>(Text), Kind, static_cast<uint8_t>((Tag >> 3) & FLAG_MASK), static_cast<uint8_t>(Value)};
		}
		if(!R.Done() || !Doc.Valid())
			return false;
		Out = Doc;
		return true;
	}

	bool EncodeDelta(const SDocument &Base, const SDocument &Next, CWriter &W)
	{
		if(!Base.Valid() || !Next.Valid() || Base.m_NumItems != Next.m_NumItems || Base.m_NumPages != Next.m_NumPages || Base.m_NumStrings != Next.m_NumStrings || Base.m_PoolSize != Next.m_PoolSize ||
			!std::equal(Base.m_aPool.begin(), Base.m_aPool.begin() + Base.m_PoolSize, Next.m_aPool.begin()))
			return false;
		for(size_t i = 0; i < Base.m_NumPages; ++i)
			if(Base.m_aPages[i].m_Id != Next.m_aPages[i].m_Id || Base.m_aPages[i].m_Title != Next.m_aPages[i].m_Title)
				return false;
		uint32_t Count = 0;
		std::array<uint8_t, MAX_ITEMS> aMasks{};
		for(size_t i = 0; i < Base.m_NumItems; ++i)
		{
			const auto &A = Base.m_aItems[i], &B = Next.m_aItems[i];
			if(A.m_Id != B.m_Id || A.m_Page != B.m_Page || A.m_Text != B.m_Text || A.m_Kind != B.m_Kind || ((A.m_Flags ^ B.m_Flags) & ~DISABLED))
				return false;
			aMasks[i] = (A.m_Value != B.m_Value ? 1 : 0) | ((A.m_Flags ^ B.m_Flags) & DISABLED ? 2 : 0);
			if(aMasks[i])
				++Count;
		}
		W.Var(Count);
		for(size_t i = 0; i < Base.m_NumItems; ++i)
		{
			const auto &I = Next.m_aItems[i];
			if(!aMasks[i])
				continue;
			W.Var(I.m_Id);
			W.Var(aMasks[i]);
			if(aMasks[i] & 1)
				W.Var(I.m_Value);
			if(aMasks[i] & 2)
				W.Var((I.m_Flags & DISABLED) != 0);
		}
		return !W.Error();
	}
	bool DecodeDelta(TBytes Bytes, const SDocument &Base, SDocument &Out)
	{
		if(Bytes.empty() || Bytes.size() > MAX_DOCUMENT || !Base.Valid())
			return false;
		SDocument Doc = Base;
		CReader R(Bytes);
		const uint32_t Count = R.Var();
		if(Count > MAX_ITEMS)
			return false;
		std::array<bool, MAX_ITEMS> aSeen{};
		for(uint32_t i = 0; i < Count; ++i)
		{
			const uint32_t Id = R.Var(), Mask = R.Var();
			if(!Fits16(Id) || Mask == 0 || Mask > 3)
				return false;
			size_t At = 0;
			while(At < Doc.m_NumItems && Doc.m_aItems[At].m_Id != Id)
				++At;
			if(At == Doc.m_NumItems || aSeen[At])
				return false;
			aSeen[At] = true;
			auto &I = Doc.m_aItems[At];
			if(Mask & 1)
			{
				const uint32_t Value = R.Var();
				if(!Valued(I.m_Kind) || !ValidValue(I.m_Kind, Value))
					return false;
				I.m_Value = static_cast<uint8_t>(Value);
			}
			if(Mask & 2)
			{
				const uint32_t Disabled = R.Var();
				if(!Interactive(I.m_Kind) || Disabled > 1)
					return false;
				I.m_Flags = (I.m_Flags & ~DISABLED) | (Disabled ? DISABLED : 0);
			}
		}
		if(!R.Done() || !Doc.Valid())
			return false;
		Out = Doc;
		return true;
	}

	bool EncodeAction(const SAction &A, CWriter &W)
	{
		if(!ValidNonce(A.m_Nonce) || !ValidRevision(A.m_Revision) || !A.m_Sequence || !A.m_Page || !A.m_Item || A.m_Value > 1)
			return false;
		W.Nonce(A.m_Nonce);
		W.Var(A.m_Revision);
		W.Var(A.m_Page);
		W.Var(A.m_Item);
		W.Var(A.m_Sequence);
		W.Var(A.m_Value);
		return !W.Error();
	}
	bool DecodeAction(CReader &R, SAction &A)
	{
		SAction Result{};
		Result.m_Nonce = R.Nonce();
		Result.m_Revision = R.Var();
		const auto Page = R.Var(), Item = R.Var();
		Result.m_Sequence = R.Var();
		const auto Value = R.Var();
		if(!R.Done() || !ValidNonce(Result.m_Nonce) || !ValidRevision(Result.m_Revision) || !Fits16(Page) || !Fits16(Item) || !Result.m_Sequence || Value > 1)
			return false;
		Result.m_Page = static_cast<uint16_t>(Page);
		Result.m_Item = static_cast<uint16_t>(Item);
		Result.m_Value = static_cast<uint8_t>(Value);
		A = Result;
		return true;
	}
	bool AllowedAction(const SDocument &Doc, const SAction &A)
	{
		const auto *pItem = Doc.FindItem(A.m_Page, A.m_Item);
		return pItem && Interactive(pItem->m_Kind) && !(pItem->m_Flags & DISABLED) && (pItem->m_Kind == EKind::BUTTON ? A.m_Value == 0 : A.m_Value <= 1 && A.m_Value != pItem->m_Value);
	}

	bool SQuota::Take(uint64_t Now, uint32_t Rate, uint32_t Burst, uint32_t Cost)
	{
		const uint64_t Limit = static_cast<uint64_t>(Burst) * 1000;
		if(Limit > std::numeric_limits<uint32_t>::max() || !Rate || Cost > Burst)
			return false;
		if(!m_Initialized)
		{
			m_Initialized = true;
			m_Credit = static_cast<uint32_t>(Limit);
			m_Last = Now;
		}
		if(Now > m_Last)
		{
			const uint64_t Delta = std::min(Now - m_Last, Limit / Rate + 1);
			m_Credit = static_cast<uint32_t>(std::min(Limit, m_Credit + Delta * Rate));
			m_Last = Now;
		}
		const uint64_t Need = static_cast<uint64_t>(Cost) * 1000;
		if(Need > m_Credit)
			return false;
		m_Credit -= static_cast<uint32_t>(Need);
		return true;
	}
	void SClientSession::Reset()
	{
		const uint64_t Epoch = m_Epoch + 1;
		*this = {};
		m_Epoch = Epoch;
	}
	void SClientSession::Disable()
	{
		m_Nonce = {};
		m_Active = {};
		m_Stage.Clear();
		m_Revision = m_LastAttemptedRevision = m_Sequence = 0;
		++m_Epoch;
	}
	void SClientSession::Expire(uint64_t Now)
	{
		if(m_Stage.m_Revision && Now >= m_Stage.m_Deadline)
			m_Stage.Clear();
	}
	bool SClientSession::MayReceive(uint64_t Now, size_t Size)
	{
		return Size > 0 && Size <= MAX_PAYLOAD - 17 && m_Packets.Take(Now, 64, 16) && m_Bytes.Take(Now, 64 * MAX_PAYLOAD, 16 * MAX_PAYLOAD, static_cast<uint32_t>(Size + 17));
	}
	bool SClientSession::Begin(uint64_t Now, uint32_t Revision, uint32_t Base, uint32_t Total)
	{
		Expire(Now);
		if(!Enabled() || m_Stage.m_Revision || !ValidRevision(Revision) || Revision <= m_Revision || Revision <= m_LastAttemptedRevision || (Base != 0 && Base != m_Revision) || Total == 0 || Total > MAX_DOCUMENT || !m_Revisions.Take(Now, 4, 2))
			return false;
		m_LastAttemptedRevision = Revision;
		m_Stage.m_Revision = Revision;
		m_Stage.m_Base = Base;
		m_Stage.m_Total = static_cast<uint16_t>(Total);
		m_Stage.m_Received = 0;
		m_Stage.m_Deadline = Now + 2000;
		return true;
	}
	bool SClientSession::Part(uint32_t Revision, uint32_t Offset, TBytes Bytes)
	{
		if(!m_Stage.m_Revision || Revision != m_Stage.m_Revision)
			return false;
		if(Offset != m_Stage.m_Received || Bytes.empty() || Bytes.size() > MAX_PAYLOAD - 50 || Bytes.size() > static_cast<size_t>(m_Stage.m_Total - m_Stage.m_Received))
		{
			m_Stage.Clear();
			return false;
		}
		std::copy(Bytes.begin(), Bytes.end(), m_Stage.m_aBytes.begin() + Offset);
		m_Stage.m_Received += static_cast<uint16_t>(Bytes.size());
		return true;
	}
	bool SClientSession::Commit(uint64_t Now, uint32_t Revision)
	{
		Expire(Now);
		if(!m_Stage.m_Revision || Revision != m_Stage.m_Revision)
			return false;
		if(m_Stage.m_Received != m_Stage.m_Total)
		{
			m_Stage.Clear();
			return false;
		}
		const TBytes Bytes(m_Stage.m_aBytes.data(), m_Stage.m_Total);
		SDocument Next{};
		const bool Valid = m_Stage.m_Base == 0 ? DecodeFull(Bytes, Next) : m_Stage.m_Base == m_Revision && DecodeDelta(Bytes, m_Active, Next);
		m_Stage.Clear();
		if(!Valid)
			return false;
		m_Active = Next;
		m_Revision = Revision;
		++m_Epoch;
		return true;
	}
	bool SClientSession::Clear(uint64_t Now, uint32_t Revision)
	{
		Expire(Now);
		if(!Enabled() || !ValidRevision(Revision) || Revision < m_Revision || (Revision == m_Revision && Revision != MAX_REVISION))
			return false;
		m_Stage.Clear();
		m_Active = {};
		m_Revision = Revision;
		++m_Epoch;
		return true;
	}
	bool SClientSession::BuildAction(uint64_t Now, uint64_t Epoch, uint32_t Revision, uint16_t Page, uint16_t Item, uint8_t Value, SAction &Out)
	{
		if(!Enabled() || !ValidRevision(Revision) || m_Epoch != Epoch || m_Revision != Revision || m_Sequence == std::numeric_limits<uint32_t>::max())
			return false;
		const SAction A{m_Nonce, Revision, m_Sequence + 1, Page, Item, Value};
		if(!AllowedAction(m_Active, A) || !m_Actions.Take(Now, 5, 2))
			return false;
		Out = A;
		m_Sequence = A.m_Sequence;
		return true;
	}

}
