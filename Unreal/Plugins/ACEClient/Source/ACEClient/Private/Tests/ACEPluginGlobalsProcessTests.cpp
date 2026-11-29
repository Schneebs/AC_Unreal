#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Mods/ACEPluginGlobals.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"

namespace
{
FString FixtureDir(const FGuid& Id)
{
    return FString(FPlatformProcess::UserTempDir()) / (TEXT("ACEGlobals-") + Id.ToString());
}

bool SetVariable(const FString& Dir, const FString& Key, FString& Error)
{
    auto Request = MakeShared<FJsonObject>();
    Request->SetStringField(TEXT("operation"), TEXT("set"));
    Request->SetStringField(TEXT("name"), Key);
    Request->SetStringField(TEXT("value"), Key);
    return ACEPluginGlobals::Request(Dir, TEXT("utilitybelt"), TEXT("World"), Request, MakeShared<FJsonObject>(), Error);
}

template<typename Predicate>
bool WaitUntil(double Seconds, Predicate Ready)
{
    const double Deadline = FPlatformTime::Seconds() + Seconds;
    do
    {
        if (Ready()) return true;
        FPlatformProcess::Sleep(0.025f);
    } while (FPlatformTime::Seconds() < Deadline);
    return false;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEGlobalWriter, "ACE.Plugins.GlobalStoreWorker",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEGlobalWriter::RunTest(const FString&)
{
    FString IdText, Writer;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ACEGlobalsWorker="), IdText)) return true;
    FGuid Id;
    if (!FGuid::ParseExact(IdText, EGuidFormats::Digits, Id)
        || !FParse::Value(FCommandLine::Get(), TEXT("Writer="), Writer)
        || (Writer != TEXT("first") && Writer != TEXT("second"))) return false;
    const FString Dir = FixtureDir(Id);
    FString Error;
    if (SetVariable(Dir, Writer, Error) || Error != TEXT("Global variables busy"))
    {
        AddError(TEXT("Expected the parent's lock to reject the first write"));
        return false;
    }
    if (!FFileHelper::SaveStringToFile(TEXT("busy"), *(Dir / (Writer + TEXT(".busy"))))) return false;
    if (!WaitUntil(120, [&]{ return IFileManager::Get().FileExists(*(Dir / TEXT("go"))); })) return false;
    bool Written = false;
    WaitUntil(10, [&] {
        Error.Reset();
        Written = SetVariable(Dir, Writer, Error);
        return Written || Error != TEXT("Global variables busy");
    });
    if (!Written) AddError(TEXT("Write after contention failed: ") + Error);
    return Written && FFileHelper::SaveStringToFile(TEXT("done"), *(Dir / (Writer + TEXT(".done"))));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEGlobalProcessTest, "ACE.Plugins.GlobalStoreCrossProcess",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FACEGlobalProcessTest::RunTest(const FString&)
{
    if (!FParse::Param(FCommandLine::Get(), TEXT("ACEGlobalsCrossProcess"))) return true;
    const FGuid Id = FGuid::NewGuid();
    const FString Dir = FixtureDir(Id);
    FProcHandle Children[2];
    auto& Files = IFileManager::Get();
    ON_SCOPE_EXIT
    {
        for (auto& Child : Children)
        {
            if (!Child.IsValid()) continue;
            if (FPlatformProcess::IsProcRunning(Child))
            {
                FPlatformProcess::TerminateProc(Child);
                WaitUntil(5, [&]{ return !FPlatformProcess::IsProcRunning(Child); });
            }
            FPlatformProcess::CloseProc(Child);
        }
        Files.DeleteDirectory(*Dir, false, true);
    };

    FString Error;
    if (!SetVariable(Dir, TEXT("seed"), Error)) { AddError(Error); return false; }
    const FString Base = Dir / TEXT("GlobalVariables/utilitybelt");
    TArray<FString> Stores;
    Files.FindFiles(Stores, *(Base / TEXT("*")), false, true);
    if (Stores.Num() != 1) return false;
    const FString StorePath = FPaths::ConvertRelativePathToFull(Base / Stores[0]).ToLower();
    FTCHARToUTF8 Bytes(*StorePath);
    const FString MutexName = TEXT("ACEGlobalVars_") + FMD5::HashBytes(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length());
    {
        FSystemWideCriticalSection Lock(MutexName, FTimespan::Zero());
        if (!Lock.IsValid()) return false;
        const TCHAR* Names[] = {TEXT("first"), TEXT("second")};
        for (int32 Index = 0; Index < 2; ++Index)
        {
            FString Args;
            if (FPaths::IsProjectFilePathSet())
                Args = FString::Printf(TEXT("\"%s\" "), *FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath()));
            const FString ChildDir = Dir / Names[Index];
            Files.MakeDirectory(*ChildDir, true);
            Args += FString::Printf(TEXT("-game -nullrhi -nosound -unattended -nop4 -NoSplash -NoSteam -NoSaveConfig -UserDir=\"%s\" -abslog=\"%s\" -ACEGlobalsWorker=%s -Writer=%s -ExecCmds=\"Automation RunTests ACE.Plugins.GlobalStoreWorker\" -TestExit=\"Automation Test Queue Empty\""),
                *ChildDir, *(ChildDir / TEXT("worker.log")), *Id.ToString(), Names[Index]);
            Children[Index] = FPlatformProcess::CreateProc(FPlatformProcess::ExecutablePath(), *Args,
                false, true, true, nullptr, 0, nullptr, nullptr);
            if (!Children[Index].IsValid()) { AddError(TEXT("Could not launch worker")); return false; }
        }
        if (!WaitUntil(120, [&] {
            return Files.FileExists(*(Dir / TEXT("first.busy"))) && Files.FileExists(*(Dir / TEXT("second.busy")));
        })) { AddError(TEXT("Timed out waiting for both workers to observe contention")); return false; }
    }
    if (!FFileHelper::SaveStringToFile(TEXT("go"), *(Dir / TEXT("go")))) return false;
    if (!WaitUntil(60, [&] {
        return !FPlatformProcess::IsProcRunning(Children[0]) && !FPlatformProcess::IsProcRunning(Children[1]);
    })) { AddError(TEXT("Timed out waiting for workers to exit")); return false; }
    for (auto& Child : Children)
    {
        int32 Status = -1;
        if (!FPlatformProcess::GetProcReturnCode(Child, &Status) || Status != 0)
        { AddError(TEXT("Worker exited unsuccessfully")); return false; }
    }
    if (!Files.FileExists(*(Dir / TEXT("first.done"))) || !Files.FileExists(*(Dir / TEXT("second.done"))))
    { AddError(TEXT("Worker exited before persisting its write")); return false; }
    auto Read = MakeShared<FJsonObject>();
    auto Reply = MakeShared<FJsonObject>();
    Read->SetStringField(TEXT("operation"), TEXT("read"));
    if (!ACEPluginGlobals::Request(Dir, TEXT("utilitybelt"), TEXT("World"), Read, Reply, Error))
    { AddError(Error); return false; }
    auto Values = Reply->GetObjectField(TEXT("data"));
    for (const TCHAR* Key : {TEXT("seed"), TEXT("first"), TEXT("second")})
        TestEqual(Key, Values->GetStringField(Key), FString(Key));
    return true;
}
#endif
