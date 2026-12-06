#include "ACEUpdateSubsystem.h"
#include "Mobile/ACEMobileSettings.h"
#include "ACEClientBuild.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeLock.h"
#include "Interfaces/IPluginManager.h"
#include "Engine/GameInstance.h"
#define UI UI_ST
THIRD_PARTY_INCLUDES_START
#include <openssl/evp.h>
THIRD_PARTY_INCLUDES_END
#undef UI
#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#include "Android/AndroidJavaEnv.h"
#endif

// HTTP writes on a worker thread. A bounded, locked stream keeps full installers out of RAM
// and lets cancellation close the file safely before a retry opens the same cache path.
class FACEUpdateStream
{
public:
    explicit FACEUpdateStream(int64 InLimit, const FString& Path = FString()) : Limit(InLimit)
    {
        if (!Path.IsEmpty()) { File.Reset(IFileManager::Get().CreateFileWriter(*Path)); bFailed = !File; }
    }
    void Receive(void* Data, int64& Length)
    {
        FScopeLock Lock(&Mutex);
        if (bClosed || bFailed || Length < 0 || Length > Limit - Count) { bFailed = true; Length = 0; return; }
        if (File) { File->Serialize(Data, Length); bFailed = File->IsError(); }
        else Memory.Append(static_cast<uint8*>(Data), int32(Length));
        if (bFailed) { Length = 0; return; }
        Count += Length;
    }
    bool Close()
    {
        FScopeLock Lock(&Mutex);
        if (File) { bFailed |= !File->Close(); File.Reset(); }
        bClosed = true;
        return !bFailed;
    }
    int64 Received() const { FScopeLock Lock(&Mutex); return Count; }
    FString Text() const { FScopeLock Lock(&Mutex); FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Memory.GetData()), Memory.Num()); return FString(Text.Length(), Text.Get()); }
private:
    mutable FCriticalSection Mutex;
    TUniquePtr<FArchive> File;
    TArray<uint8> Memory;
    int64 Limit, Count = 0;
    bool bFailed = false, bClosed = false;
};

namespace
{
    bool IsHttpsURL(const FString& URL)
    {
        if (!URL.StartsWith(TEXT("https://"), ESearchCase::IgnoreCase) || URL.Len() <= 8 || URL.Len() > 512) return false;
        for (TCHAR C : URL) if (C <= ' ' || C == '"' || C == '\\' || C > 126) return false;
        return true;
    }
    FString HostOf(const FString& URL)
    {
        FString Rest = URL.Mid(8); int32 End = INDEX_NONE;
        for (int32 I = 0; I < Rest.Len(); ++I) if (Rest[I] == '/' || Rest[I] == '?' || Rest[I] == '#' || Rest[I] == ':') { End = I; break; }
        return (End == INDEX_NONE ? Rest : Rest.Left(End)).ToLower();
    }
}

ACEUpdates::FFeed ACEUpdates::ReadFeed(TFunctionRef<bool(const TCHAR*, FString&)> ReadString, TFunctionRef<void(const TCHAR*, TArray<FString>&)> ReadArray)
{
    FFeed Out;
    auto Take = [&](const TCHAR* Key, FString& Field, const TCHAR* Needed)
    {
        FString Value;
        if (!ReadString(Key, Value) || Value.TrimStartAndEnd().IsEmpty()) return;
        Value.TrimStartAndEndInline();
        if (IsHttpsURL(Value) && (!Needed || Value.Contains(Needed))) Field = Value;
        else UE_LOG(LogTemp, Warning, TEXT("ACE updates: ignoring [ACE.Updates] %s (must be an https address%s%s)"), Key, Needed ? TEXT(" containing ") : TEXT(""), Needed ? Needed : TEXT(""));
    };
    Take(TEXT("ManifestURL"), Out.ManifestURL, nullptr);
    Take(TEXT("DownloadURLFormat"), Out.DownloadURLFormat, TEXT("{file}"));
    Take(TEXT("ReleaseNotesURLFormat"), Out.ReleaseNotesURLFormat, nullptr);
    Take(TEXT("DownloadPageURL"), Out.DownloadPageURL, nullptr);
    FString Site;
    if (ReadString(TEXT("SiteName"), Site) && !Site.TrimStartAndEnd().IsEmpty() && Site.Len() <= 64) Out.SiteName = Site.TrimStartAndEnd();
    TArray<FString> Hosts; ReadArray(TEXT("RedirectHosts"), Hosts);
    for (FString Host : Hosts)
    {
        Host.TrimStartAndEndInline(); Host.ToLowerInline();
        bool bValid = !Host.IsEmpty() && Host.Len() <= 253 && Host.Contains(TEXT("."));
        for (TCHAR C : Host) bValid &= FChar::IsAlnum(C) || C == '.' || C == '-';
        if (bValid) Out.RedirectHosts.AddUnique(Host);
        else UE_LOG(LogTemp, Warning, TEXT("ACE updates: ignoring redirect host '%s'"), *Host);
    }
    return Out;
}

const ACEUpdates::FFeed& ACEUpdates::Feed()
{
    static const FFeed Loaded = ReadFeed(
        [](const TCHAR* Key, FString& Value) { return GConfig && GConfig->GetString(TEXT("ACE.Updates"), Key, Value, GGameIni); },
        [](const TCHAR* Key, TArray<FString>& Values) { if (GConfig) GConfig->GetArray(TEXT("ACE.Updates"), Key, Values, GGameIni); });
    return Loaded;
}

FString ACEUpdates::FormatURL(const FString& Format, int32 Number, const FString& File)
{
    return Format.Replace(TEXT("{number}"), *FString::FromInt(Number)).Replace(TEXT("{file}"), *File);
}

bool ACEUpdates::IsTrustedResponseURL(const FFeed& InFeed, const FString& Requested, const FString& Effective)
{
    if (Effective == Requested) return true;
    return IsHttpsURL(Effective) && InFeed.RedirectHosts.Contains(HostOf(Effective));
}

FString FACEUpdateRelease::DownloadURL() const
{
    return ACEUpdates::FormatURL(ACEUpdates::Feed().DownloadURLFormat, Number, File);
}

