/* Copyright © 2026 BestProject Team */
#include "bestclient_updater_linux_font.h"
#include "bestclient_updater_linux_fs.h"

#include <SDL.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

static const int WND_W = 480;
static const int WND_H = 215;

static const SDL_Color C_BG = {22, 22, 22, 255};
static const SDL_Color C_GREEN = {105, 190, 70, 255};
static const SDL_Color C_ORANGE = {230, 80, 45, 255};
static const SDL_Color C_TITLE = {235, 245, 232, 255};
static const SDL_Color C_DIM = {140, 155, 135, 255};
static const SDL_Color C_BAR_BG = {40, 40, 40, 255};
static const SDL_Color C_ERROR = {230, 75, 45, 255};

static SDL_mutex *g_pLock = nullptr;
static SDL_atomic_t g_Percent;
static SDL_atomic_t g_Failed;
static SDL_atomic_t g_Done;
static std::string g_Status = "Starting...";

static void SetStatus(const char *pText)
{
	SDL_LockMutex(g_pLock);
	g_Status = pText;
	SDL_UnlockMutex(g_pLock);
}

static std::string GetStatus()
{
	SDL_LockMutex(g_pLock);
	const std::string Copy = g_Status;
	SDL_UnlockMutex(g_pLock);
	return Copy;
}

static void SetPercent(int Pct)
{
	if(Pct < 0)
		Pct = 0;
	if(Pct > 100)
		Pct = 100;
	SDL_AtomicSet(&g_Percent, Pct);
}

static void Fail(const char *pMsg)
{
	SDL_AtomicSet(&g_Failed, 1);
	SetStatus(pMsg);
}

static int ExtractArchive(int Archive, int Directory)
{
	const pid_t Child = fork();
	if(Child == -1)
		return -1;
	if(Child == 0)
	{
		if(fchdir(Directory) != 0 || dup2(Archive, STDIN_FILENO) < 0)
			_exit(127);
		execlp("tar", "tar", "-xJf", "-", nullptr);
		_exit(127);
	}
	int Status = 0;
	if(waitpid(Child, &Status, 0) == -1)
		return -1;
	if(WIFEXITED(Status))
		return WEXITSTATUS(Status);
	return -1;
}

static bool ProcessGone(pid_t Pid)
{
	return kill(Pid, 0) == -1 && errno == ESRCH;
}

static const char *k_apUserDirs[] = {
	"data/assets/arrow",
	"data/assets/arrows",
	"data/assets/audio",
	"data/audio",
};

struct SWorkerArgs
{
	pid_t m_Pid;
	std::string m_Archive;
	std::string m_InstallDir;
	std::string m_ExePath;
};

