#include "test.h"

// bestclient
#include <engine/map.h>
// bestclient
#include <engine/shared/datafile.h>
#include <engine/storage.h>

// bestclient
#include <game/gamecore.h>
#include <game/mapitems.h>
// bestclient
#include <game/mapitems_ex.h>

#include <gtest/gtest.h>

#include <memory>

TEST(Datafile, ExtendedType)
{
	std::unique_ptr<IStorage> pStorage = CreateLocalStorage();
	ASSERT_NE(pStorage, nullptr) << "Error creating local storage";

	CTestInfo Info;

	CMapItemTest ItemTest;
	ItemTest.m_Version = 1;
	ItemTest.m_aFields[0] = 1234;
	ItemTest.m_aFields[1] = 5678;
	ItemTest.m_Field3 = 9876;
	ItemTest.m_Field4 = 5432;

	{
		CDataFileWriter Writer;
		ASSERT_TRUE(Writer.Open(pStorage.get(), Info.m_aFilename));

		Writer.AddItem(MAPITEMTYPE_TEST, 0x8000, sizeof(ItemTest), &ItemTest);

		Writer.Finish();
	}

	{
		CDataFileReader Reader;
		ASSERT_TRUE(Reader.Open(pStorage.get(), Info.m_aFilename, IStorage::TYPE_ALL));

		int Start, Num;
		Reader.GetType(MAPITEMTYPE_TEST, &Start, &Num);
		EXPECT_EQ(Num, 1);

		int Index = Reader.FindItemIndex(MAPITEMTYPE_TEST, 0x8000);
		EXPECT_EQ(Start, Index);
		ASSERT_GE(Index, 0);
		ASSERT_EQ(Reader.GetItemSize(Index), (int)sizeof(ItemTest));

		int Type, Id;
		const CMapItemTest *pTest = (const CMapItemTest *)Reader.GetItem(Index, &Type, &Id);
		EXPECT_EQ(pTest, Reader.FindItem(MAPITEMTYPE_TEST, 0x8000));
		EXPECT_EQ(Type, MAPITEMTYPE_TEST);
		EXPECT_EQ(Id, 0x8000);

		EXPECT_EQ(pTest->m_Version, ItemTest.m_Version);
		EXPECT_EQ(pTest->m_aFields[0], ItemTest.m_aFields[0]);
		EXPECT_EQ(pTest->m_aFields[1], ItemTest.m_aFields[1]);
		EXPECT_EQ(pTest->m_Field3, ItemTest.m_Field3);
		EXPECT_EQ(pTest->m_Field4, ItemTest.m_Field4);

		Reader.Close();
	}

	if(!HasFailure())
	{
		pStorage->RemoveFile(Info.m_aFilename, IStorage::TYPE_SAVE);
	}
}