bool ACEUpdates::ParseManifest(const FString& Json, bool bQuest, FACEUpdateRelease& Out, FString& Error, bool bLinux, bool bMobile)
{
    Error = TEXT("The update information is invalid. Please try again later.");
    if (Json.Len() > 65536) return false;
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root) return false;
    double Number = 0, Schema = 0, Bytes = 0;
    const TSharedPtr<FJsonObject>* Updates = nullptr;
    const TSharedPtr<FJsonObject>* Artifact = nullptr;
    if (!Root->TryGetNumberField(TEXT("version"), Number) || !FMath::IsFinite(Number) || Number < 1 || Number > 100000 || Number != FMath::FloorToDouble(Number)) return false;
    if (!Root->TryGetObjectField(TEXT("updates"), Updates) || !(*Updates)->TryGetNumberField(TEXT("schema"), Schema) || Schema != 1)
    { Error = FString::Printf(TEXT("This release does not offer in-game updates yet. Downloads are available on %s."), *Feed().SiteName); return false; }
    if (int32(bQuest)+int32(bLinux)+int32(bMobile)>1) return false;
    if (!(*Updates)->TryGetObjectField(bMobile ? TEXT("android") : bQuest ? TEXT("quest") : bLinux ? TEXT("linux") : TEXT("windows"), Artifact))
    { if (bMobile) Error=TEXT("No Android phone/tablet release is published yet. Install the latest mobile preview package to update.");
      else if (bLinux) Error = FString::Printf(TEXT("No Linux release is listed yet. Downloads are available on %s."), *Feed().SiteName); return false; }
    FACEUpdateRelease Parsed; Parsed.Number = int32(Number);
    if (!Root->TryGetStringField(bMobile ? TEXT("androidVersion") : bQuest ? TEXT("questVersion") : bLinux ? TEXT("linuxVersion") : TEXT("windowsVersion"), Parsed.Version)
        || !(*Artifact)->TryGetStringField(TEXT("file"), Parsed.File)
        || !(*Artifact)->TryGetStringField(TEXT("sha256"), Parsed.Sha256)
        || !(*Artifact)->TryGetNumberField(TEXT("bytes"), Bytes)) return false;
    if (!FMath::IsFinite(Bytes) || Bytes < 1 || Bytes > 2147483648. || Bytes != FMath::FloorToDouble(Bytes)) return false;
    Parsed.Bytes = int64(Bytes);
    const FString Expected = bMobile ? FString::Printf(TEXT("AC-Unreal-Android-v%d.apk"), Parsed.Number) : bQuest ? FString::Printf(TEXT("AC-VR-Quest-v%d.apk"), Parsed.Number)
        : bLinux ? FString::Printf(TEXT("AC-Unreal-Linux-v%d.tar.gz"), Parsed.Number) : FString::Printf(TEXT("AC-Unreal-Setup-v%d.exe"), Parsed.Number);
    if (Parsed.File != Expected || Parsed.Sha256.Len() != 64 || Parsed.Version.IsEmpty() || Parsed.Version.Len() > 48) return false;
    for (TCHAR C : Parsed.Sha256) if (!FChar::IsHexDigit(C)) return false;
    for (TCHAR C : Parsed.Version) if (!FChar::IsDigit(C) && C != '.' && !(bQuest && FString(TEXT("quest")).Contains(FString::Chr(C)))) return false;
    if (bQuest && !Parsed.Version.EndsWith(FString::Printf(TEXT(".quest.%d"), Parsed.Number))) return false;
    Parsed.Sha256.ToUpperInline(); Out = MoveTemp(Parsed); Error.Reset(); return true;
}

bool ACEUpdates::VerifyFile(const FString& Path, const FACEUpdateRelease& Release)
{
    TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Path));
    if (!File || File->TotalSize() != Release.Bytes) return false;
    EVP_MD_CTX* Hash = EVP_MD_CTX_new();
    if (!Hash) return false;
    bool Valid = EVP_DigestInit_ex(Hash, EVP_sha256(), nullptr) == 1;
    TArray<uint8> Buffer; Buffer.SetNumUninitialized(256 * 1024);
    int64 Left = Release.Bytes;
    while (Valid && Left > 0)
    {
        const int64 Size = FMath::Min<int64>(Left, Buffer.Num()); File->Serialize(Buffer.GetData(), Size);
        Valid = !File->IsError() && EVP_DigestUpdate(Hash, Buffer.GetData(), SIZE_T(Size)) == 1; Left -= Size;
    }
    uint8 Digest[EVP_MAX_MD_SIZE]; unsigned int Length = 0;
    Valid = Valid && EVP_DigestFinal_ex(Hash, Digest, &Length) == 1 && Length == 32;
    EVP_MD_CTX_free(Hash);
    return Valid && BytesToHex(Digest, Length).Equals(Release.Sha256, ESearchCase::IgnoreCase);
}

const TCHAR* ACEUpdates::InstallationNotice(bool bQuest, bool bMobile)
{
    if (bMobile)
        return TEXT("AC:Unreal Mobile will close while the update installs. Confirm the Android installation prompt, wait for installation to finish, then reopen AC:Unreal Mobile from your apps. Your saved data is kept.");
    return bQuest
        ? TEXT("AC:VR will close while the update installs. This is expected. Confirm the headset prompt, wait for installation to finish, then reopen AC:VR from your library. Your saved data is kept.")
        : TEXT("The game will close while the update installs, then reopen automatically in the same desktop or VR mode. Your saved data is kept.");
}

bool UACEUpdateSubsystem::IsBusy() const
{
    return State == EACEUpdateState::Downloading || State == EACEUpdateState::Verifying
        || State == EACEUpdateState::InstallNotice || State == EACEUpdateState::Installing;
}
bool UACEUpdateSubsystem::CanUseLobby() const
{
    const auto* Client = GetGameInstance() ? GetGameInstance()->GetSubsystem<UACEClientSubsystem>() : nullptr;
    const auto Session = Client ? Client->GetSession() : nullptr;
    return !Session || Session->GetState() == EACESessionState::Disconnected || Session->GetState() == EACESessionState::Failed;
}
float UACEUpdateSubsystem::Progress() const { return Stream && Release.Bytes > 0 ? FMath::Clamp(float(double(Stream->Received()) / Release.Bytes), 0.f, 1.f) : 0.f; }
void UACEUpdateSubsystem::Fail(const FString& Reason) { bAutoUpdatePaused = true; State = EACEUpdateState::Error; Message = Reason; }
void UACEUpdateSubsystem::ResetRequest()
{
    ++Generation;
    if (Request) { Request->OnProcessRequestComplete().Unbind(); Request->CancelRequest(); Request.Reset(); }
    if (Stream) { Stream->Close(); Stream.Reset(); }
}
void UACEUpdateSubsystem::Cancel()
{
    const bool bVerified = State == EACEUpdateState::InstallNotice;
    ResetRequest();
    InstallAt = 0;
    bAutoUpdatePaused = true;
    // Keep an already verified payload for another install attempt; partial downloads never install.
    State = bVerified ? EACEUpdateState::Ready : Release.Number > ACEClientBuild::ReleaseNumber ? EACEUpdateState::Available : EACEUpdateState::Idle;
    Message = bAutoUpdateEnabled ? TEXT("Update cancelled. Automatic updates are paused until you restart the app or choose Check now. You can keep playing.") : TEXT("Update cancelled. You can keep playing or try again.");
}
void UACEUpdateSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
#if PLATFORM_LINUX
    FString Result;
    const FString ResultFile = CacheDirectory() / TEXT("linux-update-result.txt");
    if (FFileHelper::LoadFileToString(Result, *ResultFile))
    {
        if (Result.StartsWith(TEXT("Linux update failed:")))
        {
            bPreviousInstallFailed = true;
            Fail(Result.TrimStartAndEnd());
        }
        IFileManager::Get().Delete(*ResultFile);
    }