static int WorkerThreadFn(void *pData)
{
	std::unique_ptr<SWorkerArgs> pArgs(static_cast<SWorkerArgs *>(pData));
	auto Failed = [](const char *pMessage) {
		Fail(pMessage);
		return 1;
	};

	SetStatus("Waiting for client to close...");
	SetPercent(2);
	while(!ProcessGone(pArgs->m_Pid))
		usleep(200 * 1000);
	SetPercent(8);

	const BcFs::CFile Install(open(pArgs->m_InstallDir.c_str(), BcFs::DIR_FLAGS));
	if(Install.Fd() < 0)
		return Failed("Failed to open installation directory.");
	const BcFs::CFile Update(openat(Install.Fd(), "update", BcFs::DIR_FLAGS));
	if(Update.Fd() < 0)
		return Failed("Failed to open update directory.");
	const std::string ArchiveName = pArgs->m_Archive.substr(pArgs->m_Archive.find_last_of('/') + 1);
	const BcFs::CFile Archive(openat(Update.Fd(), ArchiveName.c_str(), BcFs::FILE_FLAGS));
	struct stat St;
	if(Archive.Fd() < 0 || fstat(Archive.Fd(), &St) != 0 || !S_ISREG(St.st_mode))
		return Failed("Failed to open update archive.");

	if(!BcFs::DeleteTree(Update.Fd(), "extract") || mkdirat(Update.Fd(), "extract", 0700) != 0)
		return Failed("Failed to create extraction directory.");
	const BcFs::CFile Extract(openat(Update.Fd(), "extract", BcFs::DIR_FLAGS));
	SetStatus("Extracting update...");
	if(Extract.Fd() < 0 || ExtractArchive(Archive.Fd(), Extract.Fd()) != 0)
		return Failed("Extraction failed. The archive may be corrupted.");
	SetPercent(50);

	int Count = 0;
	std::string First;
	const bool Listed = BcFs::ForEach(Extract.Fd(), [&](const char *pName) {
		++Count;
		if(Count == 1)
			First = pName;
		return true;
	});
	if(!Listed || Count == 0)
		return Failed("Invalid update archive.");
	const BcFs::CFile Sub(Count == 1 ? openat(Extract.Fd(), First.c_str(), BcFs::DIR_FLAGS) : -1);
	const int Root = Sub.Fd() >= 0 ? Sub.Fd() : Extract.Fd();
	size_t Total = 0;
	const bool Valid = BcFs::CopyTree(Root, -1, [&]() { ++Total; }, true);
	if(!Valid || Total == 0)
		return Failed("Invalid or unsupported update files.");

	SetStatus("Backing up settings...");
	const std::string BackupName = "backup_" + std::to_string(pArgs->m_Pid);
	if(mkdirat(Update.Fd(), BackupName.c_str(), 0700) != 0)
		return Failed("Failed to create backup directory.");
	const BcFs::CFile Backup(openat(Update.Fd(), BackupName.c_str(), BcFs::DIR_FLAGS));
	if(Backup.Fd() < 0)
		return Failed("Failed to open backup directory.");
	for(const char *pRel : k_apUserDirs)
	{
		if(!BcFs::CopyUserDir(Install.Fd(), Backup.Fd(), pRel))
			return Failed("Failed to back up settings.");
	}
	SetPercent(55);

	SetStatus("Installing files...");
	size_t Done = 0;
	const bool Installed = BcFs::CopyTree(Root, Install.Fd(), [&]() { SetPercent(55 + int(++Done * 35 / Total)); }, true);
	SetPercent(90);

	SetStatus("Restoring settings...");
	bool Restored = true;
	for(const char *pRel : k_apUserDirs)
	{
		if(!BcFs::CopyUserDir(Backup.Fd(), Install.Fd(), pRel))
			Restored = false;
	}
	if(!Restored || !Installed)
		return Failed("Update failed. Backup kept in the update folder.");
	SetPercent(95);

	SetStatus("Cleaning up...");
	unlinkat(Update.Fd(), ArchiveName.c_str(), 0);
	BcFs::DeleteTree(Update.Fd(), "extract");
	BcFs::DeleteTree(Update.Fd(), BackupName.c_str());
	SetPercent(100);

	SetStatus("Launching BestClient...");
	usleep(500 * 1000);

	const std::string ExeName = pArgs->m_ExePath.substr(pArgs->m_ExePath.find_last_of('/') + 1);
	const BcFs::CFile Exe(openat(Install.Fd(), ExeName.c_str(), BcFs::FILE_FLAGS));
	if(Exe.Fd() < 0 || fstat(Exe.Fd(), &St) != 0 || !S_ISREG(St.st_mode))
		return Failed("Failed to open BestClient.");
	const pid_t Child = fork();
	if(Child < 0)
		return Failed("Failed to start BestClient.");
	if(Child == 0)
	{
		if(fchdir(Install.Fd()) != 0)
			_exit(1);
		char *apArgv[] = {(char *)pArgs->m_ExePath.c_str(), nullptr};
		fexecve(Exe.Fd(), apArgv, environ);
		_exit(1);
	}

	usleep(300 * 1000);

	SDL_AtomicSet(&g_Done, 1);
	return 0;
}

static SDL_Color LerpColor(SDL_Color A, SDL_Color B, float T)
{
	SDL_Color Out;
	Out.r = (Uint8)(A.r + T * (B.r - A.r));
	Out.g = (Uint8)(A.g + T * (B.g - A.g));
	Out.b = (Uint8)(A.b + T * (B.b - A.b));
	Out.a = 255;
	return Out;
}

static void DrawGradientH(SDL_Renderer *pRenderer, SDL_Rect Rect, SDL_Color C1, SDL_Color C2)
{
	if(Rect.w <= 0)
		return;
	for(int X = 0; X < Rect.w; ++X)
	{
		const float T = Rect.w > 1 ? (float)X / (float)(Rect.w - 1) : 0.0f;
		const SDL_Color C = LerpColor(C1, C2, T);
		SDL_SetRenderDrawColor(pRenderer, C.r, C.g, C.b, 255);
		SDL_Rect Col = {Rect.x + X, Rect.y, 1, Rect.h};
		SDL_RenderFillRect(pRenderer, &Col);
	}
}

