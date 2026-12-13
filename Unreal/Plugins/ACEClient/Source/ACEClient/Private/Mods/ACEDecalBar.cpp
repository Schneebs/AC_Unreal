#include "Mods/ACEDecalBar.h"

#if PLATFORM_WINDOWS
#include "Dat/ACEDatTextureResolver.h"
#include "Engine/Texture2D.h"
#include "Misc/Base64.h"
#include "Mods/ACEPluginStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"

namespace ACEDecalBar
{
struct FEntry
{
    FString Title;
    uint32 DatId=0;
    TStrongObjectPtr<UTexture2D> Texture;
    FSlateBrush Bitmap;
};

bool Apply(const FString& Line,TMap<int32,TSharedPtr<FEntry>>& Entries)
{
    TArray<FString> Fields;
    Line.ParseIntoArray(Fields,TEXT("\t"),false);
    int32 Id=0;
    if(Fields.Num()<2 || !LexTryParseString(Id,*Fields[1]) || Id==0 || Id==MIN_int32)return false;
    if(Fields[0]==TEXT("UNBAR") && Fields.Num()==2)return Entries.Remove(Id)!=0;
    if(Fields[0]!=TEXT("BAR") || Fields.Num()!=4 || Fields[2].Len()>1024 || (!Entries.Contains(Id)&&Entries.Num()>=128))return false;
    auto Entry=MakeShared<FEntry>();
    if(!FBase64::Decode(Fields[2],Entry->Title) || Entry->Title.IsEmpty() || Entry->Title.Len()>160)return false;
    const FString& Art=Fields[3];
    if(Art.StartsWith(TEXT("@")))
    {
        TArray<uint8> Raw;
        if(Art.Len()!=5465 || !FBase64::Decode(Art.Mid(1),Raw) || Raw.Num()!=32*32*4)return false;
        TArray<FColor> Pixels;
        Pixels.SetNumUninitialized(32*32);
        FMemory::Memcpy(Pixels.GetData(),Raw.GetData(),Raw.Num());
        Entry->Texture.Reset(FACEDatTextureResolver::CreateTransientRgbaUi(32,32,Pixels));
        Entry->Bitmap.SetResourceObject(Entry->Texture.Get());
        Entry->Bitmap.ImageSize=FVector2D(32,32);
    }
    else if(Art!=TEXT("-"))
    {
        uint32 Did=0;
        if(!LexTryParseString(Did,*Art) || !Did)return false;
        if(Did<=0xffff)Did|=0x06000000;
        if((Did>>24)==6)Entry->DatId=Did;
    }
    Entries.Add(Id,Entry);
    return true;
}

void Append(SStackBox& Buttons,const FString& PluginId,const TMap<int32,TSharedPtr<FEntry>>& Entries,TFunction<void(int32)> Open)
{
    const auto Style=FACEPluginStyle::Current();
    TArray<int32> Ids;
    Entries.GetKeys(Ids);
    Ids.Sort();
    for(int32 View:Ids)
    {
        const auto Entry=Entries[View];
        const FSlateBrush* Brush=Entry->Texture.IsValid()?&Entry->Bitmap:Entry->DatId?Style->Image(Entry->DatId):nullptr;
        TSharedRef<SWidget> Icon=Brush&&Brush->GetResourceObject()?
            StaticCastSharedRef<SWidget>(SNew(SImage).Image(Brush)):
            StaticCastSharedRef<SWidget>(SNew(SACEPluginText).Text(FText::FromString(Entry->Title.Left(2))).Font(FACEPluginStyle::NativeFont("Regular",12)));
        Buttons.AddSlot().AutoSize().Padding(FACEPluginStyle::BarGutter)
            [SNew(SBox).WidthOverride(FACEPluginStyle::BarButtonSize).HeightOverride(FACEPluginStyle::BarButtonSize)
            [SNew(SACEPluginButton).ButtonStyle(&Style->DockButton).IsFocusable(false).ContentPadding(FMargin(FACEPluginStyle::IconButtonPadding))
                .Tag(FName(*(TEXT("DecalBar.")+PluginId+TEXT(".")+FString::FromInt(View))))
                .ToolTip(FACEPluginStyle::Tooltip(FText::FromString(Entry->Title)))
                // Keep the bitmap and its texture alive until Slate drops this button.
                .OnClicked_Lambda([Open,View,Entry,Style]{Open(View);return FReply::Handled();})[FACEPluginStyle::BarArtwork(Icon)]]];
    }
}
}
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalBarTest,"ACE.Plugins.Decal.Toolbar",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalBarTest::RunTest(const FString&)
{
    using namespace ACEDecalBar;
    TMap<int32,TSharedPtr<FEntry>> Entries;
    TestTrue(TEXT("Parse original GoArrow view"),Apply(TEXT("BAR\t1\tR29BcnJvdw==\t8064"),Entries));
    if(!Entries.Contains(1))return false;
    TestEqual(TEXT("Portal DAT artwork"),Entries[1]->DatId,0x06001F80u);
    TArray<uint8> Rgba;
    Rgba.Init(0x7f,32*32*4);
    TestTrue(TEXT("Accept original bitmap format and allocate texture"),Apply(TEXT("BAR\t-1\tSHVk\t@")+FBase64::Encode(Rgba),Entries) && Entries[-1]->Texture.IsValid());
    TestFalse(TEXT("Reject truncated pixel data"),Apply(TEXT("BAR\t-1\tSHVk\t@AAAA"),Entries));
    auto Buttons=SNew(SStackBox);
    TArray<int32> Clicked;
    Append(*Buttons,TEXT("fixture"),Entries,[&Clicked](int32 View){Clicked.Add(View);});
    if(!TestEqual(TEXT("Game bar has a button per published entry"),Buttons->NumSlots(),2))return false;
    Buttons->SlatePrepass(1.f);
    for(int32 Index=0;Index<Buttons->NumSlots();++Index)
    {
        const auto Box=Buttons->GetChildren()->GetChildAt(Index);
        auto Button=StaticCastSharedRef<SButton>(Box->GetChildren()->GetChildAt(0));
        TestEqual(TEXT("Decal artwork uses the legacy bar size"),FVector2D(Button->GetContent()->GetDesiredSize()),FVector2D(16,16));
        TestEqual(TEXT("Decal button fits its compact cell"),FVector2D(Button->GetDesiredSize()),FVector2D(20,20));
        Button->SimulateClick();
    }
    TestTrue(TEXT("Game bar dispatches the authored HUD and view ids"),Clicked==TArray<int32>({-1,1}));
    TestTrue(TEXT("Drop a single HUD button"),Apply(TEXT("UNBAR\t-1"),Entries) && Entries.Num()==1 && Entries.Contains(1));
    if(FParse::Param(FCommandLine::Get(),TEXT("TestDecalOriginalBars")))
    {
        const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../TestOutput/Decal"));
        TArray<FString> Records,Replies;
        if(!TestTrue(TEXT("Read original DLL toolbar registrations"),FFileHelper::LoadFileToStringArray(Records,*(Root/TEXT("registered-bars.txt"))))||
            !TestTrue(TEXT("Exercise at least one original"),Records.Num()>0))return false;
        for(const FString& Record:Records)
        {
            FString Plugin,Line;
            Entries.Reset();
            if(!Record.Split(TEXT("\t"),&Plugin,&Line)||!TestTrue(Plugin,Apply(Line,Entries)))return false;
            auto ActualButtons=SNew(SStackBox);
            Append(*ActualButtons,Plugin,Entries,[&Replies,Plugin](int32 View){Replies.Add(Plugin+FString::Printf(TEXT("\tOPEN\t%d"),View));});
            if(!TestEqual(Plugin+TEXT(" has an original view button"),ActualButtons->NumSlots(),1))return false;
            const auto Box=ActualButtons->GetChildren()->GetChildAt(0);
            StaticCastSharedRef<SButton>(Box->GetChildren()->GetChildAt(0))->SimulateClick();
        }
        TestTrue(TEXT("Save original view clicks"),FFileHelper::SaveStringArrayToFile(Replies,*(Root/TEXT("registered-clicks.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
    }
    return true;
}
#endif
#endif