#endif
}
void UACEUpdateSubsystem::Deinitialize() { Cancel(); Super::Deinitialize(); }

void UACEUpdateSubsystem::SetAutoUpdateEnabled(bool bEnabled)
{
    if (bAutoUpdateEnabled == bEnabled) return;
    bAutoUpdateEnabled = bEnabled;
    if (!bEnabled && (State == EACEUpdateState::InstallNotice
        || (bAutoDownloadStarted && (State == EACEUpdateState::Downloading || State == EACEUpdateState::Verifying)))) Cancel();
    // Loading a saved opt-in after Initialize must not erase an installation
    // failure and immediately close the recovered client for another attempt.
    bAutoUpdatePaused = bPreviousInstallFailed;
    bAutoDownloadStarted = bAutoInstallStarted = false;
    NextAutomaticCheck = 0;
}

EACEAutoUpdateAction UACEUpdateSubsystem::TakeAutomaticAction(double Now, bool bInLobby)
{
    if (!bAutoUpdateEnabled || bAutoUpdatePaused || !bInLobby) return EACEAutoUpdateAction::None;
    if (State == EACEUpdateState::Available && Release.Number > ACEClientBuild::ReleaseNumber && !bAutoDownloadStarted)
    {
        bAutoDownloadStarted = true;
        return EACEAutoUpdateAction::Download;
    }
    if (State == EACEUpdateState::Ready && Release.Number > ACEClientBuild::ReleaseNumber && !bAutoInstallStarted)
    {
        // Consume before opening the OS installer. Permission prompts/cancellation
        // can leave Ready intact; neither may reopen the installer on every tick.
        bAutoInstallStarted = true;
        return EACEAutoUpdateAction::Install;
    }
    if ((State == EACEUpdateState::Idle || State == EACEUpdateState::Current || State == EACEUpdateState::Error) && Now >= NextAutomaticCheck)
        return EACEAutoUpdateAction::Check;
    return EACEAutoUpdateAction::None;
}

EACEAutoUpdateAction UACEUpdateSubsystem::PollAutoUpdate(bool bVR)
{
    if (GIsEditor || FApp::IsUnattended()) return EACEAutoUpdateAction::None;
    const auto Action = TakeAutomaticAction(FPlatformTime::Seconds(), CanUseLobby());
    switch (Action)
    {
    case EACEAutoUpdateAction::Check: Check(true); break;
    case EACEAutoUpdateAction::Download: Download(); break;
    case EACEAutoUpdateAction::Install: Install(bVR); break;
    default: break;
    }
    return Action;
}

FString UACEUpdateSubsystem::CacheDirectory() const
{
#if PLATFORM_ANDROID
    if (JNIEnv* Env = FAndroidApplication::GetJavaEnv())
    {
        static jmethodID Method = FJavaWrapper::FindMethod(Env, FJavaWrapper::GameActivityClassID, "AndroidThunkJava_ACEUpdateDirectory", "()Ljava/lang/String;", false);
        return FJavaHelper::FStringFromLocalRef(Env, static_cast<jstring>(FJavaWrapper::CallObjectMethod(Env, FJavaWrapper::GameActivityThis, Method)));
    }
#endif
    return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Updates"));
}
FString UACEUpdateSubsystem::PayloadPath() const { return CacheDirectory() / (PLATFORM_ANDROID ? TEXT("update.apk") : PLATFORM_LINUX ? TEXT("update.tar.gz") : TEXT("update.exe")); }

void UACEUpdateSubsystem::Check(bool bAutomatic)
{
    if (IsBusy() || State == EACEUpdateState::Checking || !CanUseLobby()) return;
    const double Now = FPlatformTime::Seconds();
    if (bAutomatic && (GIsEditor || FApp::IsUnattended() || bAutoUpdatePaused
        || (bChecked && (!bAutoUpdateEnabled || Now < NextAutomaticCheck)))) return;
    ResetRequest(); bChecked = true; bAutoUpdatePaused = false; bPreviousInstallFailed = false;
    bAutoDownloadStarted = bAutoInstallStarted = false;
    NextAutomaticCheck = Now + 15 * 60;
    Release = {}; State = EACEUpdateState::Checking; Message = TEXT("Checking for updates...");
    const uint32 Ticket = Generation;
    auto Body = MakeShared<FACEUpdateStream, ESPMode::ThreadSafe>(65536); Stream = Body;
    Request = FHttpModule::Get().CreateRequest(); Request->SetURL(ACEUpdates::Feed().ManifestURL); Request->SetVerb(TEXT("GET"));
    Request->SetHeader(TEXT("Cache-Control"), TEXT("no-cache")); Request->SetTimeout(15.f);
    Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnGameThread);
    Request->SetResponseBodyReceiveStreamDelegateV2(FHttpRequestStreamDelegateV2::CreateLambda([Body](void* Data, int64& Length) { Body->Receive(Data, Length); }));
    Request->OnProcessRequestComplete().BindWeakLambda(this, [this, Ticket, Body](FHttpRequestPtr, FHttpResponsePtr Response, bool Success)
    {
        if (Ticket != Generation) return;
        Request.Reset(); Stream.Reset(); const bool Closed = Body->Close();
        if (!Success || !Closed || !Response || Response->GetResponseCode() != 200 || !ACEUpdates::IsTrustedResponseURL(ACEUpdates::Feed(), ACEUpdates::Feed().ManifestURL, Response->GetEffectiveURL()))
        { Fail(TEXT("Could not check for updates. You can still log in; try again later.")); return; }
        FString Error;
        const bool Mobile=PLATFORM_ANDROID && UACEMobileSettings::IsEnabled();
        if (!ACEUpdates::ParseManifest(Body->Text(), PLATFORM_ANDROID && !Mobile, Release, Error, PLATFORM_LINUX, Mobile)) { Fail(Error); return; }
        State = Release.Number > ACEClientBuild::ReleaseNumber ? EACEUpdateState::Available : EACEUpdateState::Current;
        Message = State == EACEUpdateState::Available ? FString::Printf(TEXT("Version %s is available (%.0f MB)."), *Release.Version, Release.Bytes / 1048576.) : TEXT("You have the latest version.");
    });
    if (!Request->ProcessRequest()) { Request.Reset(); Fail(TEXT("Could not check for updates. You can still log in.")); }
}

