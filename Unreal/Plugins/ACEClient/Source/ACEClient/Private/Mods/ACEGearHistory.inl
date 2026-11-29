namespace ACEGearHistory
{
static FString EncodeHistory(const TSharedPtr<FJsonObject>& O)
{
    FString Json;FJsonSerializer::Serialize(O.ToSharedRef(),TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json));return Json;
}
static bool Run(const FString& Dir,const FString& Op,const TSharedPtr<FJsonObject>& R,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    // Caller holds the per-server/character cross-process lock throughout the read/modify/rename.
    const FString File=Dir/TEXT("gear-upgrade-history.json");auto& Files=IFileManager::Get();
    TArray<TSharedPtr<FJsonValue>> Rows,Recent;double Revision=0;
    if(Files.FileExists(*File)){
        TSharedPtr<FJsonObject> Doc;FString Text;const TArray<TSharedPtr<FJsonValue>> *Stored=nullptr,*Tokens=nullptr;
        if(Files.FileSize(*File)>12*1024*1024 || !FFileHelper::LoadFileToString(Text,*File) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Doc)
            || !Doc || !Doc->TryGetNumberField(TEXT("revision"),Revision) || !Doc->TryGetArrayField(TEXT("rows"),Stored) || Stored->Num()>100 || !Doc->TryGetArrayField(TEXT("tokens"),Tokens)||Tokens->Num()>512)
        {Error=TEXT("Gear history is unreadable; original file retained");return false;}
        for(const auto& V:*Stored)if(!V||V->Type!=EJson::Object || !V->AsObject()->HasTypedField<EJson::String>(TEXT("token"))){Error=TEXT("Invalid saved gear history");return false;}
        Rows=*Stored;Recent=*Tokens;
    }
    Result=MakeShared<FJsonObject>();
    if(Op==TEXT("gear_history_read")){
        int32 Offset=0;double Expected=0;R->TryGetNumberField(TEXT("offset"),Offset);R->TryGetNumberField(TEXT("revision"),Expected);
        if(Offset<0 || Offset>100){Error=TEXT("Invalid history offset");return false;}
        if(Offset>0 && Expected!=Revision){Result->SetBoolField(TEXT("restart"),true);return true;}
        TArray<TSharedPtr<FJsonValue>> Page;int32 Bytes=0;
        while(Offset<Rows.Num() && Page.Num()<8){
            const auto& Row=Rows[Offset];const FString Json=EncodeHistory(Row->AsObject());const int32 Size=FTCHARToUTF8(*Json).Length();
            if(!Page.IsEmpty() && Bytes+Size>24*1024)break;
            Bytes+=Size;Page.Add(Row);++Offset;
        }
        Result->SetArrayField(TEXT("rows"),Page);Result->SetNumberField(TEXT("next"),Offset);Result->SetNumberField(TEXT("total"),Rows.Num());
        Result->SetNumberField(TEXT("revision"),Revision);return true;
    }
    const TSharedPtr<FJsonObject>* Payload=nullptr;FString Token;
    if(!R->TryGetObjectField(TEXT("row"),Payload)||!R->TryGetStringField(TEXT("token"),Token)||Token.IsEmpty()||Token.Len()>128)
    {Error=TEXT("Invalid gear history record");return false;}
    auto Row=MakeShared<FJsonObject>(**Payload);
    bool Legacy=false;double Order=0;R->TryGetBoolField(TEXT("legacy"),Legacy);R->TryGetNumberField(TEXT("order"),Order);
    if(Legacy){
        // The original position distinguishes identical historical events. Hash named fields in fixed order.
        FString Identity=FString::Printf(TEXT("%d|%.0f"),int32(Order),Row->GetNumberField(TEXT("id")));
        for(const TCHAR* Key:{TEXT("name"),TEXT("actual"),TEXT("rule"),TEXT("outcome"),TEXT("message")}){FString V;Row->TryGetStringField(Key,V);Identity+=FString::Printf(TEXT("|%d:"),V.Len())+V;}
        Token=TEXT("legacy-")+FMD5::HashAnsiString(*Identity);
    }
    for(const auto& V:Recent)if(V->AsString()==Token){Result->SetStringField(TEXT("ack"),Token);return true;}
    for(const auto& V:Rows)if(V->AsObject()->GetStringField(TEXT("token"))==Token){Result->SetStringField(TEXT("ack"),Token);return true;}
    Row->SetStringField(TEXT("token"),Token);Row->SetBoolField(TEXT("legacy"),Legacy);Row->SetNumberField(TEXT("order"),Legacy?Order:Revision+1);
    const FString RowJson=EncodeHistory(Row);
    if(FTCHARToUTF8(*RowJson).Length()>96*1024){Error=TEXT("Gear report exceeds 96 KiB");return false;}
    Rows.Add(MakeShared<FJsonValueObject>(Row));
    Rows.StableSort([](const auto& A,const auto& B){
        const auto X=A->AsObject(),Y=B->AsObject();bool XL=false,YL=false;X->TryGetBoolField(TEXT("legacy"),XL);Y->TryGetBoolField(TEXT("legacy"),YL);
        if(XL!=YL)return XL;
        return X->GetNumberField(TEXT("order"))<Y->GetNumberField(TEXT("order"));
    });
    if(Rows.Num()>100)Rows.RemoveAt(0);
    Recent.Add(MakeShared<FJsonValueString>(Token));if(Recent.Num()>512)Recent.RemoveAt(0);
    auto Doc=MakeShared<FJsonObject>();Doc->SetNumberField(TEXT("revision"),Revision+1);Doc->SetArrayField(TEXT("rows"),Rows);Doc->SetArrayField(TEXT("tokens"),Recent);
    const FString Json=EncodeHistory(Doc);Files.MakeDirectory(*Dir,true);
    if(!FFileHelper::SaveStringToFile(Json,*(File+TEXT(".tmp")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)||!Files.Move(*File,*(File+TEXT(".tmp")),true,true))
    {Error=TEXT("Could not save gear history");return false;}
    Result->SetStringField(TEXT("ack"),Token);return true;
}
}
