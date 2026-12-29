#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_PIPE_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_PIPE_H

#include <base/types.h>

struct STrainingConnection
{
	unsigned short m_Port;
	char m_aPassword[25];
	char m_aRconPassword[25];
};

class CTrainingPipe
{
	intptr_t m_Handle = -1;

public:
	CTrainingPipe() = default;
	CTrainingPipe(const CTrainingPipe &) = delete;
	CTrainingPipe &operator=(const CTrainingPipe &) = delete;
	~CTrainingPipe() { Close(); }

	void Close();
	PROCESS Launch(const char *pFile, const char *pMap);
	enum class EResult
	{
		WAITING,
		READY,
		FAILED,
	};
	EResult Receive(STrainingConnection &Connection);
	static bool Send(intptr_t Handle, const STrainingConnection &Connection);
};

#endif