void UACEUpdateSubsystem::Download()
{
    if (IsBusy() || !CanUseLobby() || Release.Number <= ACEClientBuild::ReleaseNumber) return;
    ResetRequest(); State = EACEUpdateState::Downloading; Message = TEXT("Downloading update...");
    IFileManager::Get().MakeDirectory(*CacheDirectory(), true);
    uint64 Total = 0, Free = 0;
    if (FPlatformMisc::GetDiskTotalAndFreeSpace(CacheDirectory(), Total, Free) && Free < uint64(Release.Bytes) * 2 + 1073741824ull)
    { Fail(TEXT("Not enough free storage for the update. Free some space and try again.")); return; }
    if (IFileManager::Get().FileSize(*PayloadPath()) == Release.Bytes) { VerifyDownload(PayloadPath(), true); return; }
    const uint32 Ticket = Generation;
    auto Body = MakeShared<FACEUpdateStream, ESPMode::ThreadSafe>(Release.Bytes, PayloadPath() + TEXT(".part")); Stream = Body;
    Request = FHttpModule::Get().CreateRequest(); Request->SetURL(Release.DownloadURL()); Request->SetVerb(TEXT("GET")); Request->SetTimeout(1800.f);
    Request->SetHeader(TEXT("Accept-Encoding"), TEXT("identity"));
    Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnGameThread);
    Request->SetResponseBodyReceiveStreamDelegateV2(FHttpRequestStreamDelegateV2::CreateLambda([Body](void* Data, int64& Length) { Body->Receive(Data, Length); }));
    Request->OnProcessRequestComplete().BindWeakLambda(this, [this, Ticket, Body](FHttpRequestPtr, FHttpResponsePtr Response, bool Success)
    {
        if (Ticket != Generation) return;
        Request.Reset(); Stream.Reset(); const bool Closed = Body->Close();
        if (!Success || !Closed || !Response || Response->GetResponseCode() != 200 || !ACEUpdates::IsTrustedResponseURL(ACEUpdates::Feed(), Release.DownloadURL(), Response->GetEffectiveURL()) || Body->Received() != Release.Bytes)
        { Fail(TEXT("Download interrupted or incomplete. Choose Download update to retry.")); return; }
        VerifyDownload(PayloadPath() + TEXT(".part"), false);
    });
    if (!Request->ProcessRequest()) { Body->Close(); Request.Reset(); Fail(TEXT("Could not start the download. Please try again.")); }
}

void UACEUpdateSubsystem::VerifyDownload(const FString& Path, bool bCached)
{
    State = EACEUpdateState::Verifying; Message = TEXT("Verifying the downloaded update...");
    const uint32 Ticket = Generation; const FACEUpdateRelease Expected = Release;
    const TWeakObjectPtr<UACEUpdateSubsystem> Weak(this);
    Async(EAsyncExecution::ThreadPool, [Weak, Ticket, Expected, Path, bCached]
    {
        const bool Valid = ACEUpdates::VerifyFile(Path, Expected);
        AsyncTask(ENamedThreads::GameThread, [Weak, Ticket, Path, Valid, bCached]
        {
            auto* Self = Weak.Get(); if (!Self || Self->Generation != Ticket) return;
            if (!Valid)
            {
                IFileManager::Get().Delete(*Path, false, true);
                if (bCached) { Self->State = EACEUpdateState::Available; Self->Download(); }
                else Self->Fail(TEXT("The download failed verification. Nothing was installed. Please download again."));
                return;
            }
            if (!bCached && !IFileManager::Get().Move(*Self->PayloadPath(), *Path, true, true))
            { Self->Fail(TEXT("Could not save the update. Check storage and try again.")); return; }
            Self->State = EACEUpdateState::Ready;
            Self->Message = FString(TEXT("Update ready. ")) + ACEUpdates::InstallationNotice(PLATFORM_ANDROID, UACEMobileSettings::IsEnabled());
        });
    });
}

void UACEUpdateSubsystem::Install(bool bVR)
{
    if (State != EACEUpdateState::Ready || !CanUseLobby()) return;
    bAutoInstallStarted = true; // Manual attempts must not be repeated by the automatic poll either.
    bInstallVR = bVR;
    State = EACEUpdateState::InstallNotice;
    const double Now = FPlatformTime::Seconds();
    InstallAt = Now + 8.;
    AdvanceInstallNotice(Now); // Give the message time to render and be read before closing the game.
}

bool UACEUpdateSubsystem::AdvanceInstallNotice(double Now)
{
    if (State != EACEUpdateState::InstallNotice) return false;
    const int32 Seconds = FMath::Max(0, FMath::CeilToInt(InstallAt - Now));
    Message = FString::Printf(TEXT("Update starting in %d seconds.\n%s"), Seconds, ACEUpdates::InstallationNotice(PLATFORM_ANDROID, UACEMobileSettings::IsEnabled()));
    return Now >= InstallAt;
}

