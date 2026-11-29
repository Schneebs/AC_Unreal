#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACEDatSubsystem.h"
#include "ACESession.h"
#include "ACESpellFormula.h"
#include "Engine/GameInstance.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACERetailSpellLevelTest,"ACE.RetailParity.SpellFormulaLevels",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACERetailSpellLevelTest::RunTest(const FString&)
{
    const TArray<uint32> Formula={6,63,10,64,20,30,65,40};
    TestTrue(TEXT("Unknown formula versions preserve server DAT ingredients"),ACESpellFormula::Customize(Formula,0,TEXT("test"))==Formula);
    for(uint32 Version:{1u,2u,3u})
    {
        const auto Customized=ACESpellFormula::Customize(Formula,Version,TEXT("test"));
        TestEqual(TEXT("Customization preserves ingredient count"),Customized.Num(),Formula.Num());
        for(int Index:{0,2,4,5,7})TestEqual(TEXT("Account formula preserves non-taper components"),Customized[Index],Formula[Index]);
        for(int Index:Version==1?TArray<int>{1,3,6}:TArray<int>{3,6})
            TestTrue(TEXT("Customized taper is an authored colored taper"),Customized[Index]>=63&&Customized[Index]<=74);
    }
    TestTrue(TEXT("Focus level six replaces herbs with four prismatic tapers"),
        ACESpellFormula::WithFocus(Formula)==TArray<uint32>({6,188,188,188,188}));
    TestTrue(TEXT("Level eight focus retains both scarab and chorizite"),
        ACESpellFormula::WithFocus({193,111,10,20})==TArray<uint32>({193,111,188,188,188,188}));
    TestTrue(TEXT("Focus keeps multiple scarabs and uses the most powerful, not the first"),
        ACESpellFormula::WithFocus({110,112,10,20})==TArray<uint32>({110,112,188,188,188,188}));
    TestTrue(TEXT("Chorizite alone must not invent taper requirements"),
        ACESpellFormula::WithFocus({111,10,20})==TArray<uint32>({111}));
    const uint32 Scarabs[]={1,2,3,4,5,6,110,112,192,193};
    const int32 Tapers[]={1,2,3,3,4,4,3,4,4,4};
    for(int32 I=0;I<UE_ARRAY_COUNT(Scarabs);++I)
        TestEqual(TEXT("Retail taper counts cover all ten power components"),
            ACESpellFormula::WithFocus({Scarabs[I],10,20}).Num(),1+Tapers[I]);
    auto* Dat=NewObject<UACEDatSubsystem>(NewObject<UGameInstance>());
    Dat->bSpellTableLoaded=true;
    // All power-component results from retail MagicSystem, including the two
    // extra component variants mapped into levels six and seven. Difficulty
    // must not determine membership: special spells can have unrelated power.
    const uint32 ExpectedLevels[]={0,1,2,3,4,5,6,6,7,7,8};
    for(uint32 PowerLevel=0;PowerLevel<UE_ARRAY_COUNT(ExpectedLevels);++PowerLevel)
    {
        auto& Entry=Dat->SpellInfoCache.Add(PowerLevel+1);
        Entry.School=1+PowerLevel%5;Entry.IconPowerLevel=PowerLevel;
        for(uint32 Difficulty:{0u,50u,150u,400u,1000u})
        {
            Entry.Power=Difficulty;
            uint32 School=99,Level=99;
            TestTrue(TEXT("Cached spell exposes filter metadata"),Dat->TryGetSpellSchoolAndLevel(PowerLevel+1,School,Level));
            TestEqual(TEXT("Retail school identifiers are preserved"),School,Entry.School);
            TestEqual(TEXT("Book level follows the formula even when difficulty disagrees"),Level,ExpectedLevels[PowerLevel]);
        }
    }
    auto AddComparable=[Dat](uint32 Id,uint32 First,uint32 Flags,uint32 Type,uint32 Target)
    {
        auto& Entry=Dat->SpellInfoCache.Add(Id);
        Entry.Category=17;Entry.School=1;Entry.Formula={First};Entry.Bitfield=Flags;
        Entry.MetaSpellType=Type;Entry.NonComponentTargetType=Target;
    };
    AddComparable(100,193,0,1,7);AddComparable(101,1,2,1,7);
    AddComparable(102,110,0x4080,1,7);AddComparable(103,6,0,1,7);
    AddComparable(104,112,0,1,8);AddComparable(105,1,4,1,7);
    AddComparable(106,1,0,6,7);AddComparable(107,193,0,6,7);
    const TArray<uint32> Comparable={101,102,103,100};
    TestTrue(TEXT("Retail families group masked PK/fast/research flags and order equal-tier spells by original DAT order"),Dat->GetComparableSpells(100)==Comparable);
    TestTrue(TEXT("A second family member reuses identical order"),Dat->GetComparableSpells(102)==Comparable);
    TestTrue(TEXT("Portal spells remain individual destinations"),Dat->GetComparableSpells(106)==TArray<uint32>({106}));
    TestTrue(TEXT("Unknown spell has no comparables"),Dat->GetComparableSpells(999).IsEmpty());
    for(uint32 Missing:{0u,999u})
    {
        uint32 School=99,Level=99;
        TestFalse(TEXT("Missing spell cannot masquerade as level one"),Dat->TryGetSpellSchoolAndLevel(Missing,School,Level));
        TestTrue(TEXT("Missing metadata clears both filter values"),School==0 && Level==0);
    }
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACESpellDataRevisionTest,"ACE.Network.SpellDataRevision",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACESpellDataRevisionTest::RunTest(const FString&)
{
    FACESession Session;Session.State=EACESessionState::InWorld;
    int32 LearnedCount=0, LastLearned=0;
    Session.OnSpellLearned.AddLambda([&](int32 Id)
    {
        ++LearnedCount; LastLearned=Id;
        TestTrue(TEXT("Learn notification follows the spellbook insertion"),Session.GetKnownSpells().Contains(Id));
    });
    auto Deliver=[&](int32 Id,bool Remove=false)
    {
        FACEBinaryWriter W;W.WriteUInt16(Id);W.WriteUInt16(0);
        FACEBinaryReader R(W.GetData());
        if(Remove)Session.HandleMagicRemoveSpell(R);else Session.HandleMagicUpdateSpell(R);
    };
    uint64 Before=Session.GetSpellDataRevision();Deliver(27);
    TestTrue(TEXT("Learning a spell invalidates an open book"),Session.GetSpellDataRevision()>Before && Session.GetKnownSpells().Contains(27));
    TestEqual(TEXT("Learning reports the exact new spell"),LastLearned,27);
    Before=Session.GetSpellDataRevision();Deliver(27);Deliver(0);Deliver(999,true);
    TestEqual(TEXT("Duplicate and empty updates avoid redundant rebuilds"),Session.GetSpellDataRevision(),Before);
    TestEqual(TEXT("Duplicate and empty updates do not reopen the spellbook"),LearnedCount,1);
    Deliver(27,true);
    TestTrue(TEXT("Forgetting a spell invalidates an open book"),Session.GetSpellDataRevision()>Before && Session.GetKnownSpells().IsEmpty());
    Before=Session.GetSpellDataRevision();Session.SendAddSpellToBar(27,0,0);
    TestTrue(TEXT("Hotbar edits from another surface invalidate native book"),Session.GetSpellDataRevision()>Before && Session.GetSpellBar(0).Contains(27));
    Before=Session.GetSpellDataRevision();Session.SendRemoveSpellFromBar(27,0);
    TestTrue(TEXT("Hotbar removal invalidates native book"),Session.GetSpellDataRevision()>Before && !Session.GetSpellBar(0).Contains(27));
    Before=Session.GetSpellDataRevision();Session.SetActiveSpellBar(1);
    TestTrue(TEXT("Changing active bank invalidates native book"),Session.GetSpellDataRevision()>Before);
    Before=Session.GetSpellDataRevision();Session.SetActiveSpellBar(1);
    TestEqual(TEXT("Unchanged bank does not invalidate native book"),Session.GetSpellDataRevision(),Before);
    Session.ClearWorldState();
    TestTrue(TEXT("World reset invalidates all spell views"),Session.GetSpellDataRevision()>Before && Session.GetSpellBar(0).IsEmpty());
    Session.State=EACESessionState::EnteringWorld; Deliver(28);
    TestEqual(TEXT("Login population never opens the spellbook"),LearnedCount,1);
    Session.State=EACESessionState::InWorld;
    FACEBinaryWriter Truncated; Truncated.WriteUInt16(29); FACEBinaryReader R(Truncated.GetData()); Session.HandleMagicUpdateSpell(R);
    TestEqual(TEXT("Truncated updates cannot select a spell"),LearnedCount,1);
    return !HasAnyErrors();
}
#endif
