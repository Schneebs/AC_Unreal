FString LegacyPath,LegacyName,LegacyFolder,ImportLog;
TArray<FString> ImportQueue;
TSharedPtr<FJsonObject> ImportPreviousProfile,ImportPreviousLinks;
int32 ImportTotal=0,ImportSucceeded=0;
// Bulk import runs on the game thread between frames. Spend at most this long
// per frame (always at least one file) so the game keeps running.
static constexpr double ImportFrameBudgetSeconds=0.008;
double ImportStartSeconds=0,ImportSlowestMs=0;
FString ImportCurrentFile,ImportSlowestFile;
void LogImport(const FString& Message)
{
    ImportLog+=(ImportLog.IsEmpty()?TEXT(""):TEXT("\n"))+Message.Left(2000);
    if(ImportLog.Len()>16000)ImportLog=ImportLog.Right(16000);
}
static FString ImportDuration(double Seconds)
{
    const int32 S=FMath::Max(0,FMath::RoundToInt(Seconds));
    return S>=60?FString::Printf(TEXT("%dm %02ds"),S/60,S%60):FString::Printf(TEXT("%ds"),S);
}
float ImportFraction()const{return ImportTotal>0?float(ImportTotal-ImportQueue.Num())/ImportTotal:0.f;}
FString ImportProgressText()const
{
    const int32 Done=ImportTotal-ImportQueue.Num();const double Elapsed=FPlatformTime::Seconds()-ImportStartSeconds;
    FString Text=FString::Printf(TEXT("Importing %d of %d (%.0f%%): %d imported, %d failed. Elapsed %s"),
        Done,ImportTotal,ImportFraction()*100.f,ImportSucceeded,Done-ImportSucceeded,*ImportDuration(Elapsed));
    if(Done>0&&ImportQueue.Num())Text+=TEXT(", about ")+ImportDuration(Elapsed/Done*ImportQueue.Num())+TEXT(" left");
    if(!ImportCurrentFile.IsEmpty())Text+=TEXT("\nLast file: ")+ImportCurrentFile;
    return Text+TEXT("\nThe game keeps running. Keep this window open; the import pauses while it is hidden.");
}
// Large batches ask first. Measured on a 3,985-file folder: about 0.25 s per file.
static constexpr int32 ImportConfirmAbove=200;
static constexpr double ImportSecondsPerFile=0.25;
FString ConfirmImportExtension,ConfirmImportFolder;int32 ConfirmImportCount=0;
FString ImportConfirmText()const
{
    const int32 Minutes=FMath::Max(1,FMath::CeilToInt(ConfirmImportCount*ImportSecondsPerFile/60.0));
    return FString::Printf(TEXT("Import %s files from %s?\nThis takes about %d minutes. UCM stays stopped until it finishes. You can keep playing, but expect short pauses on large metas. Keep this window open; you can cancel at any time."),
        *FText::AsNumber(ConfirmImportCount).ToString(),*ConfirmImportFolder,Minutes);
}
// ConfirmedCount: how many files the user agreed to import from this folder.
void BeginImport(const FString& Extension=FString(),int32 ConfirmedCount=0)
{
    ConfirmImportCount=0;
    if(ImportQueue.Num()||!CanLeaveLootRule())return;
    if(!Host->SetProfileFolder(LegacyFolder))return;
    RefreshLibrary();
    for(const TCHAR* Ext:{TEXT("usd"),TEXT("utl"),TEXT("nav"),TEXT("met")})
        if(Extension.IsEmpty()||Extension==Ext)ImportQueue.Append(LibraryFiles.FindRef(Ext));
    ImportTotal=ImportQueue.Num();ImportSucceeded=0;
    if(!ImportTotal){LogImport(TEXT("No supported files found in the import folder."));return;}
    if(ImportTotal>ImportConfirmAbove&&ImportTotal>ConfirmedCount)
    {ConfirmImportExtension=Extension;ConfirmImportFolder=LegacyFolder;ConfirmImportCount=ImportTotal;ImportQueue.Empty();ImportTotal=0;return;}
    Host->ClearPreparedImports();
    ImportPreviousProfile=ACEUCMProfiles::Copy(P());ImportPreviousLinks=ACEUCMProfiles::Copy(Plugin->ProfileLinks);
    ImportStartSeconds=FPlatformTime::Seconds();ImportSlowestMs=0;ImportCurrentFile.Empty();ImportSlowestFile.Empty();
    Host->Stop(Plugin->Id);LogImport(FString::Printf(TEXT("Importing %d files from %s..."),ImportTotal,*Host->GetProfileFolder()));
    UE_LOG(LogTemp,Display,TEXT("UCM import: started %d files from %s"),ImportTotal,*Host->GetProfileFolder());
}
// Starts the batch the prompt described. A changed folder, or more files
// than shown, asks again.
void ConfirmImport()
{
    const bool bSameFolder=LegacyFolder==ConfirmImportFolder;const int32 Count=ConfirmImportCount;
    BeginImport(ConfirmImportExtension,bSameFolder?Count:0);
}
// Upcoming files are converted on worker threads; this many are kept ready.
static constexpr int32 ImportLookahead=8;
// Puts back the selection the batch began with. Bulk imports never change it
// on disk, so this only refreshes the running profile once.
void RestoreImportSelection()
{
    const FString Notice=Host->Notice;Host->ClearPreparedImports();
    if(ImportPreviousProfile&&ImportPreviousLinks&&ACEUCMProfiles::SaveSelection(Host->UserDirectory(),ImportPreviousProfile,ImportPreviousLinks,Host->Notice))
        Host->LoadProfile(Plugin->Id,ACEUCMProfiles::ActiveName());
    else if(ImportPreviousProfile)LogImport(Host->Notice);
    Host->Notice=Notice;ImportPreviousProfile.Reset();ImportPreviousLinks.Reset();RenderedProfile=P();
}
void CancelImport()
{
    ImportQueue.Empty();RestoreImportSelection();ResetProfileEditors();ImportCurrentFile.Empty();
    LogImport(TEXT("Import cancelled. Completed imports are available."));Rebuild();
}
void ProcessImport()
{
    // List the import folder once for this frame, not once per name lookup.
    ACEVTProfile::FFolderListingScope Listing;
    TGuardValue<bool> Bulk(Host->bBulkImport,true);
    const double FrameStart=FPlatformTime::Seconds();const FString Folder=Host->GetProfileFolder();
    bool bImported=false;
    while(ImportQueue.Num()&&FPlatformTime::Seconds()-FrameStart<ImportFrameBudgetSeconds)
    {
        // Keep the window full as the queue advances, so no file is ever
        // converted on the game thread.
        for(int32 I=0;I<FMath::Min(ImportLookahead,ImportQueue.Num());++I)Host->PrepareImportConversion(Folder/ImportQueue[I]);
        if(!Host->IsImportConversionReady(Folder/ImportQueue[0]))break;
        const FString File=ImportQueue[0];ImportQueue.RemoveAt(0);ImportCurrentFile=File;bImported=true;
        // Every file starts from the selection the batch began with, as if
        // imported on its own, without reloading the profile from disk.
        Plugin->Profile=ACEUCMProfiles::Copy(ImportPreviousProfile);Plugin->ProfileLinks=ACEUCMProfiles::Copy(ImportPreviousLinks);
        const double FileStart=FPlatformTime::Seconds();
        const bool Success=Host->SelectProfileFile(File);if(Success)++ImportSucceeded;
        Host->DiscardPreparedImport(Folder/File); // Reused or rejected files never take their result.
        const double Ms=(FPlatformTime::Seconds()-FileStart)*1000.0;
        if(Ms>ImportSlowestMs){ImportSlowestMs=Ms;ImportSlowestFile=File;}
        const int32 Done=ImportTotal-ImportQueue.Num();
        LogImport(FString::Printf(TEXT("%d/%d %s: "),Done,ImportTotal,*File)+Host->Notice);
        UE_LOG(LogTemp,Display,TEXT("UCM import %d/%d %s: %s in %.0f ms"),Done,ImportTotal,*File,Success?TEXT("ok"):TEXT("failed"),Ms);
        if(!Success)UE_LOG(LogTemp,Warning,TEXT("UCM import %s: %s"),*File,*Host->Notice.Left(500));
    }
    // Bulk imports edit the running profile in place. Between frames it must be
    // the selection again, so a hidden window or a Start mid-batch runs that.
    if(bImported&&ImportQueue.Num())
    {Plugin->Profile=ACEUCMProfiles::Copy(ImportPreviousProfile);Plugin->ProfileLinks=ACEUCMProfiles::Copy(ImportPreviousLinks);RenderedProfile=P();}
    if(ImportQueue.IsEmpty())
    {
        RestoreImportSelection();ResetProfileEditors();
        const double Elapsed=FPlatformTime::Seconds()-ImportStartSeconds;
        LogImport(FString::Printf(TEXT("Finished %d files in %s: %d imported or already available, %d failed. Choose profiles in Overview."),
            ImportTotal,*ImportDuration(Elapsed),ImportSucceeded,ImportTotal-ImportSucceeded));
        UE_LOG(LogTemp,Display,TEXT("UCM import: finished %d files in %.1f s, %d ok, %d failed; slowest %s %.0f ms"),
            ImportTotal,Elapsed,ImportSucceeded,ImportTotal-ImportSucceeded,*ImportSlowestFile,ImportSlowestMs);
        ImportCurrentFile.Empty();Rebuild();
    }
}
FString ImportExtension=TEXT("utl");
TMap<FString,TArray<FString>> LibraryFiles;
void RefreshLibrary(){for(const TCHAR* Ext:{TEXT("nav"),TEXT("met"),TEXT("utl"),TEXT("usd")})LibraryFiles.Add(Ext,Host->GetProfileFiles(Ext));}
void ImportHome()
{
    Heading(TEXT("Import"),TEXT("Choose a vTank file to create reusable profiles. Meta imports include referenced files and embedded routes. Keep dependency files together in the import folder."));
    Add(Host->MakeLegacyCommandControl(true));
    const FString Detected=ACEDecalInstallation::Detect().TankProfiles;
    if(!Detected.IsEmpty()&&!FPaths::IsSamePath(Detected,Host->GetProfileFolder()))
        Add(Button(TEXT("Use detected vTank folder"),[this,Detected]{
            if(Host->SetProfileFolder(Detected)){LegacyFolder=Detected;RefreshLibrary();Rebuild();}
        }));
    Add(SNew(SBox).IsEnabled_Lambda([this](){return ImportQueue.IsEmpty();})[Button(TEXT("Import all files"),[this](){BeginImport();})]);
    Add(Text(Host->GetProfileFolder(),14,Muted));
    for(const auto& Entry:TArray<TPair<FString,FString>>{
        {TEXT("utl"),TEXT("Import vTank Loot Profile (*.utl)")},{TEXT("nav"),TEXT("Import vTank Route (*.nav)")},
        {TEXT("met"),TEXT("Import vTank Meta (*.met)")},{TEXT("usd"),TEXT("Import vTank Character Settings (*.usd)")}})
        Add(Button(Entry.Value,[this,Ext=Entry.Key](){ImportExtension=Ext;RefreshLibrary();Page=TEXT("Import vTank");Rebuild();}));
    Add(Button(TEXT("Compatibility preview / reports"),[this](){Page=TEXT("Import tools");Rebuild();}));
}
void SectionImportPanel()
{
    Add(Button(TEXT("Back to Import"),[this](){Page=TEXT("Import");Rebuild();}));
    Heading(TEXT("Import vTank file (*.")+ImportExtension+TEXT(")"),TEXT("Creates profiles named after the file. Files already imported select their existing profiles and keep your edits. Original files are kept."));
    Add(Text(TEXT("Import folder"),14,Muted));
    Add(SNew(SACEPluginEditableTextBox).Style(&FACEPluginStyle::Current()->Edit).Text(FText::FromString(LegacyFolder)).OnTextChanged_Lambda([this](const FText& Value){LegacyFolder=Value.ToString();}));
    Add(Button(TEXT("Refresh folder"),[this](){if(Host->SetProfileFolder(LegacyFolder)){RefreshLibrary();Rebuild();}}));
    Add(SNew(SBox).IsEnabled_Lambda([this](){return ImportQueue.IsEmpty();})[Button(TEXT("Import all .")+ImportExtension+TEXT(" files"),[this](){BeginImport(ImportExtension);})]);
    int32 Count=0;
    for(const auto& File:LibraryFiles.FindRef(ImportExtension))
    {
        ++Count;Add(SNew(SBox).IsEnabled_Lambda([this](){return ImportQueue.IsEmpty();})[Button(File,[this,File](){
            if(!CanLeaveLootRule())return;
            if(Host->SelectProfileFile(File))ResetProfileEditors();LogImport(Host->Notice);Rebuild();})]);
    }
    if(!Count)Add(Text(TEXT("No .")+ImportExtension+TEXT(" files found. Copy files into this folder, then refresh."),15,Muted));
}
TSharedPtr<FJsonObject> LegacyDocument,LegacyConverted;
TArray<FString> LegacyIssues;
void PreviewLegacy(const FString& Path)
{
    LegacyPath=Path;LegacyDocument=Host->InspectLegacyProfile(Path);LegacyIssues.Reset();LegacyConverted.Reset();
    LegacyName=FPaths::GetBaseFilename(Path);for(auto& Ch:LegacyName)if(!FChar::IsAlnum(Ch)&&Ch!='_'&&Ch!='-')Ch='_';LegacyName.LeftInline(64);
    if(LegacyDocument)LegacyConverted=ACEVTProfile::ConvertFile(Path,LegacyIssues);
    Rebuild();
}
void ImportPanel()
{
    Heading(TEXT("Virindi profile import"),TEXT("Read .utl loot rules, .nav routes, .met metas and .usd settings. Originals are never changed. Unsupported data is retained in an import report. Reimporting selects the existing named profiles and keeps your edits."));
    Add(Text(TEXT("File path (or copy files to Saved/ClientPlugins/ImportInbox)"),15,Muted));
    Add(SNew(SACEPluginEditableTextBox).Style(&FACEPluginStyle::Current()->Edit).Font(FACEPluginStyle::NativeFont("Regular",16)).Text(FText::FromString(LegacyPath)).OnTextChanged_Lambda([this](const FText& V){LegacyPath=V.ToString();LegacyDocument.Reset();}));
    Add(Button(TEXT("Preview file"),[this](){PreviewLegacy(LegacyPath);}));
    Add(Text(TEXT("Folder to browse"),15,Muted));
    Add(SNew(SACEPluginEditableTextBox).Style(&FACEPluginStyle::Current()->Edit).Font(FACEPluginStyle::NativeFont("Regular",16)).Text(FText::FromString(LegacyFolder)).HintText(FText::FromString(TEXT("Folder containing VT profiles"))).OnTextChanged_Lambda([this](const FText& V){LegacyFolder=V.ToString();}));
    Add(Button(TEXT("Refresh files"),[this](){Rebuild();}));
    Add(Button(TEXT("Create a new UTL loot profile"),[this](){LegacyDocument=MakeShared<FJsonObject>();LegacyDocument->SetStringField(TEXT("format"),TEXT("utl"));LegacyDocument->SetArrayField(TEXT("rules"),{});LegacyDocument->SetArrayField(TEXT("extras"),{});LegacyRule.Reset();Page=TEXT("Legacy loot");Rebuild();}));
    const FString Folder=LegacyFolder.IsEmpty()?Host->UserDirectory()/TEXT("ImportInbox"):LegacyFolder;
    TArray<FString> Files;for(const TCHAR* Ext:{TEXT("utl"),TEXT("nav"),TEXT("met"),TEXT("usd")}){TArray<FString> Matches;IFileManager::Get().FindFiles(Matches,*(Folder/(FString(TEXT("*."))+Ext)),true,false);Files.Append(Matches);}
    auto FileList=SNew(SVerticalBox);Files.Sort();for(int32 I=0;I<FMath::Min(256,Files.Num());++I){const FString File=Files[I];FileList->AddSlot().AutoHeight()[Button(File,[this,Folder,File](){PreviewLegacy(Folder/File);})];}
    Add(SNew(SBox).MaxDesiredHeight(220)[SNew(SScrollBox)+SScrollBox::Slot()[FileList]]);
    if(!LegacyDocument)return;
    if(Str(LegacyDocument,TEXT("format"))==TEXT("utl"))Add(Button(TEXT("Edit UTL rules / save compatible copy"),[this](){LegacyRule.Reset();Page=TEXT("Legacy loot");Rebuild();}));
    Heading(TEXT("Preview: ")+FPaths::GetCleanFilename(LegacyPath),LegacyIssues.IsEmpty()?TEXT("Supported conversion. Import creates a named UCM profile and stops automation."):TEXT("Not ready to run. Resolve these gaps before using the profile. Saving the report does not change your active profile."));
    for(const TCHAR* Key:{TEXT("rules"),TEXT("points"),TEXT("tables")}){const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;if(LegacyDocument->TryGetArrayField(Key,Values))Add(Text(FString::Printf(TEXT("%s: %d"),Key,Values->Num()),16));}
    Add(Text(FString::Printf(TEXT("Compatibility issues: %d"),LegacyIssues.Num()),17,LegacyIssues.IsEmpty()?Accent:FLinearColor(1,.6f,.25f)));
    for(int32 I=0;I<FMath::Min(100,LegacyIssues.Num());++I)Add(Text(LegacyIssues[I],14,Muted));
    if(LegacyIssues.Num()>100)Add(Text(TEXT("The complete issue list is included in the saved report."),14,Muted));
    Add(SNew(SACEPluginEditableTextBox).Style(&FACEPluginStyle::Current()->Edit).Font(FACEPluginStyle::NativeFont("Regular",16)).Text(FText::FromString(LegacyName)).HintText(FText::FromString(TEXT("Import name"))).OnTextChanged_Lambda([this](const FText& V){LegacyName=V.ToString();}));
    const FString PreviewPath=LegacyPath;
    Add(Button(LegacyIssues.IsEmpty()?TEXT("Import supported profile"):TEXT("Save compatibility report"),[this,PreviewPath](){Host->ImportLegacyProfile(PreviewPath,LegacyName);}));
}
