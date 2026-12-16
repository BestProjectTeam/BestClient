#ifndef ENGINE_SHARED_BESTCLIENT_INDICATOR_PROTOCOL_H
#define ENGINE_SHARED_BESTCLIENT_INDICATOR_PROTOCOL_H

#include <base/hash.h>
#include <base/net.h>
#include <base/str.h>

#include <engine/shared/uuid_manager.h>

#include <cstdint>
#include <string>
#include <vector>

namespace BestClientIndicator
{
	constexpr uint32_t PROTOCOL_MAGIC = 0x42434931u;
	constexpr uint8_t PROTOCOL_VERSION = 1;
	constexpr int DEFAULT_PORT = 8778;
	constexpr int MAX_RECEIVE_PACKETS_PER_TICK = 32;
	constexpr int CLIENT_PACKET_PROOF_SIZE = SHA256_DIGEST_LENGTH;
	constexpr int CLIENT_PACKET_HMAC_SIZE = SHA256_DIGEST_LENGTH;
	constexpr int SERVER_SIGNATURE_SIZE = 64;

	enum EPacketType : uint8_t
	{
		PACKET_JOIN = 1,
		PACKET_HEARTBEAT = 2,
		PACKET_LEAVE = 3,
		PACKET_PEER_STATE = 4,
		PACKET_PEER_REMOVE = 5,
		PACKET_PEER_LIST = 6,
		PACKET_DEV_AUTH = 7,
		PACKET_PEER_DEV_STATE = 8,
		PACKET_PEER_DEV_LIST = 9,
		PACKET_DEV_AUTH_RESULT = 10,
		PACKET_VERSION_ANNOUNCE = 11,
		PACKET_PEER_VERSION_STATE = 12,
		PACKET_PEER_EDITION_STATE = 13,
		PACKET_SECURE_JOIN = 14,
		PACKET_SECURE_HEARTBEAT = 15,
		PACKET_SECURE_LEAVE = 16,
	};

	struct CClientPresencePacket
	{
		EPacketType m_Type = PACKET_JOIN;
		CUuid m_ClientInstanceId = UUID_ZEROED;
		CUuid m_Nonce = UUID_ZEROED;
		uint64_t m_Timestamp = 0;
		std::string m_ServerAddress;
		std::string m_PlayerName;
		int m_ClientId = -1;
	};

	struct CPeerState
	{
		std::string m_ServerAddress;
		std::string m_PlayerName;
		int m_ClientId = -1;
		bool m_Developer = false;
		bool m_Light = false;
	};

	struct CPeerList
	{
		std::string m_ServerAddress;
		std::vector<int> m_vClientIds;
	};

	struct CDevAuthResult
	{
		std::string m_ServerAddress;
		int m_ClientId = -1;
		bool m_Success = false;
	};

	struct CPeerVersionState
	{
		std::string m_ServerAddress;
		std::string m_PlayerName;
		int m_ClientId = -1;
		std::string m_ClientVersion;
		bool m_Fake = false;
		std::string m_Checksum;
	};

	struct CClientVersionPacket
	{
		CUuid m_ClientInstanceId = UUID_ZEROED;
		CUuid m_Nonce = UUID_ZEROED;
		uint64_t m_Timestamp = 0;
		std::string m_ServerAddress;
		std::string m_PlayerName;
		int m_ClientId = -1;
		std::string m_ClientVersion;
		std::string m_Checksum;
	};

	void WriteU8(std::vector<uint8_t> &vOut, uint8_t Value);
	void WriteU16(std::vector<uint8_t> &vOut, uint16_t Value);
	void WriteS16(std::vector<uint8_t> &vOut, int16_t Value);
	void WriteU64(std::vector<uint8_t> &vOut, uint64_t Value);
	void WriteString(std::vector<uint8_t> &vOut, const char *pValue);
	void WriteRaw(std::vector<uint8_t> &vOut, const void *pData, int DataSize);
	void WriteUuid(std::vector<uint8_t> &vOut, CUuid Uuid);
	void WriteHeader(std::vector<uint8_t> &vOut, EPacketType Type);

	bool ReadU8(const uint8_t *pData, int DataSize, int &Offset, uint8_t &Out);
	bool ReadU16(const uint8_t *pData, int DataSize, int &Offset, uint16_t &Out);
	bool ReadS16(const uint8_t *pData, int DataSize, int &Offset, int16_t &Out);
	bool ReadU64(const uint8_t *pData, int DataSize, int &Offset, uint64_t &Out);
	bool ReadString(const uint8_t *pData, int DataSize, int &Offset, std::string &Out);
	bool ReadUuid(const uint8_t *pData, int DataSize, int &Offset, CUuid &Out);
	bool ReadHeader(const uint8_t *pData, int DataSize, EPacketType &Type, int &Offset);

	SHA256_DIGEST ComputeProof(const char *pSharedToken, const uint8_t *pPacketData, int PacketDataSize);
	void AppendProof(std::vector<uint8_t> &vPacket, const char *pSharedToken);
	bool ValidateProof(const char *pSharedToken, const uint8_t *pPacketData, int PacketDataSize);
	SHA256_DIGEST ComputeHmacSha256(const char *pSecret, const uint8_t *pPacketData, int PacketDataSize);
	void AppendHmacSha256(std::vector<uint8_t> &vPacket, const char *pSecret);
	bool ValidateHmacSha256(const char *pSecret, const uint8_t *pPacketData, int PacketDataSize);

	bool ParseAddress(const char *pAddress, int DefaultPort, NETADDR &Out);

	bool ReadClientPresencePacket(const uint8_t *pData, int DataSize, CClientPresencePacket &Out);
	bool ReadDevAuthPacket(const uint8_t *pData, int DataSize, CClientPresencePacket &Out);
	bool ReadClientVersionPacket(const uint8_t *pData, int DataSize, CClientVersionPacket &Out);

	bool ReadPeerStatePacket(const uint8_t *pData, int DataSize, CPeerState &Out);
	bool ReadPeerRemovePacket(const uint8_t *pData, int DataSize, CPeerState &Out);
	bool ReadPeerListPacket(const uint8_t *pData, int DataSize, CPeerList &Out);
	bool ReadPeerDevStatePacket(const uint8_t *pData, int DataSize, CPeerState &Out);
	bool ReadPeerDevListPacket(const uint8_t *pData, int DataSize, CPeerList &Out);
	bool ReadPeerVersionStatePacket(const uint8_t *pData, int DataSize, CPeerVersionState &Out);
	bool ReadPeerEditionStatePacket(const uint8_t *pData, int DataSize, CPeerState &Out);
	bool ReadDevAuthResultPacket(const uint8_t *pData, int DataSize, CDevAuthResult &Out);

	void WritePeerStatePacket(std::vector<uint8_t> &vOut, EPacketType Type, const char *pServerAddress, const char *pPlayerName, int ClientId);
	void WritePeerListPacket(std::vector<uint8_t> &vOut, const char *pServerAddress, const std::vector<int> &vClientIds);
	void WritePeerDevStatePacket(std::vector<uint8_t> &vOut, const char *pServerAddress, const char *pPlayerName, int ClientId, bool Developer);
	void WritePeerDevListPacket(std::vector<uint8_t> &vOut, const char *pServerAddress, const std::vector<int> &vClientIds);
	void WritePeerVersionStatePacket(std::vector<uint8_t> &vOut, const char *pServerAddress, const char *pPlayerName, int ClientId, const char *pClientVersion, bool Fake, const char *pChecksum);
	void WriteDevAuthResultPacket(std::vector<uint8_t> &vOut, const char *pServerAddress, int ClientId, bool Success);
}

#endif