static void Render(SDL_Renderer *pRenderer)
{
	SDL_SetRenderDrawColor(pRenderer, C_BG.r, C_BG.g, C_BG.b, 255);
	SDL_RenderClear(pRenderer);

	SDL_Rect TopBar = {0, 0, WND_W, 4};
	DrawGradientH(pRenderer, TopBar, C_GREEN, C_ORANGE);

	{
		const int Scale = 4;
		const int W1 = BcFont::TextWidth("BestClient", Scale);
		BcFont::DrawText(pRenderer, (WND_W - W1) / 2, 14, Scale, "BestClient", C_TITLE);
		const int W2 = BcFont::TextWidth("Updater", Scale);
		BcFont::DrawText(pRenderer, (WND_W - W2) / 2, 48, Scale, "Updater", C_TITLE);
	}

	const int BarL = 40, BarR = WND_W - 80, BarT = 110, BarB = 134;

	SDL_SetRenderDrawColor(pRenderer, C_BAR_BG.r, C_BAR_BG.g, C_BAR_BG.b, 255);
	{
		SDL_Rect Bg = {BarL, BarT, BarR - BarL, BarB - BarT};
		SDL_RenderFillRect(pRenderer, &Bg);
	}

	const int Pct = SDL_AtomicGet(&g_Percent);
	const bool Failed = SDL_AtomicGet(&g_Failed) != 0;
	const int FillW = (BarR - BarL) * Pct / 100;
	if(FillW > 0)
	{
		if(Failed)
		{
			SDL_SetRenderDrawColor(pRenderer, C_ERROR.r, C_ERROR.g, C_ERROR.b, 255);
			SDL_Rect Fill = {BarL, BarT, FillW, BarB - BarT};
			SDL_RenderFillRect(pRenderer, &Fill);
		}
		else
		{
			const SDL_Color FillEnd = LerpColor(C_GREEN, C_ORANGE, Pct / 100.0f);
			SDL_Rect Fill = {BarL, BarT, FillW, BarB - BarT};
			DrawGradientH(pRenderer, Fill, C_GREEN, FillEnd);
		}
	}

	{
		char aBuf[8];
		snprintf(aBuf, sizeof(aBuf), "%d%%", Pct);
		BcFont::DrawText(pRenderer, BarR + 6, BarT + 5, 2, aBuf, Failed ? C_ERROR : C_TITLE);
	}

	{
		const std::string Status = GetStatus();
		BcFont::DrawText(pRenderer, BarL, BarB + 12, 2, Status.c_str(), Failed ? C_ERROR : C_DIM);
	}

	if(Failed)
		BcFont::DrawText(pRenderer, BarL, WND_H - 24, 2, "Press Esc to close.", C_DIM);

	SDL_RenderPresent(pRenderer);
}

int main(int argc, char **argv)
{
	if(argc < 5)
	{
		fprintf(stderr, "Usage: bestclient-updater <pid> <archive> <install_dir> <exe>\n");
		return 1;
	}

	auto *pArgs = new SWorkerArgs();
	pArgs->m_Pid = (pid_t)atol(argv[1]);
	pArgs->m_Archive = argv[2];
	pArgs->m_InstallDir = argv[3];
	pArgs->m_ExePath = argv[4];

	if(SDL_Init(SDL_INIT_VIDEO) != 0)
	{
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return 1;
	}

	g_pLock = SDL_CreateMutex();

	SDL_Window *pWindow = SDL_CreateWindow("BestClient Updater",
		SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		WND_W, WND_H, SDL_WINDOW_BORDERLESS);
	if(!pWindow)
	{
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		SDL_Quit();
		return 1;
	}

	SDL_Renderer *pRenderer = SDL_CreateRenderer(pWindow, -1, SDL_RENDERER_ACCELERATED);
	if(!pRenderer)
		pRenderer = SDL_CreateRenderer(pWindow, -1, SDL_RENDERER_SOFTWARE);

	SDL_Thread *pThread = SDL_CreateThread(WorkerThreadFn, "bc-updater-worker", pArgs);
	if(pThread)
		SDL_DetachThread(pThread);

	bool Running = true;
	while(Running)
	{
		SDL_Event Event;
		while(SDL_PollEvent(&Event))
		{
			if(Event.type == SDL_QUIT)
				Running = false;
			else if(Event.type == SDL_KEYDOWN && Event.key.keysym.sym == SDLK_ESCAPE)
				Running = false;
		}

		if(SDL_AtomicGet(&g_Done) != 0)
			Running = false;

		Render(pRenderer);
		SDL_Delay(16);
	}

	SDL_DestroyRenderer(pRenderer);
	SDL_DestroyWindow(pWindow);
	SDL_DestroyMutex(g_pLock);
	SDL_Quit();
	return 0;
}
