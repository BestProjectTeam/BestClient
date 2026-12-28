#include <game/server_ui.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *pData, size_t Size)
{
	using namespace ServerUi;
	CDocument Document;
	if(Document.Decode({pData, Size}))
	{
		unsigned char aEncoded[MAX_DOCUMENT];
		if(static_cast<size_t>(Document.Encode(aEncoded)) != Size || std::memcmp(aEncoded, pData, Size))
			std::abort();
	}

	CSession Session;
	CModules Modules;
	CWorld World;
	Modules.Decode({pData, Size}, 1, 1, ALL_CAPS);
	World.Decode({pData, Size}, 1, 1, ALL_CAPS);
	Session.Reset(1);
	std::chrono::steady_clock::time_point Now{};
	while(Size >= 2)
	{
		const auto Message = static_cast<EMessage>(pData[0] % 3);
		const size_t Length = pData[1];
		if(Length > Size - 2)
			break;
		if(pData[0] == 3)
			Session.ApplyDelta({pData + 2, Length});
		else
			Session.Receive(Message, {pData + 2, Length}, Now);
		Now += std::chrono::milliseconds(pData[0]);
		Size -= Length + 2;
		pData += Length + 2;
	}
	return 0;
}