TEST(Datafile, StringData)
{
	std::unique_ptr<IStorage> pStorage = CreateLocalStorage();
	ASSERT_NE(pStorage, nullptr) << "Error creating local storage";

	CTestInfo Info;

	{
		CDataFileWriter Writer;
		ASSERT_TRUE(Writer.Open(pStorage.get(), Info.m_aFilename));

		EXPECT_EQ(Writer.AddDataString(""), -1); // Empty string is not added
		EXPECT_EQ(Writer.AddDataString("Abc"), 0);
		EXPECT_EQ(Writer.AddDataString("DDNet最好了"), 1);
		EXPECT_EQ(Writer.AddDataString("aβい🐘"), 2);
		EXPECT_EQ(Writer.AddData(3, "Abc"), 3); // Not zero-terminated
		EXPECT_EQ(Writer.AddData(7, "foo\0bar"), 4); // Early zero-terminator
		EXPECT_EQ(Writer.AddData(5, "xyz\xff\0"), 5); // Truncated UTF-8
		EXPECT_EQ(Writer.AddData(4, "XYZ\xff"), 6); // Truncated UTF-8 and not zero-terminated

		Writer.Finish();
	}

	{
		CDataFileReader Reader;
		ASSERT_TRUE(Reader.Open(pStorage.get(), Info.m_aFilename, IStorage::TYPE_ALL));

		EXPECT_EQ(Reader.GetDataString(-1000), nullptr);
		EXPECT_STREQ(Reader.GetDataString(-1), "");
		EXPECT_STREQ(Reader.GetDataString(0), "Abc");
		EXPECT_STREQ(Reader.GetDataString(1), "DDNet最好了");
		EXPECT_STREQ(Reader.GetDataString(2), "aβい🐘");
		EXPECT_EQ(Reader.GetDataString(3), nullptr);
		EXPECT_EQ(Reader.GetDataString(4), nullptr);
		EXPECT_EQ(Reader.GetDataString(5), nullptr);
		EXPECT_EQ(Reader.GetDataString(6), nullptr);
		EXPECT_EQ(Reader.GetDataString(1000), nullptr);

		// bestclient
		Reader.UnloadData(0);
		EXPECT_EQ(Reader.GetDataSize(0), 4);
		Reader.AddDataProcessor(0, [](void *pData, size_t) -> std::pair<void *, size_t> {
			free(pData);
			return {nullptr, 0};
		});
		EXPECT_EQ(Reader.GetData(0), nullptr);
		EXPECT_EQ(Reader.GetDataSize(0), 0);
		EXPECT_EQ(Reader.GetDataString(0), nullptr);
		// bestclient

		Reader.Close();
	}

	if(!HasFailure())
	{
		pStorage->RemoveFile(Info.m_aFilename, IStorage::TYPE_SAVE);
	}
}

// bestclient
TEST(Datafile, MapLayerBounds)
{
	CTestInfo Info;
	Info.m_DeleteTestStorageFilesOnSuccess = true;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);

	const auto Load = [&](int Width, int NumQuads, int Version, size_t ItemSize) {
		CDataFileWriter Writer;
		if(!Writer.Open(pStorage.get(), "layers.map"))
			return false;
		CMapItemVersion MapVersion{1};
		Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(MapVersion), &MapVersion);
		CMapItemGroup Group{};
		Group.m_Version = 3;
		Group.m_NumLayers = 2;
		Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);

		CTile Tile{};
		Tile.m_Skip = 3;
		CMapItemLayerTilemap Game{};
		Game.m_Layer.m_Type = LAYERTYPE_TILES;
		Game.m_Version = 4;
		Game.m_Width = Width;
		Game.m_Height = 2;
		Game.m_Flags = TILESLAYERFLAG_GAME;
		StrToInts(Game.m_aName, std::size(Game.m_aName), "Game");
		Game.m_Data = Writer.AddData(sizeof(Tile), &Tile);
		Writer.AddItem(MAPITEMTYPE_LAYER, 0, sizeof(Game), &Game);

		CQuad Quad{};
		CMapItemLayerQuads Quads{};
		Quads.m_Layer.m_Type = LAYERTYPE_QUADS;
		Quads.m_Version = Version;
		Quads.m_NumQuads = NumQuads;
		Quads.m_Data = Writer.AddData(sizeof(Quad), &Quad);
		Writer.AddItem(MAPITEMTYPE_LAYER, 1, ItemSize, &Quads);
		Writer.Finish();
		return CreateMap()->Load(pStorage.get(), "layers.map", IStorage::TYPE_SAVE);
	};

	constexpr size_t FullSize = sizeof(CMapItemLayerQuads);
	constexpr size_t LegacySize = FullSize - sizeof(CMapItemLayerQuads::m_aName);
	EXPECT_TRUE(Load(2, 1, 2, FullSize));
	EXPECT_TRUE(Load(2, 1, 1, LegacySize));
	EXPECT_FALSE(Load(2, 1, 2, LegacySize));
	EXPECT_FALSE(Load(2, 2, 2, FullSize));
	EXPECT_FALSE(Load(3, 1, 2, FullSize));
}
// bestclient
