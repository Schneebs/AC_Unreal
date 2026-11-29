#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "../Mods/ACEWaypointCacheMarkers.h"
#include "Serialization/JsonReader.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Mods/ACEWaypointAtlas.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEWaypointCachedMarkersTest,"ACE.Plugins.Waypoint.CachedDungeonMarkers",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEWaypointCachedMarkersTest::RunTest(const FString&)
{
    using namespace ACEWaypointCacheMarkers;
    const auto Plugin=IPluginManager::Get().FindPlugin(TEXT("ACEClient"));
    FString Atlas,AtlasError;ACEWaypointAtlas::FImportResult Parsed;
    if(!TestTrue(TEXT("Bundled atlas is packaged"),Plugin && FFileHelper::LoadFileToString(Atlas,*(Plugin->GetBaseDir()/TEXT("ClientMods/waypoint/locations.xml")))))return false;
    if(!TestTrue(TEXT("Bundled atlas parses with routing"),ACEWaypointAtlas::ParseLocations(Atlas,Parsed,AtlasError) && Parsed.Locations.Num()>5000))return false;
    const FString Fixture=TEXT(R"json({"value":{"weenies":[null,{"id":1879076864,"wcid":42830,"pos":{"objcell_id":459018,"frame":{"origin":{"x":3.99279,"y":-60.0,"z":-0.063},"angles":{"w":0.707107,"x":0.0,"y":0.0,"z":0.707107}}}},{"id":1879076864,"wcid":42830,"pos":{"objcell_id":459018,"frame":{"origin":{"x":3.99279,"y":-60.0,"z":-0.063},"angles":{"w":0.707107,"x":0.0,"y":0.0,"z":0.707107}}}}]},"templates":{"42830":{"weenieType":7,"stringStats":[{"key":1,"value":"Al-Jalima Portal"},{"key":16,"value":"This portal goes to Al-Jalima, the Gharu'ndim settlement located between the prominent cities of Zaikhal and Samsur. This is a good town for characters over level 20."}],"intStats":[{"key":1,"value":65536},{"key":16,"value":32},{"key":93,"value":3084},{"key":111,"value":1},{"key":133,"value":4}]}}})json");
    TSharedPtr<FJsonObject> Cache;
    if(!TestTrue(TEXT("Recorded landblock and template parse"),FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Fixture),Cache)))return false;
    TSet<uint32> Seen;TArray<FMarker> Result;
    Append(Cache,0x00070000u,Seen,Result);
    if(!TestEqual(TEXT("Recorded portal appears once"),Result.Num(),1))return false;
    TestEqual(TEXT("Portal matches recorded name"),Result[0].Name,FString(TEXT("Al-Jalima Portal")));
    TestTrue(TEXT("Portal coordinates preserved"),FMath::IsNearlyEqual(double(Result[0].Position.Location.X),3.99279,0.0001));
    Append(Cache,0x00070000u,Seen,Result);
    TestEqual(TEXT("Live/previously emitted GUID suppresses duplicates"),Result.Num(),1);
    Seen.Reset();Result.Reset();Append(Cache,0x00010000u,Seen,Result);
    TestTrue(TEXT("Wrong landblock excluded"),Result.IsEmpty());
    const auto Template=Cache->GetObjectField(TEXT("templates"))->GetObjectField(TEXT("42830"));
    TestTrue(TEXT("House portals are portals"),TemplateGroup(59,*Template)==EGroup::Portal);
    TestTrue(TEXT("Vendor, door, chest types"),TemplateGroup(12,*Template)==EGroup::Npc && TemplateGroup(19,*Template)==EGroup::Door && TemplateGroup(20,*Template)==EGroup::Container);
    TestTrue(TEXT("Ordinary creatures hidden"),TemplateGroup(10,*Template)==EGroup::Skip);
    auto Stat=MakeShared<FJsonObject>();Stat->SetNumberField(TEXT("key"),95);Stat->SetNumberField(TEXT("value"),8);
    Template->SetArrayField(TEXT("intStats"),{MakeShared<FJsonValueObject>(Stat)});
    TestTrue(TEXT("Retail tolerance value identifies NPCs"),TemplateGroup(10,*Template)==EGroup::Npc);
    return true;
}
#endif
