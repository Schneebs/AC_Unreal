#include "ACEPluginQuests.h"

namespace ACEPluginQuests
{
thread_local const UObject* Reader=nullptr;
namespace
{
    struct FFlag { double Solves,Maximum,ReadyAt; bool Once;double Completed=0,Repeat=0;FString Description; };
    struct FTracker
    {
        TMap<FString,FFlag> Flags,Previous;
        bool Refreshing=false,HasPrevious=false;
    };
    TMap<TWeakObjectPtr<const UObject>,FTracker> Trackers;
}
void Reset(const UObject* Host)
{
    Trackers.Remove(Host);
    for(auto It=Trackers.CreateIterator();It;++It)if(!It.Key().IsValid())It.RemoveCurrent();
}
bool Apply(const UObject* Host,const TSharedPtr<FJsonObject>& Patch,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Changes=nullptr;
    bool Refreshing=false;
    if(!Host || !Patch || !Patch->TryGetBoolField(TEXT("refreshing"),Refreshing))
    {Error=TEXT("Invalid quest refresh state");return false;}
    if(Patch->HasField(TEXT("changes")) && (!Patch->TryGetArrayField(TEXT("changes"),Changes)||Changes->Num()>512))
    {Error=TEXT("Invalid quest update batch");return false;}
    struct FChange { FString Kind,Key; FFlag Flag{}; };
    TArray<FChange> Valid;
    if(Changes)for(const auto& V:*Changes)
    {
        FChange Change;
        const auto O=V && V->Type==EJson::Object ? V->AsObject() : nullptr;
        if(!O || !O->TryGetStringField(TEXT("op"),Change.Kind)){Error=TEXT("Missing quest change");return false;}
        if(Change.Kind==TEXT("row"))
        {
            if(!O->TryGetStringField(TEXT("key"),Change.Key) || Change.Key.IsEmpty() || Change.Key.Len()>256 ||
                !O->TryGetNumberField(TEXT("solves"),Change.Flag.Solves) || !O->TryGetNumberField(TEXT("max"),Change.Flag.Maximum) ||
                !O->TryGetNumberField(TEXT("ready_at"),Change.Flag.ReadyAt) || !O->TryGetBoolField(TEXT("once"),Change.Flag.Once))
            {Error=TEXT("Invalid quest flag");return false;}
            O->TryGetNumberField(TEXT("completed"),Change.Flag.Completed);
            O->TryGetNumberField(TEXT("repeat"),Change.Flag.Repeat);
            O->TryGetStringField(TEXT("description"),Change.Flag.Description);
        }
        else if(Change.Kind!=TEXT("begin") && Change.Kind!=TEXT("clear") && Change.Kind!=TEXT("rollback"))
        {Error=TEXT("Invalid quest operation");return false;}
        Valid.Add(MoveTemp(Change));
    }
    auto& Tracker=Trackers.FindOrAdd(Host);
    for(const auto& Change:Valid)
    {
        if(Change.Kind==TEXT("row"))Tracker.Flags.Add(Change.Key.ToLower(),Change.Flag);
        else if(Change.Kind==TEXT("begin")){Tracker.Previous=MoveTemp(Tracker.Flags);Tracker.HasPrevious=true;}
        else if(Change.Kind==TEXT("clear")){Tracker.Flags.Reset();Tracker.Previous.Reset();Tracker.HasPrevious=false;}
        else if(Tracker.HasPrevious){Tracker.Flags=MoveTemp(Tracker.Previous);Tracker.HasPrevious=false;}
    }
    Tracker.Refreshing=Refreshing;
    if(!Refreshing){Tracker.Previous.Reset();Tracker.HasPrevious=false;}
    return true;
}
TSharedPtr<FJsonObject> Snapshot(const UObject* Host)
{
    const auto* Tracker=Trackers.Find(Host);
    if(!Tracker||Tracker->Refreshing)return nullptr;
    auto Rows=MakeShared<FJsonObject>();
    for(const auto& Entry:Tracker->Flags)
    {
        auto R=MakeShared<FJsonObject>();const auto& F=Entry.Value;
        R->SetNumberField(TEXT("solves"),F.Solves);R->SetNumberField(TEXT("max"),F.Maximum);
        R->SetNumberField(TEXT("ready_at"),F.ReadyAt);R->SetNumberField(TEXT("completed"),F.Completed);
        R->SetNumberField(TEXT("repeat"),F.Repeat);R->SetStringField(TEXT("description"),F.Description);
        Rows->SetObjectField(Entry.Key,R);
    }
    return Rows;
}
bool Query(const FString& Op,const FString& Key,double Now,double& Value)
{
    const auto* Tracker=Reader ? Trackers.Find(Reader) : nullptr;
    if(!Tracker)return false;
    const auto* F=Tracker->Flags.Find(Key.ToLower());
    if(Op==TEXT("isrefreshingquests"))Value=Tracker->Refreshing ? 1 : 0;
    else if(Op==TEXT("testquestflag"))Value=F ? 1 : 0;
    else if(Op==TEXT("getqueststatus"))Value=(!F || (!F->Once && F->ReadyAt<=Now)) ? 1 : 0;
    else if(Op==TEXT("getquestktprogress"))Value=F ? F->Solves : 0;
    else if(Op==TEXT("getquestktrequired"))Value=F ? F->Maximum : 0;
    else return false;
    return true;
}
}
