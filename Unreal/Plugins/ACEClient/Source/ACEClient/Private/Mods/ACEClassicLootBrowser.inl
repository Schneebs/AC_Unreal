TUniquePtr<ACEClassicLootStream::FReader> ClassicBrowser;
FString ClassicPath,ClassicOpenedPath,ClassicBrowserError;
int32 ClassicPageIndex=0;
TArray<FString> ClassicSummary,ClassicDetails;
int32 ClassicSelected=INDEX_NONE;
void ReadClassicPage(int32 RequestedPage)
{
    if(!ClassicBrowser||!ClassicBrowser->SeekPage(RequestedPage,ClassicBrowserError))return;
    ClassicSummary.Reset();ClassicDetails.Reset();ClassicSelected=INDEX_NONE;ClassicPageIndex=RequestedPage;
    const int32 First=RequestedPage*ACEClassicLootStream::FReader::PageSize;
    for(int32 I=First;I<ClassicBrowser->GetRuleCount() && I-First<ACEClassicLootStream::FReader::PageSize;++I)
    {
        ACEClassicLootStream::FRule Rule;
        if(!ClassicBrowser->ReadRule(Rule,ClassicBrowserError))break;
        const FString Amount=Rule.KeepCount.IsSet()?FString::Printf(TEXT(" (keep %d)"),Rule.KeepCount.GetValue()):FString();
        ClassicSummary.Add(FString::Printf(TEXT("%d. %s%s  |  priority %d, action %d%s, %d requirements"),
            Rule.Ordinal+1,Rule.Disabled?TEXT("[disabled] "):TEXT(""),*Rule.Label,Rule.Priority,Rule.Action,*Amount,Rule.Requirements.Num()));
        FString Details=Rule.Expression.IsEmpty()?FString():TEXT("Expression: ")+Rule.Expression.Left(512)+TEXT("\n");
        for(int32 K=0;K<Rule.Requirements.Num();++K)
        {
            const auto& Req=Rule.Requirements[K];
            if(Details.Len()>=4000){Details+=TEXT("Further requirements omitted from preview.");break;}
            FString Preview=Req.Body.Left(512).TrimEnd().Replace(TEXT("\r"),TEXT("")).Replace(TEXT("\n"),TEXT(" | "));
            if(Req.Body.Len()>512)Preview+=TEXT("�");
            Details+=FString::Printf(TEXT("%d. Type %d: %s\n"),K+1,Req.Type,*Preview);
        }
        ClassicDetails.Add(Details.IsEmpty()?TEXT("No requirements."):Details.TrimEnd());
    }
}
void OpenClassicBrowser(const FString& Path)
{
    if(!FPaths::GetExtension(Path).Equals(TEXT("utl"),ESearchCase::IgnoreCase))
    {ClassicBrowserError=TEXT("Choose a Classic .utl file.");Rebuild();return;}
    FString Error;auto Reader=ACEClassicLootStream::FReader::Open(Path,Error);
    if(!Reader){ClassicBrowserError=MoveTemp(Error);Rebuild();return;}
    ClassicOpenedPath=FPaths::ConvertRelativePathToFull(Path);ClassicPath=Path;ClassicBrowser=MoveTemp(Reader);ReadClassicPage(0);Rebuild();
}
void ClassicBrowserPanel()
{
    Heading(TEXT("Browse a Classic UTL"),TEXT("Read the original rules in file order, including disabled rules and signed Keep counts."));
    Add(SNew(SACEPluginEditableTextBox).Style(&FACEPluginStyle::Current()->Edit).Font(FACEPluginStyle::NativeFont("Regular",16))
        .HintText(FText::FromString(TEXT("Full path to a .utl file"))).Text(FText::FromString(ClassicPath))
        .OnTextCommitted_Lambda([this](const FText& V,ETextCommit::Type Commit){ClassicPath=V.ToString().TrimStartAndEnd();if(Commit==ETextCommit::OnEnter)OpenClassicBrowser(ClassicPath);}));
    Add(Button(TEXT("Open for browsing"),[this](){OpenClassicBrowser(ClassicPath);}));
    if(!ClassicBrowserError.IsEmpty())Add(Text(ClassicBrowserError,14,FLinearColor(1,.6f,.3f)));
    if(!ClassicBrowser)return;
    Add(Text(TEXT("Opened: ")+ClassicOpenedPath,13,Muted));
    Add(Button(TEXT("Use in UCM"),[this](){
        if(!CanLeaveLootRule())return;
        FString Error;
        if(!Host->UseClassicLootFile(ClassicOpenedPath,Error))ClassicBrowserError=MoveTemp(Error);
        else ClassicBrowserError.Reset();
        Rebuild();
    }));
    const int32 Count=ClassicBrowser->GetRuleCount();
    const int32 Pages=FMath::Max(1,int32((int64(Count)+ACEClassicLootStream::FReader::PageSize-1)/ACEClassicLootStream::FReader::PageSize));
    Add(Text(FString::Printf(TEXT("%d rules | Page %d of %d"),Count,ClassicPageIndex+1,Pages),15,Muted));
    auto Paging=SNew(SHorizontalBox);
    Paging->AddSlot().AutoWidth()[SNew(SBox).IsEnabled(ClassicPageIndex>0)[Button(TEXT("Previous page"),[this](){ReadClassicPage(ClassicPageIndex-1);Rebuild();})]];
    Paging->AddSlot().AutoWidth()[SNew(SBox).IsEnabled(ClassicPageIndex+1<Pages && ClassicBrowserError.IsEmpty())[Button(TEXT("Next page"),[this](){ReadClassicPage(ClassicPageIndex+1);Rebuild();})]];
    Paging->AddSlot().AutoWidth()[Button(TEXT("Close file"),[this](){ClassicBrowser.Reset();ClassicSummary.Reset();ClassicBrowserError.Reset();Rebuild();})];
    Add(Paging);
    for(int32 I=0;I<ClassicSummary.Num();++I)
    {
        Add(Button(ClassicSummary[I],[this,I](){ClassicSelected=ClassicSelected==I?INDEX_NONE:I;Rebuild();}));
        if(ClassicSelected==I)Add(Text(ClassicDetails[I],13,Muted));
    }
}
