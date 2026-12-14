/* Copyright © 2026 BestProject Team */
#include "training_catalog.h"

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#undef NOGDI
#include <windows.h>
#if !defined(OFN_EXPLORER)
#include <commdlg.h>
#endif

std::optional<std::string> CTrainingCatalog::ChooseFile()
{
	wchar_t aPath[IO_MAX_PATH_LENGTH] = {};
	OPENFILENAMEW Dialog{};
	Dialog.lStructSize = sizeof(Dialog);
	Dialog.hwndOwner = GetActiveWindow();
	Dialog.lpstrFilter = L"DDNet / BestClient (*.map, *.tmap)\0*.map;*.tmap\0";
	Dialog.lpstrFile = aPath;
	Dialog.nMaxFile = std::size(aPath);
	Dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
	if(!GetOpenFileNameW(&Dialog))
		return std::nullopt;
	return windows_wide_to_utf8(aPath);
}
#endif
