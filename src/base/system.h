#ifndef BASE_SYSTEM_H
#define BASE_SYSTEM_H

#include <base/dbg.h>
#include <base/fs.h>
#include <base/io.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>

#if defined(CONF_MULTIMAPPING_LEGACY_NAMES)
#include <game/editor/mapitems/image.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/mapitems.h>

#include <algorithm>

#define m_Reserved m_MustBe0
#define m_AutoMapper m_Automapper
#define m_AutoMapperConfig m_AutomapperConfig

template<typename T>
constexpr T minimum(T A, T B)
{
	return std::min(A, B);
}

template<typename T>
constexpr T maximum(T A, T B)
{
	return std::max(A, B);
}

#endif

#endif
