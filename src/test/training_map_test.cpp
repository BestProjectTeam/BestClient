#include "test.h"

#include <base/io.h>

#include <engine/map.h>
#include <engine/shared/datafile.h>

#include <game/client/components/bestclient/training/training_editor.h>
#include <game/client/components/bestclient/training/training_map.h>
#include <game/gamecore.h>
#include <game/mapitems_ex.h>

#include <gtest/gtest.h>

#include <climits>
#include <cstring>

namespace
{
	constexpr int WIDTH = 24;
	constexpr int HEIGHT = 16;
	constexpr const char *SOURCE = "source.map";
	constexpr const char *SAVED = "maps/traning/Bridge.tmap";

	class CTrainingMapTest : public testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CTrainingMap m_Map;
		STrainingScene m_Scene;

		void SetUp() override
		{
			m_Info.m_DeleteTestStorageFilesOnSuccess = true;
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
		}

		void CreateSource(bool Switch, int Reserved = 1, bool Front = false)
		{
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), SOURCE));
			CMapItemVersion Version{1};
			Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);
			const char aSettings[] = "switch_open 1\0exec unwanted.cfg\0tune gravity 0.5";
			std::string Settings(aSettings, sizeof(aSettings));
			for(int Number = 2; Number <= Reserved; ++Number)
				Settings += "switch_open " + std::to_string(Number) + '\0';
			CMapItemInfoSettings Info{{1, -1, -1, -1, -1}, Writer.AddData(Settings.size(), Settings.data())};
			Writer.AddItem(MAPITEMTYPE_INFO, 0, sizeof(Info), &Info);
			CMapItemGroup Group{};
			Group.m_Version = 3;
			Group.m_NumLayers = 1 + (int)Switch + (int)Front;
			Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);
			Group.m_StartLayer = Group.m_NumLayers;
			Group.m_NumLayers = 1;
			Writer.AddItem(MAPITEMTYPE_GROUP, 1, sizeof(Group), &Group);

			CTile aTiles[WIDTH * HEIGHT]{};
			aTiles[4 * WIDTH + 6].m_Index = TILE_FREEZE;
			aTiles[4 * WIDTH + 9].m_Index = TILE_DFREEZE;
			aTiles[5 * WIDTH + 10].m_Index = TILE_NOHOOK;
			aTiles[6 * WIDTH + 10].m_Index = TILE_NOLASER;
			CMapItemLayerTilemap Layer{};
			Layer.m_Layer.m_Type = LAYERTYPE_TILES;
			Layer.m_Version = 3;
			Layer.m_Width = WIDTH;
			Layer.m_Height = HEIGHT;
			Layer.m_Color = {255, 255, 255, 255};
			Layer.m_Image = Layer.m_ColorEnv = Layer.m_Switch = Layer.m_Tele = Layer.m_Tune = Layer.m_Speedup = Layer.m_Front = -1;
			Layer.m_Flags = TILESLAYERFLAG_GAME;
			StrToInts(Layer.m_aName, 3, "Game");
			Layer.m_Data = Writer.AddData(sizeof(aTiles), aTiles);
			Writer.AddItem(MAPITEMTYPE_LAYER, 0, sizeof(Layer), &Layer);
			if(Switch)
			{
				CSwitchTile aSwitch[WIDTH * HEIGHT]{};
				aSwitch[2 * WIDTH + 7] = {2, TILE_FREEZE, 0, 0};
				aSwitch[3 * WIDTH + 7] = {2, TILE_SWITCHOPEN, 0, 0};
				Layer.m_Flags = TILESLAYERFLAG_SWITCH;
				StrToInts(Layer.m_aName, 3, "Switch");
				Layer.m_Data = Writer.AddData(sizeof(aTiles), aTiles);
				Layer.m_Switch = Writer.AddData(sizeof(aSwitch), aSwitch);
				Writer.AddItem(MAPITEMTYPE_LAYER, 1, sizeof(Layer), &Layer);
			}
			Layer.m_Switch = -1;
			if(Front)
			{
				CTile aFront[WIDTH * HEIGHT]{};
				aFront[4 * WIDTH + 7].m_Index = TILE_FREEZE;
				aFront[4 * WIDTH + 8].m_Index = TILE_DEATH;
				aFront[4 * WIDTH + 9].m_Index = TILE_LFREEZE;
				Layer.m_Flags = TILESLAYERFLAG_FRONT;
				StrToInts(Layer.m_aName, 3, "Front");
				Layer.m_Data = Writer.AddData(sizeof(aTiles), aTiles);
				Layer.m_Front = Writer.AddData(sizeof(aFront), aFront);
				Writer.AddItem(MAPITEMTYPE_LAYER, Group.m_StartLayer - 1, sizeof(Layer), &Layer);
				Layer.m_Front = -1;
			}
			Layer.m_Flags = 0;
			StrToInts(Layer.m_aName, 3, "Background");
			Layer.m_Data = Writer.AddData(sizeof(aTiles), aTiles);
			Writer.AddItem(MAPITEMTYPE_LAYER, Group.m_StartLayer, sizeof(Layer), &Layer);
			const CMapItemTest Extra{1, {2, 3}, 4, 5};
			Writer.AddItem(MAPITEMTYPE_TEST, 9, sizeof(Extra), &Extra);
			Writer.Finish();

			ASSERT_EQ(m_Map.Open(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, m_Scene), nullptr);
			m_Scene.m_Player = {2, 4};
			m_Scene.m_Finish = {18, 5, 2, 3};
		}

		void AddObjects()
		{
			m_Scene.m_Dummy = STrainingDummy{{3, 6}, true, true, 11};
			m_Scene.m_RetryOnFreeze = true;
			m_Scene.m_RetrySeconds = 5;
			m_Scene.m_FinishBoth = true;
			m_Scene.m_vDoors.push_back({11, 0x4affeb, {6, 7}, 4, 6, {1, 2, 2, 2}, false});
			m_Scene.m_vDoors.push_back({27, 0xffad61, {14, 4}, 0, 3, {8, 7, 2, 1}, true});
			m_Scene.m_vPlatforms.push_back({5, {8, 10, 4, 1}});
		}
	};

	TEST_F(CTrainingMapTest, PortableContainer)
	{
		CreateSource(false);
		AddObjects();
		EXPECT_FALSE(m_Map.HasSavePath()); // bestclient
		ASSERT_EQ(m_Map.Save(m_pStorage.get(), "Bridge.tmap", m_Scene, false), nullptr);
		m_Scene.m_RetrySeconds = 0;
		ASSERT_EQ(m_Map.SaveCurrent(m_pStorage.get(), m_Scene), nullptr); // bestclient
		EXPECT_NE(m_Map.Save(m_pStorage.get(), "Bridge", m_Scene, false), nullptr);
		EXPECT_NE(m_Map.Save(m_pStorage.get(), "../Bridge", m_Scene, true), nullptr);
		ASSERT_TRUE(m_pStorage->RemoveFile(SOURCE, IStorage::TYPE_SAVE));

		CTrainingMap Copy;
		STrainingScene Scene;
		ASSERT_EQ(Copy.Open(m_pStorage.get(), SAVED, IStorage::TYPE_SAVE, Scene), nullptr);
		EXPECT_EQ(Scene, m_Scene);
		EXPECT_STREQ(Copy.Name(), "source");
		EXPECT_EQ(Copy.Width(), WIDTH);
		Scene.m_vDoors.erase(Scene.m_vDoors.begin());
		Scene.m_Dummy->m_Timed = false;
		ASSERT_EQ(Copy.Save(m_pStorage.get(), "Bridge", Scene, true), nullptr);
		ASSERT_EQ(m_Map.Open(m_pStorage.get(), SAVED, IStorage::TYPE_SAVE, m_Scene), nullptr);
		EXPECT_EQ(Scene, m_Scene);
	}

	TEST_F(CTrainingMapTest, ResaveOpenedFileInPlace) // bestclient
	{
		CreateSource(false);
		ASSERT_EQ(m_Map.Save(m_pStorage.get(), "Bridge", m_Scene, false), nullptr);
		ASSERT_TRUE(m_pStorage->CreateFolder("external", IStorage::TYPE_SAVE));
		const char *pExternal = "external/Bridge.TMAP";
		ASSERT_TRUE(m_pStorage->RenameFile(SAVED, pExternal, IStorage::TYPE_SAVE));
		char aPath[IO_MAX_PATH_LENGTH];
		m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, pExternal, aPath, sizeof(aPath));

		CTrainingMap Opened;
		STrainingScene Scene;
		ASSERT_EQ(Opened.Open(m_pStorage.get(), aPath, IStorage::TYPE_ABSOLUTE, Scene), nullptr);
		EXPECT_TRUE(Opened.HasSavePath());
		Scene.m_RetrySeconds = 1;
		ASSERT_EQ(Opened.SaveCurrent(m_pStorage.get(), Scene), nullptr);
		EXPECT_FALSE(m_pStorage->FileExists(SAVED, IStorage::TYPE_SAVE));

		const STrainingScene Updated = Scene;
		Scene.m_Finish = {};
		EXPECT_NE(Opened.SaveCurrent(m_pStorage.get(), Scene), nullptr);
		ASSERT_EQ(Opened.Open(m_pStorage.get(), pExternal, IStorage::TYPE_SAVE, Scene), nullptr);
		EXPECT_EQ(Scene, Updated);
		ASSERT_EQ(Opened.Open(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, Scene), nullptr);
		EXPECT_FALSE(Opened.HasSavePath());
	} // bestclient

	TEST_F(CTrainingMapTest, WorkingMapAndRebuild)
	{
		for(bool Switch : {false, true})
		{
			CreateSource(Switch);
			AddObjects();
			SHA256_DIGEST Before, After;
			ASSERT_TRUE(m_pStorage->CalculateHashes(SOURCE, IStorage::TYPE_SAVE, &Before));
			std::vector<int> vNumbers;
			CTrainingFile File;
			ASSERT_EQ(m_Map.Prepare(m_pStorage.get(), m_Scene, File, vNumbers), nullptr);
			ASSERT_EQ(vNumbers, Switch ? (std::vector<int>{3, 4}) : (std::vector<int>{2, 3}));
			auto pMap = CreateMap();
			ASSERT_TRUE(pMap->Load(m_pStorage.get(), File.Path(), IStorage::TYPE_SAVE));
			auto Item = [&](int Type, int Id) { return pMap->FindItem(Type, Id); };
			ASSERT_NE(Item(MAPITEMTYPE_TEST, 9), nullptr);
			EXPECT_EQ(static_cast<CMapItemTest *>(Item(MAPITEMTYPE_TEST, 9))->m_Field4, 5);
			EXPECT_EQ(static_cast<CMapItemGroup *>(Item(MAPITEMTYPE_GROUP, 1))->m_StartLayer, 2);
			const int Settings = static_cast<CMapItemInfoSettings *>(Item(MAPITEMTYPE_INFO, 0))->m_Settings;
			const char aExpected[] = "switch_open 1\0tune gravity 0.5";
			ASSERT_EQ(pMap->GetDataSize(Settings), (int)sizeof(aExpected));
			EXPECT_EQ(std::memcmp(pMap->GetData(Settings), aExpected, sizeof(aExpected)), 0);
			auto Game = [&]() { return static_cast<CTile *>(pMap->GetData(static_cast<CMapItemLayerTilemap *>(Item(MAPITEMTYPE_LAYER, 0))->m_Data)); };
			ASSERT_NE(Game(), nullptr);
			EXPECT_EQ(Game()[4 * WIDTH + 6].m_Index, TILE_FREEZE);
			EXPECT_EQ(Game()[10 * WIDTH + 8].m_Index, TILE_SOLID);
			EXPECT_EQ(Game()[10 * WIDTH + 11].m_Index, TILE_SOLID);
			auto Tiles = [&]() { return static_cast<CSwitchTile *>(pMap->GetData(static_cast<CMapItemLayerTilemap *>(Item(MAPITEMTYPE_LAYER, 1))->m_Switch)); };
			ASSERT_NE(Tiles(), nullptr);
			EXPECT_EQ(Tiles()[7 * WIDTH + 6].m_Type, TILE_AIR);
			EXPECT_EQ(Tiles()[7 * WIDTH + 6].m_Number, vNumbers[0]);
			EXPECT_EQ(Tiles()[6 * WIDTH + 6].m_Type, 0);
			EXPECT_EQ(Tiles()[4 * WIDTH + 14].m_Number, vNumbers[1]);
			if(Switch)
			{
				EXPECT_EQ(Tiles()[2 * WIDTH + 7].m_Type, TILE_FREEZE);
			}
			pMap->Unload();
			const std::string OldPath = File.Path();
			m_Scene.m_vDoors.erase(m_Scene.m_vDoors.begin());
			m_Scene.m_vPlatforms.clear();
			ASSERT_EQ(m_Map.Prepare(m_pStorage.get(), m_Scene, File, vNumbers), nullptr);
			EXPECT_FALSE(m_pStorage->FileExists(OldPath.c_str(), IStorage::TYPE_SAVE));
			ASSERT_TRUE(pMap->Load(m_pStorage.get(), File.Path(), IStorage::TYPE_SAVE));
			EXPECT_EQ(Tiles()[7 * WIDTH + 6].m_Number, 0);
			EXPECT_EQ(Game()[10 * WIDTH + 8].m_Index, TILE_AIR);
			ASSERT_TRUE(m_pStorage->CalculateHashes(SOURCE, IStorage::TYPE_SAVE, &After));
			EXPECT_EQ(Before, After);
		}
	}

	TEST_F(CTrainingMapTest, LimitsAndConflicts)
	{
		CreateSource(true);
		ASSERT_EQ(m_Map.Validate(m_Scene), nullptr);
		m_Scene.m_FinishBoth = true;
		EXPECT_NE(m_Map.Validate(m_Scene), nullptr);
		AddObjects();
		ASSERT_EQ(m_Map.Validate(m_Scene), nullptr);
		const auto Original = m_Scene;
		auto Reject = [&]() {
			EXPECT_NE(m_Map.Validate(m_Scene), nullptr);
			m_Scene = Original;
		};
		m_Scene.m_Dummy->m_Seconds = 31;
		Reject();
		m_Scene.m_Area.m_Width = INT_MAX;
		Reject();
		m_Scene.m_vPlatforms[0].m_Rect = {6, 4, 1, 1};
		Reject();
		m_Scene.m_vPlatforms[0].m_Rect = {6, 5, 1, 1};
		Reject();
		m_Scene.m_vPlatforms[0].m_Rect = {1, 2, 1, 1};
		Reject();
		m_Scene.m_vDoors[0].m_Start.m_X = 7;
		Reject();
		m_Scene.m_vDoors[0].m_Start.m_X = 10;
		Reject();
		m_Scene.m_vDoors[0].m_Direction = 9;
		Reject();
		m_Scene.m_vDoors[1].m_Id = 11;
		Reject();
		m_Scene.m_vDoors[1].m_Zone.m_Width = INT_MAX;
		Reject();
	}

	TEST_F(CTrainingMapTest, InvalidInputPreservesDraft)
	{
		CreateSource(false);
		AddObjects();
		const auto Before = m_Scene;
		ASSERT_EQ(m_Map.Save(m_pStorage.get(), "Bridge", m_Scene, false), nullptr);
		IOHANDLE File = m_pStorage->OpenFile(SAVED, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		io_write(File, "bad", 3);
		io_close(File);
		EXPECT_NE(m_Map.Open(m_pStorage.get(), SAVED, IStorage::TYPE_SAVE, m_Scene), nullptr);
		EXPECT_EQ(m_Scene, Before);
		EXPECT_EQ(m_Map.Validate(m_Scene), nullptr);
	}

	TEST_F(CTrainingMapTest, RejectInvalidBlocks)
	{
		CreateSource(false);
		AddObjects();
		const auto Original = m_Scene;
		ASSERT_EQ(m_Map.Save(m_pStorage.get(), "Bridge", Original, false), nullptr);
		CDataFileReader Reader;
		ASSERT_TRUE(Reader.Open(m_pStorage.get(), SAVED, IStorage::TYPE_SAVE));
		ASSERT_EQ(Reader.GetItemSize(0), 6 * (int)sizeof(int));
		auto *pHeader = static_cast<int *>(Reader.GetItem(0));
		const auto *pJson = static_cast<const char *>(Reader.GetData(1));
		ASSERT_NE(pJson, nullptr);
		const std::string Json(pJson, Reader.GetDataSize(1));
		auto Reject = [&](int Field, int Value, const std::string &Description) {
			const int Old = pHeader[Field];
			pHeader[Field] = Value;
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "bad.tmap"));
			Writer.AddItem(0, 0, Reader.GetItemSize(0), pHeader);
			Writer.AddData(Reader.GetDataSize(0), Reader.GetData(0));
			Writer.AddData(Description.size(), Description.data());
			Writer.Finish();
			pHeader[Field] = Old;
			EXPECT_NE(m_Map.Open(m_pStorage.get(), "bad.tmap", IStorage::TYPE_SAVE, m_Scene), nullptr);
			EXPECT_EQ(m_Scene, Original);
		};
		Reject(1, 999, Json);
		Reject(2, -1, Json);
		Reject(3, INT_MAX, Json);
		Reject(4, 0, Json);
		std::string Changed = Json;
		const auto Hash = Changed.find("sha256");
		ASSERT_NE(Hash, std::string::npos);
		const auto Digit = Changed.find_first_of("0123456789abcdef", Hash + 6);
		ASSERT_NE(Digit, std::string::npos);
		Changed[Digit] = Changed[Digit] == '0' ? '1' : '0';
		Reject(5, Changed.size(), Changed);
		Reject(5, 2, "{}");
	}

	TEST_F(CTrainingMapTest, LastSwitchAndFailedRebuild)
	{
		CreateSource(false, 254);
		AddObjects();
		CTrainingFile File;
		std::vector<int> vNumbers;
		m_Scene.m_vDoors.pop_back();
		ASSERT_EQ(m_Map.Prepare(m_pStorage.get(), m_Scene, File, vNumbers), nullptr);
		const std::string Path = File.Path();
		ASSERT_EQ(vNumbers, std::vector<int>{255});
		m_Scene.m_vDoors.push_back({27, 0xffad61, {14, 4}, 0, 3, {8, 7, 2, 1}, true});
		EXPECT_NE(m_Map.Prepare(m_pStorage.get(), m_Scene, File, vNumbers), nullptr);
		EXPECT_EQ(vNumbers, std::vector<int>{255});
		EXPECT_EQ(Path, File.Path());
		EXPECT_TRUE(m_pStorage->FileExists(File.Path(), IStorage::TYPE_SAVE));
	}

	TEST_F(CTrainingMapTest, DoorDirectionsAndTimerFlags)
	{
		CreateSource(false);
		AddObjects();
		m_Scene.m_vPlatforms.clear();
		m_Scene.m_vDoors.resize(1);
		auto &Door = m_Scene.m_vDoors.front();
		Door.m_Start = {16, 8};
		Door.m_Length = 3;
		for(int Direction = 0; Direction < 8; ++Direction)
		{
			Door.m_Direction = Direction;
			ASSERT_EQ(m_Map.Validate(m_Scene), nullptr);
		}
		for(bool Hold : {false, true})
			for(bool Timed : {false, true})
			{
				m_Scene.m_Dummy->m_Hold = Hold;
				m_Scene.m_Dummy->m_Timed = Timed;
				ASSERT_EQ(m_Map.Save(m_pStorage.get(), "Bridge", m_Scene, true), nullptr);
				CTrainingMap Copy;
				STrainingScene Reloaded;
				ASSERT_EQ(Copy.Open(m_pStorage.get(), SAVED, IStorage::TYPE_SAVE, Reloaded), nullptr);
				EXPECT_EQ(m_Scene, Reloaded);
			}
	}

	TEST_F(CTrainingMapTest, ObjectMultiselection) // bestclient
	{
		CreateSource(false);
		AddObjects();
		const auto Original = m_Scene;
		using TEditor = CTrainingEditor;
		const TEditor::SObject Player{TEditor::PLAYER}, Dummy{TEditor::DUMMY};
		const TEditor::SObject FirstDoor{TEditor::DOOR, 11}, SecondDoor{TEditor::DOOR, 27}, Platform{TEditor::PLATFORM, 5};
		const std::vector<TEditor::SObject> vOrder{Player, Dummy, FirstDoor, SecondDoor, Platform, {TEditor::FINISH}};

		TEditor Editor;
		Editor.SelectFromList(Platform, vOrder, false, false);
		Editor.SelectFromList(FirstDoor, vOrder, true, false);
		EXPECT_EQ(Editor.SelectionCount(), 3u);
		EXPECT_TRUE(Editor.IsSelected(FirstDoor));
		EXPECT_TRUE(Editor.IsSelected(SecondDoor));
		EXPECT_TRUE(Editor.IsSelected(Platform));
		EXPECT_FALSE(Editor.IsSelected(Dummy));

		Editor.SelectFromList(SecondDoor, vOrder, false, true);
		EXPECT_FALSE(Editor.IsSelected(SecondDoor));
		Editor.SelectFromList(Player, vOrder, false, true);
		EXPECT_TRUE(Editor.IsSelected(Player));
		EXPECT_EQ(Editor.SelectionCount(), 3u);
		EXPECT_EQ(Editor.SingleSelection().m_Type, TEditor::NONE);

		auto Next = m_Scene;
		Editor.Remove(Next);
		Editor.Commit(m_Scene, std::move(Next));
		EXPECT_EQ(Editor.SelectionCount(), 0u);
		EXPECT_EQ(m_Scene.m_Player, STrainingPoint{});
		EXPECT_TRUE(m_Scene.m_vPlatforms.empty());
		ASSERT_EQ(m_Scene.m_vDoors.size(), 1u);
		EXPECT_EQ(m_Scene.m_vDoors.front().m_Id, 27);
		Editor.History(m_Scene, false);
		EXPECT_EQ(m_Scene, Original);

		Editor.SelectFromList(Platform, vOrder, false, false);
		Editor.SelectFromList(Player, vOrder, false, true);
		Editor.SelectFromList(FirstDoor, vOrder, true, true);
		EXPECT_EQ(Editor.SelectionCount(), 4u);
		EXPECT_TRUE(Editor.IsSelected(Dummy));
		EXPECT_TRUE(Editor.IsSelected(Platform));
		EXPECT_FALSE(Editor.IsSelected(SecondDoor));
	} // bestclient

	TEST_F(CTrainingMapTest, DraftDeletionAndStableIds)
	{
		CreateSource(false);
		AddObjects();
		const auto Original = m_Scene;
		CTrainingEditor Editor;
		auto Remove = [&](CTrainingEditor::SObject Object) {
			auto Next = m_Scene;
			Editor.Select(Object); // bestclient
			Editor.Remove(Next);
			Editor.Commit(m_Scene, std::move(Next));
		};
		Remove({CTrainingEditor::DOOR, 11});
		ASSERT_EQ(m_Scene.m_vDoors.size(), 1u);
		EXPECT_EQ(m_Scene.m_vDoors.front(), Original.m_vDoors.back());
		Remove({CTrainingEditor::DUMMY});
		EXPECT_TRUE(m_Scene.m_FinishBoth);
		EXPECT_NE(m_Map.Validate(m_Scene), nullptr);
		EXPECT_EQ(m_Map.Validate(m_Scene, nullptr, false), nullptr);
		Remove({CTrainingEditor::PLAYER});
		Remove({CTrainingEditor::FINISH});
		EXPECT_EQ(m_Map.Validate(m_Scene, nullptr, false), nullptr);
		EXPECT_NE(m_Map.Save(m_pStorage.get(), "Incomplete", m_Scene, false), nullptr);
		for(int I = 0; I < 4; ++I)
			Editor.History(m_Scene, false);
		EXPECT_EQ(m_Scene, Original);
		Editor.History(m_Scene, true);
		EXPECT_EQ(m_Scene.m_vDoors.front().m_Id, 27);
	}

	TEST_F(CTrainingMapTest, GesturePreviewAndUndo)
	{
		CreateSource(false);
		AddObjects();
		CTrainingEditor Editor;
		Editor.Begin(m_Scene, vec2(8.05f, 10.5f), false);
		auto Preview = m_Scene;
		Editor.Preview(Preview, {7, 10}, false);
		EXPECT_EQ(Preview.m_vPlatforms.front().m_Rect, (STrainingRect{7, 10, 5, 1}));
		EXPECT_EQ(m_Scene.m_vPlatforms.front().m_Rect.m_X, 8);
		Editor.Commit(m_Scene, Preview);
		Editor.Commit(m_Scene, Preview);
		EXPECT_EQ(Editor.m_vUndo.size(), 1u);
		Editor.History(m_Scene, false);
		EXPECT_EQ(m_Scene.m_vPlatforms.front().m_Rect.m_X, 8);
		Editor.Begin(m_Scene, vec2(3.5f, 6.5f), false);
		Preview = m_Scene;
		Editor.Preview(Preview, {4, 6}, false);
		ASSERT_TRUE(Preview.m_Dummy);
		EXPECT_TRUE(Preview.m_Dummy->m_Hold);
		EXPECT_TRUE(Preview.m_Dummy->m_Timed);
		EXPECT_EQ(Preview.m_Dummy->m_Seconds, 11);
		Editor.Commit(m_Scene, Preview);
		EXPECT_TRUE(Editor.m_vRedo.empty());
		Editor.Begin(m_Scene, vec2(1, 1), true);
		Editor.Preview(Preview, {4, 4}, true);
		EXPECT_NE(m_Map.Validate(Preview, nullptr, false), nullptr);
		EXPECT_EQ(m_Scene.m_Area.m_Width, WIDTH);
	}

	TEST_F(CTrainingMapTest, FreezePlatformAndAreaResize)
	{
		CreateSource(true, 1, true);
		m_Scene.m_vPlatforms.push_back({1, {6, 4, 2, 1}});
		m_Scene.m_vPlatforms.push_back({2, {9, 4, 1, 1}});
		m_Scene.m_vPlatforms.push_back({3, {7, 2, 1, 1}});
		std::vector<int> vNumbers;
		CTrainingFile File;
		ASSERT_EQ(m_Map.Prepare(m_pStorage.get(), m_Scene, File, vNumbers), nullptr);
		auto pMap = CreateMap();
		ASSERT_TRUE(pMap->Load(m_pStorage.get(), File.Path(), IStorage::TYPE_SAVE));
		auto *pLayer = static_cast<CMapItemLayerTilemap *>(pMap->FindItem(MAPITEMTYPE_LAYER, 0));
		ASSERT_NE(pLayer, nullptr);
		const auto *pTiles = static_cast<const CTile *>(pMap->GetData(pLayer->m_Data));
		ASSERT_NE(pTiles, nullptr);
		EXPECT_EQ(pTiles[4 * WIDTH + 6].m_Index, TILE_SOLID);
		EXPECT_EQ(pTiles[4 * WIDTH + 7].m_Index, TILE_SOLID);
		EXPECT_EQ(pTiles[4 * WIDTH + 9].m_Index, TILE_SOLID);
		EXPECT_EQ(pTiles[2 * WIDTH + 7].m_Index, TILE_SOLID);
		EXPECT_EQ(m_Map.GameTile(6, 4), TILE_FREEZE);
		const auto *pSwitch = static_cast<const CMapItemLayerTilemap *>(pMap->FindItem(MAPITEMTYPE_LAYER, 1));
		ASSERT_NE(pSwitch, nullptr);
		const auto *pSwitchTiles = static_cast<const CSwitchTile *>(pMap->GetData(pSwitch->m_Switch));
		ASSERT_NE(pSwitchTiles, nullptr);
		EXPECT_EQ(pSwitchTiles[2 * WIDTH + 7].m_Type, TILE_AIR);
		EXPECT_EQ(pSwitchTiles[2 * WIDTH + 7].m_Number, 2);
		EXPECT_EQ(pSwitchTiles[3 * WIDTH + 7].m_Type, TILE_SWITCHOPEN);
		const auto *pFront = static_cast<CMapItemLayerTilemap *>(pMap->FindItem(MAPITEMTYPE_LAYER, 2));
		ASSERT_NE(pFront, nullptr);
		const auto *pFrontTiles = static_cast<const CTile *>(pMap->GetData(pFront->m_Front));
		ASSERT_NE(pFrontTiles, nullptr);
		EXPECT_EQ(pFrontTiles[4 * WIDTH + 7].m_Index, TILE_AIR);
		EXPECT_EQ(pFrontTiles[4 * WIDTH + 8].m_Index, TILE_DEATH);
		EXPECT_EQ(pFrontTiles[4 * WIDTH + 9].m_Index, TILE_AIR);
		EXPECT_EQ(m_Map.FrontTile(7, 4), TILE_FREEZE);
		m_Scene.m_vPlatforms[0].m_Rect = {8, 4, 1, 1};
		EXPECT_NE(m_Map.Validate(m_Scene), nullptr);
		m_Scene.m_vPlatforms[0].m_Rect = {10, 6, 1, 1};
		EXPECT_NE(m_Map.Validate(m_Scene), nullptr);
		m_Scene.m_vPlatforms[0].m_Rect = {10, 5, 1, 1};
		EXPECT_NE(m_Map.Validate(m_Scene), nullptr);
		m_Scene.m_vPlatforms[0].m_Rect = {7, 3, 1, 1};
		EXPECT_NE(m_Map.Validate(m_Scene), nullptr);

		CTrainingEditor Editor;
		m_Scene.m_Area = {2, 2, 12, 8};
		Editor.Begin(m_Scene, vec2(14.1f, 6), true, 0.5f);
		Editor.Preview(m_Scene, {16, 6}, true);
		EXPECT_EQ(m_Scene.m_Area, (STrainingRect{2, 2, 14, 8}));
	}

	TEST_F(CTrainingMapTest, ImmediatePlayerRetry)
	{
		CreateSource(false);
		m_Scene.m_RetryOnFreeze = true;
		m_Scene.m_RetrySeconds = 0;
		ASSERT_EQ(m_Map.Save(m_pStorage.get(), "Bridge", m_Scene, false), nullptr);
		CTrainingMap Loaded;
		STrainingScene Scene;
		ASSERT_EQ(Loaded.Open(m_pStorage.get(), SAVED, IStorage::TYPE_SAVE, Scene), nullptr);
		EXPECT_TRUE(Scene.m_RetryOnFreeze);
		EXPECT_EQ(Scene.m_RetrySeconds, 0);
		Scene.m_RetrySeconds = -1;
		EXPECT_NE(Loaded.Validate(Scene), nullptr);
		Scene.m_RetrySeconds = 6;
		EXPECT_NE(Loaded.Validate(Scene), nullptr);
	}

	TEST_F(CTrainingMapTest, FirstAreaDragDoesNotResizeImplicitBounds)
	{
		CreateSource(false);
		CTrainingEditor Editor;
		auto Preview = m_Scene;
		Editor.Begin(Preview, vec2(0.1f, 3.5f), true, 0.28f, false);
		Editor.Preview(Preview, {9, 8}, true);
		EXPECT_EQ(Preview.m_Area, (STrainingRect{0, 3, 10, 6}));
		EXPECT_EQ(m_Scene.m_Area, (STrainingRect{0, 0, WIDTH, HEIGHT}));
	}

	TEST_F(CTrainingMapTest, DoorGesture)
	{
		CreateSource(true);
		CTrainingEditor Editor;
		Editor.m_Tool = CTrainingEditor::DOOR;
		Editor.Begin(m_Scene, vec2(11.5f, 3.5f), false);
		auto Preview = m_Scene;
		Editor.Preview(Preview, {11, 8}, false);
		EXPECT_TRUE(m_Scene.m_vDoors.empty());
		ASSERT_EQ(Preview.m_vDoors.size(), 1u);
		EXPECT_EQ(Preview.m_vDoors.front().m_Length, 5);
		EXPECT_FALSE(Preview.m_vDoors.front().m_Close);
		EXPECT_NE(m_Map.Validate(Preview), nullptr);
		Editor.m_Pending = Preview.m_vDoors.front();
		Editor.Begin(m_Scene, vec2(6.5f, 4.5f), false);
		Preview = m_Scene;
		Editor.Preview(Preview, {7, 4}, false);
		EXPECT_EQ(m_Map.Validate(Preview), nullptr);
		Editor.m_Pending.reset();
		Editor.Commit(m_Scene, Preview);
		Editor.Begin(m_Scene, vec2(11.5f, 8.5f), false);
		Editor.Preview(Preview, {11, 6}, false);
		EXPECT_EQ(Preview.m_vDoors.front().m_Length, 3);
		EXPECT_EQ(Preview.m_vDoors.front().m_Zone, m_Scene.m_vDoors.front().m_Zone);
		EXPECT_EQ(m_Map.GameTile(6, 4), TILE_FREEZE);
	}

	TEST_F(CTrainingMapTest, TemporaryPairLifetime)
	{
		CreateSource(false);
		std::string Map, Part;
		{
			CTrainingFile Working;
			std::vector<int> vSwitches;
			ASSERT_EQ(m_Map.Prepare(m_pStorage.get(), m_Scene, Working, vSwitches), nullptr);
			Map = Working.Path();
			Part = Map.substr(0, Map.size() - 4) + ".tmap";
			CTrainingMap Session;
			STrainingScene Description;
			ASSERT_EQ(Session.Open(m_pStorage.get(), Part.c_str(), IStorage::TYPE_SAVE, Description), nullptr);
			EXPECT_EQ(Description, m_Scene);
		}
		EXPECT_FALSE(m_pStorage->FileExists(Map.c_str(), IStorage::TYPE_SAVE));
		EXPECT_FALSE(m_pStorage->FileExists(Part.c_str(), IStorage::TYPE_SAVE));
		EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	}
}