void UACEUpdateSubsystem::LaunchInstaller()
{
    if (State != EACEUpdateState::InstallNotice || !CanUseLobby()) return;
    State = EACEUpdateState::Ready; // A permission prompt may require another explicit attempt.
    if (GIsEditor || FApp::IsUnattended()) { Fail(TEXT("Install updates from the packaged game, not the editor or a test run.")); return; }
#if PLATFORM_ANDROID
    if (JNIEnv* Env = FAndroidApplication::GetJavaEnv())
    {
        static jmethodID Method = FJavaWrapper::FindMethod(Env, FJavaWrapper::GameActivityClassID, "AndroidThunkJava_ACEInstallUpdate", "(Ljava/lang/String;I)Ljava/lang/String;", false);
        const auto Path = FJavaHelper::ToJavaString(Env, PayloadPath());
        const FString Result = FJavaHelper::FStringFromLocalRef(Env, static_cast<jstring>(FJavaWrapper::CallObjectMethod(Env, FJavaWrapper::GameActivityThis, Method, *Path, Release.Number)));
        if (Result == TEXT("started")) { State = EACEUpdateState::Installing; Message = FString(TEXT("Installing update. ")) + ACEUpdates::InstallationNotice(true, UACEMobileSettings::IsEnabled()); }
        else if (Result == TEXT("permission")) Message = UACEMobileSettings::IsEnabled()
            ? TEXT("Allow AC:Unreal Mobile to install updates in Android settings, return to the app, then choose Install again.")
            : TEXT("Allow AC:VR to install updates in the headset settings, return here, then choose Install again.");
        else Message = UACEMobileSettings::IsEnabled()
            ? FString::Printf(TEXT("Android could not open the installer. Try again, or download the Android phone/tablet APK from %s."), *ACEUpdates::Feed().SiteName)
            : FString::Printf(TEXT("The headset could not open the installer. Try again, or use the USB updater from %s."), *ACEUpdates::Feed().SiteName);
        return;
    }
#elif PLATFORM_LINUX
    FString Root = FPaths::ConvertRelativePathToFull(FString(FPlatformProcess::BaseDir()) / TEXT("../../.."));
    FPaths::CollapseRelativeDirectories(Root);
    const FString Script = Root / TEXT("Update-Client.py");
    const FString Helper = CacheDirectory() / TEXT("Update-Client.py");
    const FString Result = CacheDirectory() / TEXT("linux-update-result.txt");
    const FString Python = TEXT("/usr/bin/python3");
    if (!FPaths::FileExists(Python))
    { Fail(TEXT("Automatic Linux updates require Python 3. Install python3, then try again.")); return; }
    // CreateProc tokenizes quoted arguments; reject delimiter characters rather
    // than passing an ambiguous path. No command shell is involved.
    for (const FString& Path : {Root, Helper, PayloadPath(), Result})
        if (Path.Contains(TEXT("\"")) || Path.Contains(TEXT("\n")) || Path.Contains(TEXT("\r")))
        { Fail(TEXT("Move the installation to a path without quotes or newlines before updating.")); return; }
    const FString Probe = Root / TEXT(".ac-update-write-check");
    if (!FPaths::FileExists(Root / TEXT("AC-Unreal.sh")) || !FFileHelper::SaveStringToFile(TEXT(""), *Probe))
    { Fail(TEXT("The installation folder is not writable. Move the game to a folder you own, then update.")); return; }
    IFileManager::Get().Delete(*Probe);
    if (IFileManager::Get().Copy(*Helper, *Script, true, true) != COPY_OK)
    { Fail(TEXT("The Linux update helper is missing. Install a complete release archive once to restore it.")); return; }
    const FString Args = FString::Printf(TEXT("\"%s\" --archive \"%s\" --sha256 %s --release %d --root \"%s\" --pid %u --result \"%s\""),
        *Helper, *PayloadPath(), *Release.Sha256, Release.Number, *Root, FPlatformProcess::GetCurrentProcessId(), *Result);
    auto Handle = FPlatformProcess::CreateProc(*Python, *Args, true, true, true, nullptr, 0, *CacheDirectory(), nullptr);
    if (!Handle.IsValid()) { Fail(TEXT("Could not start the Linux updater. Please try again.")); return; }
    FPlatformProcess::CloseProc(Handle); State = EACEUpdateState::Installing;
    FPlatformMisc::RequestExit(false); return;
#elif PLATFORM_WINDOWS
    const FString Root = FPaths::ConvertRelativePathToFull(FString(FPlatformProcess::BaseDir()) / TEXT("../../.."));
    const FString Script = Root / TEXT("Update-Client.exe");
    const FString Helper = CacheDirectory() / TEXT("Update-Client.exe");
    if (!FPaths::FileExists(Root / TEXT("ACUnreal.exe")) || IFileManager::Get().Copy(*Helper, *Script, true, true) != COPY_OK)
    { Fail(FString::Printf(TEXT("The update helper is missing. Please use the installer from %s."), *ACEUpdates::Feed().SiteName)); return; }
    // Wine installations may provide a PowerShell stub that starts without
    // running scripts. Keep update/restart in the existing Wine/Proton prefix.
    const FString Args = FString::Printf(TEXT("-Installer \"%s\" -ExpectedSha256 %s -InstallDirectory \"%s\" -GameProcessId %u -Mode %s"),
        *PayloadPath(), *Release.Sha256, *Root, FPlatformProcess::GetCurrentProcessId(), bInstallVR ? TEXT("VR") : TEXT("Desktop"));
    auto Handle = FPlatformProcess::CreateProc(*Helper, *Args, true, true, true, nullptr, 0, *CacheDirectory(), nullptr);
    if (!Handle.IsValid()) { Fail(TEXT("Could not start the updater. Please try again.")); return; }
    FPlatformProcess::CloseProc(Handle); State = EACEUpdateState::Installing;
    FPlatformMisc::RequestExit(false); return;
#endif
#if !PLATFORM_WINDOWS && !PLATFORM_LINUX
    Fail(TEXT("In-game installation is not available on this platform."));
#endif
}

