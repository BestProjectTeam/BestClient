/* Copyright © 2026 BestProject Team */
#ifndef TOOLS_BESTCLIENT_UPDATER_LINUX_FS_H
#define TOOLS_BESTCLIENT_UPDATER_LINUX_FS_H

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

namespace BcFs
{
	constexpr int DIR_FLAGS = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
	constexpr int FILE_FLAGS = O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC;

	class CFile
	{
		int m_Fd;

	public:
		explicit CFile(int Fd) :
			m_Fd(Fd) {}
		CFile(const CFile &) = delete;
		CFile &operator=(const CFile &) = delete;
		~CFile()
		{
			if(m_Fd >= 0)
				close(m_Fd);
		}
		int Fd() const { return m_Fd; }
	};

	template<typename F>
	bool ForEach(int Dir, F Visit)
	{
		const int Fd = openat(Dir, ".", DIR_FLAGS);
		if(Fd < 0)
			return false;
		DIR *pDir = fdopendir(Fd);
		if(!pDir)
		{
			close(Fd);
			return false;
		}
		bool Ok = true;
		while(Ok)
		{
			errno = 0;
			const dirent *pEntry = readdir(pDir);
			if(!pEntry)
			{
				Ok = errno == 0;
				break;
			}
			const char *pName = pEntry->d_name;
			if(strcmp(pName, ".") != 0 && strcmp(pName, "..") != 0)
				Ok = Visit(pName);
		}
		closedir(pDir);
		return Ok;
	}

	inline bool DeleteTree(int Parent, const char *pName)
	{
		if(unlinkat(Parent, pName, 0) == 0 || errno == ENOENT)
			return true;
		if(errno != EISDIR)
			return false;
		const CFile Dir(openat(Parent, pName, DIR_FLAGS));
		return Dir.Fd() >= 0 && ForEach(Dir.Fd(), [&](const char *pChild) {
			return DeleteTree(Dir.Fd(), pChild);
		}) && unlinkat(Parent, pName, AT_REMOVEDIR) == 0;
	}

	inline int MakeDir(int Parent, const char *pName)
	{
		if(mkdirat(Parent, pName, 0755) != 0 && errno != EEXIST)
			return -1;
		return openat(Parent, pName, DIR_FLAGS);
	}

	inline bool CopyFile(int Src, int DstDir, const char *pName, mode_t Mode)
	{
		const std::string Temp = ".bc-update-" + std::to_string(getpid());
		const int Out = openat(DstDir, Temp.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
		if(Out < 0)
			return false;
		bool Ok = true;
		char aBuf[65536];
		while(Ok)
		{
			const ssize_t Size = read(Src, aBuf, sizeof(aBuf));
			if(Size < 0 && errno == EINTR)
				continue;
			if(Size <= 0)
			{
				Ok = Size == 0;
				break;
			}
			for(ssize_t Offset = 0; Offset < Size;)
			{
				const ssize_t Written = write(Out, aBuf + Offset, Size - Offset);
				if(Written < 0 && errno == EINTR)
					continue;
				if(Written <= 0)
				{
					Ok = false;
					break;
				}
				Offset += Written;
			}
		}
		Ok = Ok && fchmod(Out, Mode & 0777) == 0;
		if(close(Out) == 0 && Ok && renameat(DstDir, Temp.c_str(), DstDir, pName) == 0)
			return true;
		unlinkat(DstDir, Temp.c_str(), 0);
		return false;
	}

	inline bool CopyTree(int SrcDir, int DstDir, const std::function<void()> &PerFile = {}, bool PackageRoot = false)
	{
		return ForEach(SrcDir, [&](const char *pName) {
			if(PackageRoot && !strcmp(pName, "update"))
				return false;
			const CFile Src(openat(SrcDir, pName, FILE_FLAGS));
			struct stat St;
			if(Src.Fd() < 0 || fstat(Src.Fd(), &St) != 0)
				return false;
			if(S_ISDIR(St.st_mode))
			{
				const CFile Dst(DstDir < 0 ? -1 : MakeDir(DstDir, pName));
				if(DstDir >= 0 && Dst.Fd() < 0)
					return false;
				return CopyTree(Src.Fd(), Dst.Fd(), PerFile);
			}
			if(!S_ISREG(St.st_mode) || (DstDir >= 0 && !CopyFile(Src.Fd(), DstDir, pName, St.st_mode)))
				return false;
			if(PerFile)
				PerFile();
			return true;
		});
	}

	inline bool CopyUserDir(int SrcDir, int DstDir, const char *pRelative)
	{
		const char *pSlash = strchr(pRelative, '/');
		const std::string Name(pRelative, pSlash ? pSlash - pRelative : strlen(pRelative));
		if(Name.empty() || Name == "." || Name == "..")
			return false;
		const CFile Src(openat(SrcDir, Name.c_str(), DIR_FLAGS));
		if(Src.Fd() < 0)
			return errno == ENOENT;
		const CFile Dst(MakeDir(DstDir, Name.c_str()));
		if(Dst.Fd() < 0)
			return false;
		return pSlash ? CopyUserDir(Src.Fd(), Dst.Fd(), pSlash + 1) : CopyTree(Src.Fd(), Dst.Fd());
	}
}

#endif
