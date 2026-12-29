#include "training_pipe.h"

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#include <windows.h>

#include <vector>
#elif defined(CONF_FAMILY_UNIX)
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

#if !defined(CONF_PLATFORM_LINUX)
extern char **environ;
#endif
#endif

#include <string>

void CTrainingPipe::Close()
{
	if(m_Handle == -1)
		return;
#if defined(CONF_FAMILY_WINDOWS)
	CloseHandle(reinterpret_cast<HANDLE>(m_Handle));
#else
	close(m_Handle);
#endif
	m_Handle = -1;
}

PROCESS CTrainingPipe::Launch(const char *pFile, const char *pMap)
{
	Close();
#if defined(CONF_FAMILY_WINDOWS)
	HANDLE Read, Write;
	if(!CreatePipe(&Read, &Write, nullptr, 0))
		return INVALID_PROCESS;
	m_Handle = reinterpret_cast<intptr_t>(Read);
	const std::string Handle = std::to_string(reinterpret_cast<intptr_t>(Write));
	const char *apArgs[] = {pFile, "--bc-training-v1", pMap, Handle.c_str()};
	std::wstring Command = windows_args_to_wide(apArgs, std::size(apArgs));
	STARTUPINFOEXW Startup{};
	Startup.StartupInfo.cb = sizeof(Startup);
	Startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
	Startup.StartupInfo.wShowWindow = SW_SHOWMINNOACTIVE;
	SIZE_T Size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &Size);
	std::vector<unsigned char> vAttributes(Size);
	Startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(vAttributes.data());
	PROCESS_INFORMATION Process{};
	if(InitializeProcThreadAttributeList(Startup.lpAttributeList, 1, 0, &Size))
	{
		if(SetHandleInformation(Write, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) &&
			UpdateProcThreadAttribute(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &Write, sizeof(Write), nullptr, nullptr) &&
			CreateProcessW(windows_utf8_to_wide(pFile).c_str(), Command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &Startup.StartupInfo, &Process))
			CloseHandle(Process.hThread);
		DeleteProcThreadAttributeList(Startup.lpAttributeList);
	}
	CloseHandle(Write);
	if(!Process.hProcess)
		Close();
	return Process.hProcess;
#elif defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_EMSCRIPTEN)
	return INVALID_PROCESS;
#else
	int aPipe[2];
#if defined(CONF_PLATFORM_LINUX)
	if(pipe2(aPipe, O_CLOEXEC) != 0)
#else
	if(pipe(aPipe) != 0)
#endif
		return INVALID_PROCESS;
	m_Handle = aPipe[0];
	PROCESS Process = INVALID_PROCESS;
	posix_spawn_file_actions_t Actions;
	if(fcntl(aPipe[0], F_SETFL, O_NONBLOCK) == 0 && fcntl(aPipe[0], F_SETFD, FD_CLOEXEC) == 0 &&
		fcntl(aPipe[1], F_SETFD, FD_CLOEXEC) == 0 && posix_spawn_file_actions_init(&Actions) == 0)
	{
		char aFd[] = "3";
		char aMode[] = "--bc-training-v1";
		char *apArgs[] = {const_cast<char *>(pFile), aMode, const_cast<char *>(pMap), aFd, nullptr};
		if(posix_spawn_file_actions_adddup2(&Actions, aPipe[1], 3) != 0 ||
			posix_spawnp(&Process, pFile, &Actions, nullptr, apArgs, environ) != 0)
			Process = INVALID_PROCESS;
		posix_spawn_file_actions_destroy(&Actions);
	}
	close(aPipe[1]);
	if(Process == INVALID_PROCESS)
		Close();
	return Process;
#endif
}

CTrainingPipe::EResult CTrainingPipe::Receive(STrainingConnection &Connection)
{
#if defined(CONF_FAMILY_WINDOWS)
	HANDLE Read = reinterpret_cast<HANDLE>(m_Handle);
	DWORD Available, Bytes;
	if(!PeekNamedPipe(Read, nullptr, 0, nullptr, &Available, nullptr))
	{
		Close();
		return EResult::FAILED;
	}
	if(!Available)
		return EResult::WAITING;
	const bool Ok = ReadFile(Read, &Connection, sizeof(Connection), &Bytes, nullptr) && Bytes == sizeof(Connection);
#else
	const ssize_t Bytes = read(m_Handle, &Connection, sizeof(Connection));
	if(Bytes < 0 && (errno == EAGAIN || errno == EINTR))
		return EResult::WAITING;
	const bool Ok = Bytes == sizeof(Connection);
#endif
	Close();
	return Ok ? EResult::READY : EResult::FAILED;
}

bool CTrainingPipe::Send(intptr_t Handle, const STrainingConnection &Connection)
{
#if defined(CONF_FAMILY_WINDOWS)
	HANDLE Write = reinterpret_cast<HANDLE>(Handle);
	DWORD Bytes;
	if(GetFileType(Write) != FILE_TYPE_PIPE)
		return false;
	const bool Ok = WriteFile(Write, &Connection, sizeof(Connection), &Bytes, nullptr) && Bytes == sizeof(Connection);
	CloseHandle(Write);
#else
	struct stat St;
	if(fstat(Handle, &St) != 0 || !S_ISFIFO(St.st_mode))
		return false;
	const bool Ok = write(Handle, &Connection, sizeof(Connection)) == sizeof(Connection);
	close(Handle);
#endif
	return Ok;
}