void UACEUpdateSubsystem::PollInstall()
{
    if (State == EACEUpdateState::InstallNotice)
    {
        if (!CanUseLobby()) { Cancel(); return; }
        if (!AdvanceInstallNotice(FPlatformTime::Seconds())) return;
        LaunchInstaller();
    }
#if PLATFORM_ANDROID
    if (State != EACEUpdateState::Installing) return;
    if (JNIEnv* Env = FAndroidApplication::GetJavaEnv())
    {
        static jmethodID Method = FJavaWrapper::FindMethod(Env, FJavaWrapper::GameActivityClassID, "AndroidThunkJava_ACEUpdateStatus", "()Ljava/lang/String;", false);
        const FString Result = FJavaHelper::FStringFromLocalRef(Env, static_cast<jstring>(FJavaWrapper::CallObjectMethod(Env, FJavaWrapper::GameActivityThis, Method)));
        if (Result == TEXT("confirm")) Message = FString(UACEMobileSettings::IsEnabled()
            ? TEXT("Confirm the update in Android's installation window. ")
            : TEXT("Confirm the update in the headset's installation window. ")) + ACEUpdates::InstallationNotice(true, UACEMobileSettings::IsEnabled());
        else if (Result.StartsWith(TEXT("failed"))) { State = EACEUpdateState::Ready; Message = TEXT("Installation was cancelled or failed. Your current version is unchanged. You can try Install again."); }
    }
#endif
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUpdateNoticeTest, "ACE.Updates.InstallationNotice",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEUpdateNoticeTest::RunTest(const FString&)
{
    auto* Updater=NewObject<UACEUpdateSubsystem>(NewObject<UGameInstance>());
    Updater->Release.Number=ACEClientBuild::ReleaseNumber+1;
    Updater->State=EACEUpdateState::Verifying;
    Updater->Install(false);
    TestEqual(TEXT("An unverified download cannot start the notice or installation"),Updater->State,EACEUpdateState::Verifying);
    Updater->State=EACEUpdateState::Ready;
    const double Before=FPlatformTime::Seconds();
    Updater->Install(true);
    TestEqual(TEXT("Manual install first shows the notice without launching the OS installer"),Updater->State,EACEUpdateState::InstallNotice);
    TestTrue(TEXT("The notice allows eight seconds to read"),Updater->InstallAt>=Before+8.);
    TestTrue(TEXT("Login is blocked during the notice"),Updater->IsBusy());
    TestTrue(TEXT("VR restart mode survives deferred installation"),Updater->bInstallVR);
    const double Deadline=Updater->InstallAt;
    Updater->Install(false);
    TestTrue(TEXT("Duplicate presses do not reset the countdown or change VR mode"),Updater->InstallAt==Deadline && Updater->bInstallVR);
    TestFalse(TEXT("Installer cannot start before the notice deadline"),Updater->AdvanceInstallNotice(Deadline-.01));
    TestTrue(TEXT("Installer may start once the entire notice has elapsed"),Updater->AdvanceInstallNotice(Deadline));
    Updater->Cancel();
    TestEqual(TEXT("Cancelling the notice retains the verified payload"),Updater->State,EACEUpdateState::Ready);
    TestFalse(TEXT("A cancelled notice cannot launch later"),Updater->AdvanceInstallNotice(Deadline+60));
    TestFalse(TEXT("Cancelling allows the user to keep playing"),Updater->IsBusy());
    Updater->SetAutoUpdateEnabled(true);
    TestEqual(TEXT("Automatic installation uses the same entry point"),Updater->TakeAutomaticAction(Deadline,true),EACEAutoUpdateAction::Install);
    Updater->Install(false);
    TestEqual(TEXT("Automatic install also shows the notice"),Updater->State,EACEUpdateState::InstallNotice);
    TestFalse(TEXT("Desktop restart mode survives deferred installation"),Updater->bInstallVR);
    Updater->SetAutoUpdateEnabled(false);
    TestEqual(TEXT("Opting out cancels a pending automatic install"),Updater->State,EACEUpdateState::Ready);
    TestFalse(TEXT("Opt-out cannot leave a queued installation"),Updater->AdvanceInstallNotice(Deadline+60));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEAutoUpdateTest, "ACE.Updates.AutomaticLobbyPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEAutoUpdateTest::RunTest(const FString&)
{
    auto* Recovered=NewObject<UACEUpdateSubsystem>(NewObject<UGameInstance>());
    Recovered->bPreviousInstallFailed=true;
    Recovered->Fail(TEXT("Linux update failed: simulated failure"));
    Recovered->SetAutoUpdateEnabled(true);
    TestEqual(TEXT("Saved auto-update preference cannot retry a failed installation on restart"),
        Recovered->TakeAutomaticAction(100,true),EACEAutoUpdateAction::None);
    auto* Updater=NewObject<UACEUpdateSubsystem>(NewObject<UGameInstance>());
    Updater->Release.Number=ACEClientBuild::ReleaseNumber+1;
    Updater->State=EACEUpdateState::Available;
    TestFalse(TEXT("Automatic updates default off"),Updater->IsAutoUpdateEnabled());
    TestEqual(TEXT("Available releases wait for consent by default"),Updater->TakeAutomaticAction(100,true),EACEAutoUpdateAction::None);
    Updater->SetAutoUpdateEnabled(true);
    TestEqual(TEXT("An available update cannot download after login begins"),Updater->TakeAutomaticAction(100,false),EACEAutoUpdateAction::None);
    TestEqual(TEXT("Opt-in downloads from the launcher"),Updater->TakeAutomaticAction(100,true),EACEAutoUpdateAction::Download);
    TestEqual(TEXT("A download is only started once"),Updater->TakeAutomaticAction(100,true),EACEAutoUpdateAction::None);
    Updater->State=EACEUpdateState::Verifying;
    TestEqual(TEXT("Unverified payloads never auto-install"),Updater->TakeAutomaticAction(100,true),EACEAutoUpdateAction::None);
    Updater->State=EACEUpdateState::Ready;
    TestEqual(TEXT("A ready update cannot install during gameplay"),Updater->TakeAutomaticAction(100,false),EACEAutoUpdateAction::None);
    TestEqual(TEXT("Verified updates install in the launcher"),Updater->TakeAutomaticAction(100,true),EACEAutoUpdateAction::Install);
    TestEqual(TEXT("Quest permission dialog does not repeat while Ready"),Updater->TakeAutomaticAction(101,true),EACEAutoUpdateAction::None);
    Updater->State=EACEUpdateState::Installing;
    TestEqual(TEXT("An active installer is not interrupted"),Updater->TakeAutomaticAction(102,true),EACEAutoUpdateAction::None);
    Updater->State=EACEUpdateState::Ready; // Android returns here on OS cancellation/failure.
    TestEqual(TEXT("Cancelling the OS installer does not open it again"),Updater->TakeAutomaticAction(103,true),EACEAutoUpdateAction::None);
    Updater->Cancel();
    TestTrue(TEXT("Cancel retains the saved opt-in for next launch"),Updater->IsAutoUpdateEnabled());
    Updater->SetAutoUpdateEnabled(true); // Recreating the launcher must preserve this session's pause.
    TestEqual(TEXT("Cancel remains paused when the launcher is rebuilt"),Updater->TakeAutomaticAction(2000,true),EACEAutoUpdateAction::None);
    Updater->SetAutoUpdateEnabled(false); Updater->SetAutoUpdateEnabled(true);
    TestEqual(TEXT("Explicit re-enable permits another attempt"),Updater->TakeAutomaticAction(2000,true),EACEAutoUpdateAction::Download);
    Updater->State=EACEUpdateState::Verifying;
    const uint32 Ticket=Updater->Generation;
    Updater->SetAutoUpdateEnabled(false);
    TestTrue(TEXT("Opt-out cancels automatic verification and invalidates its callback"),!Updater->IsBusy() && Updater->Generation>Ticket);
    Updater->SetAutoUpdateEnabled(true);
    Updater->Fail(TEXT("Fixture: invalid download"));
    TestEqual(TEXT("Failures cannot trigger an automatic retry loop"),Updater->TakeAutomaticAction(4000,true),EACEAutoUpdateAction::None);
    Updater->SetAutoUpdateEnabled(false); Updater->SetAutoUpdateEnabled(true);
    TestEqual(TEXT("Explicit re-enable after failure starts a fresh check"),Updater->TakeAutomaticAction(4000,true),EACEAutoUpdateAction::Check);
    Updater->Release.Number=ACEClientBuild::ReleaseNumber;
    Updater->State=EACEUpdateState::Ready;
    TestEqual(TEXT("The installed version is never reinstalled"),Updater->TakeAutomaticAction(4000,true),EACEAutoUpdateAction::None);
    Updater->State=EACEUpdateState::Current; Updater->NextAutomaticCheck=4900;
    TestEqual(TEXT("Current versions wait for the polling interval"),Updater->TakeAutomaticAction(4899,true),EACEAutoUpdateAction::None);
    TestEqual(TEXT("Current versions recheck without user intervention"),Updater->TakeAutomaticAction(4900,true),EACEAutoUpdateAction::Check);
    TestEqual(TEXT("Periodic checks do not run during gameplay"),Updater->TakeAutomaticAction(4900,false),EACEAutoUpdateAction::None);
    Updater->State=EACEUpdateState::Checking;
    TestEqual(TEXT("A manifest request cannot overlap another check"),Updater->TakeAutomaticAction(5000,true),EACEAutoUpdateAction::None);
    Updater->SetAutoUpdateEnabled(false); Updater->State=EACEUpdateState::Ready;
    Updater->Release.Number=ACEClientBuild::ReleaseNumber+1;
    TestEqual(TEXT("Turning the checkbox off leaves installation manual"),Updater->TakeAutomaticAction(5000,true),EACEAutoUpdateAction::None);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUpdateManifestTest, "ACE.Updates.ManifestIntegrityAndCancellation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEUpdateManifestTest::RunTest(const FString&)
{
    const FString Hash=TEXT("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"); // SHA-256 of abc
    const FString Json=FString::Printf(TEXT("{\"version\":74,\"windowsVersion\":\"2026.09.25.80\",\"questVersion\":\"2026.09.25.quest.74\",\"updates\":{\"schema\":1,\"windows\":{\"file\":\"AC-Unreal-Setup-v74.exe\",\"bytes\":3,\"sha256\":\"%s\"},\"quest\":{\"file\":\"AC-VR-Quest-v74.apk\",\"bytes\":3,\"sha256\":\"%s\"}}}"),*Hash,*Hash);
    FACEUpdateRelease Win, Quest; FString Error;
    TestTrue(TEXT("Windows release parses"),ACEUpdates::ParseManifest(Json,false,Win,Error));
    TestTrue(TEXT("Quest direct APK parses"),ACEUpdates::ParseManifest(Json,true,Quest,Error));
    const FString LinuxJson=Json.Replace(TEXT("windowsVersion"),TEXT("linuxVersion"))
        .Replace(TEXT("\"windows\":"),TEXT("\"linux\":"))
        .Replace(TEXT("AC-Unreal-Setup-v74.exe"),TEXT("AC-Unreal-Linux-v74.tar.gz"));
    FACEUpdateRelease Linux;
    TestTrue(TEXT("Linux selects the native archive"),ACEUpdates::ParseManifest(LinuxJson,false,Linux,Error,true));
    TestEqual(TEXT("Linux download stays on the configured publisher"),Linux.DownloadURL(),ACEUpdates::FormatURL(ACEUpdates::Feed().DownloadURLFormat,74,TEXT("AC-Unreal-Linux-v74.tar.gz")));
    TestFalse(TEXT("Linux cannot select a Windows installer"),ACEUpdates::ParseManifest(Json,false,Linux,Error,true));
    TestFalse(TEXT("Windows cannot select a Linux archive"),ACEUpdates::ParseManifest(LinuxJson,false,Linux,Error));
    TestFalse(TEXT("Linux rejects a renamed Windows payload"),ACEUpdates::ParseManifest(LinuxJson.Replace(TEXT("AC-Unreal-Linux-v74.tar.gz"),TEXT("AC-Unreal-Setup-v74.exe")),false,Linux,Error,true));
    TestEqual(TEXT("APK uses the configured HTTPS publisher"),Quest.DownloadURL(),ACEUpdates::FormatURL(ACEUpdates::Feed().DownloadURLFormat,74,TEXT("AC-VR-Quest-v74.apk")));
    TestTrue(TEXT("The configured download address is https"),Quest.DownloadURL().StartsWith(TEXT("https://")));
    for(const FString& Bad:TArray<FString>{Json.Replace(TEXT("AC-Unreal-Setup-v74.exe"),TEXT("../evil.exe")),
        Json.Replace(TEXT("AC-Unreal-Setup-v74.exe"),TEXT("https://other.invalid/a.exe")),
        Json.Replace(TEXT("\"version\":74"),TEXT("\"version\":74.5")),
        Json.Replace(TEXT("\"bytes\":3"),TEXT("\"bytes\":2147483649")),
        Json.Replace(TEXT("\"bytes\":3"),TEXT("\"bytes\":-1")),
        Json.Replace(TEXT("\"schema\":1"),TEXT("\"schema\":2")),
        Json.Replace(*Hash,TEXT("abc")),FString(TEXT("{\"version\":74}"))})
    { FACEUpdateRelease Invalid; TestFalse(TEXT("Malformed or unsafe metadata is rejected"),ACEUpdates::ParseManifest(Bad,false,Invalid,Error)); }
    const FString Path=FPaths::ProjectSavedDir()/TEXT("Automation/Updates/fixture.bin");
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path),true);
    ON_SCOPE_EXIT { IFileManager::Get().Delete(*Path,false,true); };
    uint8 Data[]={'a','b','c'};
    auto Body=MakeShared<FACEUpdateStream,ESPMode::ThreadSafe>(3,Path);
    int64 Length=3; Body->Receive(Data,Length); TestTrue(TEXT("Streaming write closes"),Body->Close());
    TestTrue(TEXT("Known SHA-256 passes without loading file into memory"),ACEUpdates::VerifyFile(Path,Win));
    Win.Bytes=4; TestFalse(TEXT("Truncation rejected"),ACEUpdates::VerifyFile(Path,Win)); Win.Bytes=3;
    auto Overflow=MakeShared<FACEUpdateStream,ESPMode::ThreadSafe>(2); Length=3; Overflow->Receive(Data,Length);
    TestEqual(TEXT("Oversized responses abort the stream"),Length,int64(0)); TestFalse(TEXT("Overflow fails completion"),Overflow->Close());
    auto Cancelled=MakeShared<FACEUpdateStream,ESPMode::ThreadSafe>(3); Cancelled->Close(); Length=3; Cancelled->Receive(Data,Length);
    TestEqual(TEXT("Late writes after cancellation cannot reach a new download"),Length,int64(0));
    Data[2]='d'; FFileHelper::SaveArrayToFile(TArrayView<const uint8>(Data,3),*Path);
    TestFalse(TEXT("Same-sized corrupt payload rejected"),ACEUpdates::VerifyFile(Path,Win));
    auto* Updater=NewObject<UACEUpdateSubsystem>(NewObject<UGameInstance>()); Updater->Release.Number=ACEClientBuild::ReleaseNumber-1;
    Updater->State=EACEUpdateState::Available; Updater->Download();
    TestFalse(TEXT("Old releases never start a download"),Updater->IsBusy());
    Updater->State=EACEUpdateState::Downloading; const uint32 Before=Updater->Generation; Updater->Cancel();
    TestTrue(TEXT("Cancelling invalidates queued completion callbacks"),Updater->Generation>Before && !Updater->IsBusy());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUpdateFeedConfigTest, "ACE.Updates.FeedConfig",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEUpdateFeedConfigTest::RunTest(const FString&)
{
    auto Read = [](const TMap<FString, FString>& Values, const TArray<FString>& Hosts)
    {
        return ACEUpdates::ReadFeed(
            [&Values](const TCHAR* Key, FString& Value) { if (const FString* Found = Values.Find(Key)) { Value = *Found; return true; } return false; },
            [&Hosts](const TCHAR*, TArray<FString>& Out) { Out = Hosts; });
    };
    const ACEUpdates::FFeed Stock = Read({}, {});
    const ACEUpdates::FFeed Defaults;
    TestEqual(TEXT("No config keeps the stock feed"), Stock.ManifestURL, FString(TEXT("https://thwargle.com/assets/ac/release.json")));
    TestEqual(TEXT("No config keeps the stock download address"), ACEUpdates::FormatURL(Stock.DownloadURLFormat, 74, TEXT("AC-Unreal-Setup-v74.exe")),
        FString(TEXT("https://thwargle.com/downloads/ac/v74/AC-Unreal-Setup-v74.exe")));
    TestEqual(TEXT("No config allows no redirects"), Stock.RedirectHosts.Num(), 0);

    const ACEUpdates::FFeed Fork = Read({
        {TEXT("ManifestURL"), TEXT(" https://raw.githubusercontent.com/Example/Fork/feed/release.json ")},
        {TEXT("DownloadURLFormat"), TEXT("https://github.com/Example/Fork/releases/download/v{number}/{file}")},
        {TEXT("ReleaseNotesURLFormat"), TEXT("https://github.com/Example/Fork/releases/tag/v{number}")},
        {TEXT("DownloadPageURL"), TEXT("https://github.com/Example/Fork/releases/latest")},
        {TEXT("SiteName"), TEXT("github.com/Example/Fork")}},
        {TEXT("Release-Assets.GitHubUserContent.com"), TEXT("bad host/"), TEXT("")});
    TestEqual(TEXT("A fork can set its own feed"), Fork.ManifestURL, FString(TEXT("https://raw.githubusercontent.com/Example/Fork/feed/release.json")));
    TestEqual(TEXT("A fork can set its own download address"), ACEUpdates::FormatURL(Fork.DownloadURLFormat, 17001, TEXT("AC-Unreal-Setup-v17001.exe")),
        FString(TEXT("https://github.com/Example/Fork/releases/download/v17001/AC-Unreal-Setup-v17001.exe")));
    TestEqual(TEXT("Release notes follow the fork"), ACEUpdates::FormatURL(Fork.ReleaseNotesURLFormat, 17001), FString(TEXT("https://github.com/Example/Fork/releases/tag/v17001")));
    TestEqual(TEXT("The help text names the fork's site"), Fork.SiteName, FString(TEXT("github.com/Example/Fork")));
    TestTrue(TEXT("Only valid redirect hosts are kept, lower-cased"), Fork.RedirectHosts == TArray<FString>{TEXT("release-assets.githubusercontent.com")});

    const ACEUpdates::FFeed Unsafe = Read({
        {TEXT("ManifestURL"), TEXT("http://example.invalid/release.json")},
        {TEXT("DownloadURLFormat"), TEXT("https://example.invalid/v{number}/fixed.exe")},
        {TEXT("ReleaseNotesURLFormat"), TEXT("file:///C:/notes.md")},
        {TEXT("DownloadPageURL"), TEXT("https://exa mple.invalid/")}}, {});
    TestEqual(TEXT("Plain http is refused"), Unsafe.ManifestURL, Defaults.ManifestURL);
    TestEqual(TEXT("A download address without {file} is refused"), Unsafe.DownloadURLFormat, Defaults.DownloadURLFormat);
    TestEqual(TEXT("Non-web release notes are refused"), Unsafe.ReleaseNotesURLFormat, Defaults.ReleaseNotesURLFormat);
    TestEqual(TEXT("Addresses with spaces are refused"), Unsafe.DownloadPageURL, Defaults.DownloadPageURL);

    const FString Asked = TEXT("https://github.com/Example/Fork/releases/download/v17001/AC-Unreal-Setup-v17001.exe");
    TestTrue(TEXT("The requested address is trusted"), ACEUpdates::IsTrustedResponseURL(Stock, Asked, Asked));
    TestFalse(TEXT("Without redirect hosts, a redirect is refused"), ACEUpdates::IsTrustedResponseURL(Stock, Asked, TEXT("https://release-assets.githubusercontent.com/a")));
    TestTrue(TEXT("A redirect to an allowed host is trusted"), ACEUpdates::IsTrustedResponseURL(Fork, Asked, TEXT("https://release-assets.githubusercontent.com/github-production-release-asset/1?sig=x")));
    TestFalse(TEXT("A redirect to another host is refused"), ACEUpdates::IsTrustedResponseURL(Fork, Asked, TEXT("https://evil.invalid/a.exe")));
    TestFalse(TEXT("A look-alike host is refused"), ACEUpdates::IsTrustedResponseURL(Fork, Asked, TEXT("https://release-assets.githubusercontent.com.evil.invalid/a")));
    TestFalse(TEXT("A host hidden behind user info is refused"), ACEUpdates::IsTrustedResponseURL(Fork, Asked, TEXT("https://release-assets.githubusercontent.com@evil.invalid/a")));
    TestFalse(TEXT("A plain-http redirect is refused"), ACEUpdates::IsTrustedResponseURL(Fork, Asked, TEXT("http://release-assets.githubusercontent.com/a")));
    return true;
}
#endif
