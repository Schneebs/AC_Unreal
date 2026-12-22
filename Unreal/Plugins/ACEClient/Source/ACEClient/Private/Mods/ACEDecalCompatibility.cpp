#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEVTProfile.h"
#include "Mods/ACEWaypoint.h"

namespace
{
const TCHAR* LegacyKey(bool Tank)
{
    return Tank ? TEXT("compat.vt") : TEXT("compat.goarrow");
}
}

bool UACEPluginSubsystem::LegacyCommandsEnabled(bool Tank) const
{
    bool Enabled=false;
    return Settings && Settings->TryGetBoolField(LegacyKey(Tank),Enabled) && Enabled;
}

void UACEPluginSubsystem::SetLegacyCommandsEnabled(bool Tank,bool Enabled)
{
    if(!Settings)Settings=MakeShared<FJsonObject>();
    Settings->SetBoolField(LegacyKey(Tank),Enabled);
    Notice.Reset();
    SaveSettings();
}

// Return whether the prefix was claimed, including invalid arguments. Never turn a
// mistyped local command into public chat or a server command.
bool UACEPluginSubsystem::DispatchLegacyCommand(const FString& Command,const FString& Arguments)
{
#if PLATFORM_WINDOWS
    if(SendDecalCommand(Command,Arguments))return true;
#endif
    const bool Tank=Command==TEXT("vt");
    if((!Tank&&Command!=TEXT("goarrow"))||!LegacyCommandsEnabled(Tank))return false;
    Notice.Reset();
    FString Args=Arguments.TrimStartAndEnd();
    if(Tank)
    {
        auto Plugin=Find(TEXT("ucm"));
        if(!Plugin||!Plugin->Enabled){Notice=TEXT("Install and enable UCM to use /vt commands.");return true;}
        const FString Line=ACEVTProfile::NativeCommand(TEXT("/vt ")+Args);
        if(Line==TEXT("/acueucm")||Line.StartsWith(TEXT("/acueucm ")))
            RunUCMCommand(Line.Mid(8).TrimStart());
        else Notice=TEXT("Unsupported /vt command. Use /vt help.");
        return true;
    }
    if(!IsWaypointEnabled()){Notice=TEXT("Install and enable Waypoint to use /goarrow commands.");return true;}
    if(Args.IsEmpty()){TogglePluginWindow(TEXT("waypoint"));return true;}
    const FString Lower=Args.ToLower();
    if(Lower==TEXT("help"))
    {
        Notice=TEXT("/goarrow to <coords or name> | find <name> | dest | map | on | off | toggle | clear");
        return true;
    }
    if(Lower==TEXT("map")){TogglePluginWindow(TEXT("waypoint.map"));return true;}
    if(Lower==TEXT("clear")){ClearWaypoint();Notice=TEXT("Destination cleared.");return true;}
    if(Lower==TEXT("dest"))
    {
        FVector2D Point;uint32 Block;
        Notice=GetWaypoint(Point,Block)?ACEWaypoint::Format(Point):TEXT("No destination set.");
        return true;
    }
    FString Action=Lower;
    Action.RemoveFromEnd(TEXT(" arrow"));
    if(Action==TEXT("on")||Action==TEXT("show")||Action==TEXT("off")||Action==TEXT("hide")||Action==TEXT("toggle"))
    {
        SetWaypointOption(TEXT("arrow"),Action==TEXT("toggle")?!WaypointOption(TEXT("arrow")):Action==TEXT("show")||Action==TEXT("on"));
        return true;
    }
    const bool Search=Args.RemoveFromStart(TEXT("find "))||Args.RemoveFromStart(TEXT("search "));
    if(!Search)Args.RemoveFromStart(TEXT("to "));
    Args=Args.TrimStartAndEnd().TrimQuotes();
    FVector2D Destination;
    if(!Search&&ACEWaypoint::Parse(Args,Destination))
    {
        SetWaypoint(Destination);
        SetWaypointOption(TEXT("arrow"),true);
        return true;
    }
    if(Args.IsEmpty()){Notice=TEXT("Use /goarrow help for supported commands.");return true;}
    TArray<const FACEWaypointLandmark*> Matches;
    bool Exact=false;
    for(const auto& Place:GetWaypointLocations())
    {
        if(!Place.Name.Contains(Args))continue;
        const bool Same=Place.Name.Equals(Args,ESearchCase::IgnoreCase);
        if(!Exact&&Same){Matches.Reset();Exact=true;}
        if(Same==Exact)Matches.Add(&Place);
    }
    if(Matches.IsEmpty()){Notice=TEXT("No matching atlas location. Use /goarrow help for commands.");return true;}
    if(!Search&&Matches.Num()==1)
    {
        SetWaypoint(Matches[0]->Coordinates);
        SetWaypointOption(TEXT("arrow"),true);
    }
    for(int32 i=0;i<FMath::Min(5,Matches.Num());++i)
    {
        if(i)Notice+=TEXT("\n");
        Notice+=Matches[i]->Name.Left(100)+TEXT("  ")+ACEWaypoint::Format(Matches[i]->Coordinates);
    }
    if(Matches.Num()>5)Notice+=TEXT("\nMore matches available in Waypoint. Narrow your search.");
    return true;
}
