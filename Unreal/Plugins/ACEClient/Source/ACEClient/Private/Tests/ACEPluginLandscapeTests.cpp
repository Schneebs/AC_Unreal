#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACEPluginLandscape.h"
#include "Mods/ACEVTObjectClass.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginLandscapeTest,"ACE.Plugins.UCMMetaLandscape",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginLandscapeTest::RunTest(const FString&)
{
    FACEPosition Player;Player.CellId=0x7f7f0001;Player.Location.X=10;
    TMap<int32,FACEWorldObject> Items;
    auto Add=[&](int32 Id,int32 Template,float X)
    {
        FACEWorldObject O;O.Guid=Id;O.WeenieClassId=Template;O.bHasPosition=true;O.Position=Player;O.Position.Location.X=X;
        O.Name=TEXT("Landscape scenery");Items.Add(Id,O);
    };
    // Nonusable scenery beyond the 256-slot route projection remains in the world filter.
    for(int32 I=1;I<=305;++I)Add(I,1,200);
    Add(306,4242,15);Add(307,4242,15);Add(308,4242,10);Items[308].ContainerId=100;
    Add(309,4242,10);Items[309].Position.CellId=0x6f6f0100;
    Add(310,4242,10); // player must be excluded
    const auto Class=ACEVTObjectClass::Classify(Items[306]);
    TSharedPtr<FJsonObject> Result;FString Error;
    if(!ACEPluginLandscape::Find(Items,310,Player,TEXT("class"),uint32(Class),Result,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Complete scenery class scan skips self, pack contents and remote dungeon"),Result->GetArrayField(TEXT("rows")).Num(),307);
    if(!ACEPluginLandscape::Find(Items,310,Player,TEXT("nearest_wcid"),4242,Result,Error)){AddError(Error);return false;}
    const auto& Rows=Result->GetArrayField(TEXT("rows"));
    TestTrue(TEXT("Nearest WCID returns a single stable lowest-ID tie"),Rows.Num()==1&&Rows[0]->AsObject()->GetNumberField(TEXT("id"))==306);
    {
        auto Scene=Items;
        for(const int32 Id:{306,307,308,309,310})
        {
            Scene[Id].Name=TEXT("Wild Hare");
            Scene[Id].bHasServerPhysicsDescription=true;
        }
        Scene[307].bPhysicsDescriptionPending=true;
        ACEPluginLandscape::FWorld World{&Scene,310,Player};
        TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
        {
            Scene[306].Name=TEXT("Life Stone");Scene[306].Position.Location.X=75;
            auto Nearby=Scene[306];Nearby.Guid=311;Nearby.Name=TEXT("Life Stone Fragment");Nearby.Position.Location.X=11;Scene.Add(311,Nearby);
            Nearby.Guid=312;Nearby.Name=TEXT("Life Stone");Nearby.Position.Location.X=20;Scene.Add(312,Nearby);
            World.FindSpell=[](const FString& Name,bool Partial)->uint32{return Name==TEXT("Lifestone Tie")&&!Partial?93:0;};
            if(!ACEPluginLandscape::QueryCast(TEXT("cast_spell"),TEXT("Lifestone Tie"),false,Result,Error)){AddError(Error);return false;}
            TestEqual(TEXT("Cast resolves from complete spell service"),Result->GetNumberField(TEXT("id")),93.);
            if(!ACEPluginLandscape::QueryCast(TEXT("cast_target"),TEXT("life stone"),true,Result,Error)){AddError(Error);return false;}
            TestEqual(TEXT("Closest exact match wins over closer fragment"),Result->GetNumberField(TEXT("id")),312.);
            if(!ACEPluginLandscape::QueryCast(TEXT("cast_target"),TEXT("stone"),true,Result,Error)){AddError(Error);return false;}
            TestEqual(TEXT("No exact name chooses nearest partial"),Result->GetNumberField(TEXT("id")),311.);
            Scene.Remove(311);Scene.Remove(312);Scene[306]=Items[306];Scene[306].Name=TEXT("Wild Hare");Scene[306].bHasServerPhysicsDescription=true;
        }
        const double Deadline=FPlatformTime::Seconds()+1.;
        if(!TestTrue(TEXT("Landscape name regex scans eligible objects"),ACEPluginLandscape::QueryNames(TEXT("^Wild H.re$"),Deadline,Result,Error)))return false;
        const auto& Ids=Result->GetArrayField(TEXT("ids"));
        if(!TestTrue(TEXT("Regex excludes inventory, incomplete physics, player and remote interior"),Ids.Num()==1&&Ids[0]->AsNumber()==306))return false;
        Scene[306].MaterialType=6;
        auto CheckMaterial=[&](const TCHAR* Name,const TCHAR* Pattern){
            Scene[306].Name=Name;
            if(!ACEPluginLandscape::QueryNames(Pattern,FPlatformTime::Seconds()+1.,Result,Error))return false;
            const auto& Matched=Result->GetArrayField(TEXT("ids"));return Matched.Num()==1&&Matched[0]->AsNumber()==306;
        };
        TestTrue(TEXT("Retail UB prefixes a trimmed bare name"),CheckMaterial(TEXT("  Robe  "),TEXT("^Silk Robe$")));
        TestTrue(TEXT("Retail UB preserves a material already in the name"),CheckMaterial(TEXT("  Silk Robe  "),TEXT("^Silk Robe$")));
        TestTrue(TEXT("An embedded material is left in place"),CheckMaterial(TEXT("Robe of Silk"),TEXT("^Robe of Silk$")));
        TestTrue(TEXT("Material presence uses case-sensitive comparison"),CheckMaterial(TEXT("silk robe"),TEXT("^Silk silk robe$")));
        TestFalse(TEXT("Invalid landscape regex is reported"),ACEPluginLandscape::QueryNames(TEXT("("),Deadline,Result,Error));
        TestFalse(TEXT("Invalid regex includes its diagnostic"),Error.IsEmpty());Error.Reset();
    }
    // A UI-only row can have both a GUID and position before CreateObject's
    // complete PhysicsDesc. A pack item can have real physics and no position.
    Items[308].bHasServerPhysicsDescription=true;
    Items[308].bPhysicsDescriptionPending=true;
    ACEPluginLandscape::Find(Items,310,Player,TEXT("physics"),308,Result,Error);
    TestFalse(TEXT("Pending physics description does not validate object"),Result->GetBoolField(TEXT("valid")));
    Items[308].bPhysicsDescriptionPending=false;Items[308].bHasPosition=false;
    ACEPluginLandscape::Find(Items,310,Player,TEXT("physics"),308,Result,Error);
    TestTrue(TEXT("Complete physics on contained item remains valid"),Result->GetBoolField(TEXT("valid")));
    Items.Remove(308);ACEPluginLandscape::Find(Items,310,Player,TEXT("physics"),308,Result,Error);
    TestFalse(TEXT("Removed object invalidates old reference"),Result->GetBoolField(TEXT("valid")));
    {
        TMap<int32,FACEAppraisalInfo> Appraisals;
        auto& Known=Appraisals.Add(306);
        Known.bSuccess=true;
        Known.IntProperties.Add(42,77);
        Known.BoolProperties.Add(12,true);
        Known.StringProperties.Add(16,TEXT("Appraised monster"));
        const ACEPluginLandscape::FWorld World{&Items,310,Player,&Appraisals};
        TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
        if(!TestTrue(TEXT("Reads appraised landscape properties"),ACEPluginLandscape::Query(TEXT("properties"),306,Result,Error)))return false;
        TestEqual(TEXT("Integer quality comes from appraisal"),Result->GetObjectField(TEXT("int_properties"))->GetIntegerField(TEXT("42")),77);
        TestTrue(TEXT("Boolean quality comes from appraisal"),Result->GetObjectField(TEXT("bool_properties"))->GetBoolField(TEXT("12")));
        TestEqual(TEXT("String quality comes from appraisal"),Result->GetObjectField(TEXT("string_properties"))->GetStringField(TEXT("16")),FString(TEXT("Appraised monster")));
        {
            TMap<int32,double> Times;
            Times.Add(306,100.5);
            auto WithTimes=World;
            WithTimes.AppraisalTimes=&Times;
            TGuardValue<const ACEPluginLandscape::FWorld*> TimeReader(ACEPluginLandscape::Reader,&WithTimes);
            ACEPluginLandscape::Query(TEXT("appraisal"),306,Result,Error);
            TestTrue(TEXT("Successful assessment is available"),Result->GetBoolField(TEXT("identified")));
            TestEqual(TEXT("The request reports the receipt timestamp"),Result->GetNumberField(TEXT("received")),100.5);
            Known.bSuccess=false;
            ACEPluginLandscape::Query(TEXT("appraisal"),306,Result,Error);
            TestTrue(TEXT("A failed assessment leaves the object eligible to retry"),Result->GetBoolField(TEXT("exists")));
            TestFalse(TEXT("Failed assessment has no ID data"),Result->GetBoolField(TEXT("identified")));
            TestFalse(TEXT("Failed assessment has no receipt timestamp"),Result->HasField(TEXT("received")));
            Known.bSuccess=true;
            ACEPluginLandscape::Query(TEXT("appraisal"),308,Result,Error);
            TestFalse(TEXT("Released object cannot be assessed"),Result->GetBoolField(TEXT("exists")));
        }
        Known.bHasCreatureHealth=true;Known.Health=51;Known.MaxHealth=100;
        Known.bHasCreatureAttributes=true;Known.Stamina=24;Known.Mana=0;
        ACEPluginLandscape::Query(TEXT("vitals"),306,Result,Error);
        TestEqual(TEXT("Appraisal gives health fraction"),Result->GetNumberField(TEXT("fraction")),0.51);
        TestEqual(TEXT("A tracked zero mana value is preserved"),Result->GetIntegerField(TEXT("mana")),0);
        {
            auto WithSample=World;
            WithSample.LatestHealthFraction=[](int32)->TOptional<double>{return 0.25;};
            TGuardValue<const ACEPluginLandscape::FWorld*> SampleReader(ACEPluginLandscape::Reader,&WithSample);
            ACEPluginLandscape::Query(TEXT("vitals"),306,Result,Error);
            TestEqual(TEXT("Later health sample replaces the percentage"),Result->GetNumberField(TEXT("fraction")),0.25);
            TestEqual(TEXT("Health replies preserve the last appraised absolute health"),Result->GetIntegerField(TEXT("health")),51);
            ACEPluginLandscape::Query(TEXT("vitals"),308,Result,Error);
            TestTrue(TEXT("Released targets have no cached vitals"),Result->Values.IsEmpty());
        }
        ACEPluginLandscape::Query(TEXT("properties"),308,Result,Error);
        TestTrue(TEXT("Removed object has no qualities"),Result->Values.IsEmpty());
    }
    {
        TMap<int32,FACEWorldObject> Contents;
        auto AddContained=[&](int32 Id,int32 Parent,bool Pending)
        {
            FACEWorldObject Child;
            Child.Guid=Id;Child.ContainerId=Parent;
            Child.bHasServerPhysicsDescription=true;Child.bPhysicsDescriptionPending=Pending;
            Contents.Add(Id,Child);
        };
        const int32 Pack=int32(0x80000001u);
        AddContained(22,Pack,false);AddContained(21,Pack,false);
        AddContained(23,Pack,true);AddContained(24,22,false);
        if(!TestTrue(TEXT("Direct contained objects can be queried without world positions"),
            ACEPluginLandscape::Find(Contents,310,Player,TEXT("container"),uint32(Pack),Result,Error)))return false;
        const auto& Ids=Result->GetArrayField(TEXT("ids"));
        if(TestEqual(TEXT("Nested and pending objects are excluded"),Ids.Num(),2))
        {
            TestEqual(TEXT("First direct child"),Ids[0]->AsNumber(),21.);
            TestEqual(TEXT("Second direct child"),Ids[1]->AsNumber(),22.);
        }
    }
    FACEWorldObject& Target=Items[306];Target.bHasServerPhysicsDescription=true;
    auto Angle=[&](const TCHAR* Op){ACEPluginLandscape::Find(Items,310,Player,Op,306,Result,Error);return Result->GetNumberField(TEXT("value"));};
    for(int32 I=0;I<4;++I)
    {
        const double Expected=I*90.;
        const double Radians=FMath::DegreesToRadians(Expected);
        Target.Position=Player;
        Target.Position.RotationW=FMath::Cos(Radians/2);Target.Position.RotationXYZ=FVector(0,0,-FMath::Sin(Radians/2));
        Target.Position.Location.X+=10*FMath::Sin(Radians);Target.Position.Location.Y+=10*FMath::Cos(Radians);
        TestTrue(TEXT("Cardinal facing follows clockwise AC north"),FMath::Abs(FMath::FindDeltaAngleDegrees(Angle(TEXT("heading")),Expected))<.001);
        TestTrue(TEXT("Cardinal bearing uses raw AC east/north"),FMath::Abs(FMath::FindDeltaAngleDegrees(Angle(TEXT("heading_to")),Expected))<.001);
    }
    Player.Location.X=191;Target.Position=Player;Target.Position.CellId=0x807f0001;Target.Position.Location.X=1;
    TestEqual(TEXT("Crossing outdoor east border preserves bearing"),Angle(TEXT("heading_to")),90.);
    Target.Position.CellId=0x807f0101;TestEqual(TEXT("Remote dungeon cannot share outdoor coordinates"),Angle(TEXT("heading_to")),0.);
    Player.CellId=0x807f0102;Player.Location.X=11;Target.Position.Location.X=1;
    TestEqual(TEXT("Neighbor EnvCells in one dungeon use block coordinates"),Angle(TEXT("heading_to")),270.);
    Target.Position.CellId=0x807f0002;TestEqual(TEXT("Same-block building portal is comparable"),Angle(TEXT("heading_to")),270.);
    Player.CellId=0x7f7f0001;Player.Location.X=10;Target.Position=Player;
    TestEqual(TEXT("Identical horizontal point reproduces retail atan2 convention"),Angle(TEXT("heading_to")),90.);
    for(int32 I=311;I<=1100;++I)Add(I,1,100);
    TestFalse(TEXT("Oversize list is reported instead of silently truncated"),ACEPluginLandscape::Find(Items,310,Player,TEXT("class"),uint32(Class),Result,Error));
    return true;
}
#endif
