#include "ACEWorldBakeEditor.h"
#include "ACEPrepareRuntimeMaterialsCommandlet.h"
#include "Misc/CoreDelegates.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY(LogACEWorldBakeEd);

class FACEWorldBakeEditorModule : public FDefaultGameModuleImpl
{
	FDelegateHandle CookHandle;
public:
	virtual void StartupModule() override
	{
		CookHandle = FCoreDelegates::OnCommandletPreMain.AddLambda([]
		{
			// Run before asset discovery, also for packaging launched from the editor.
			// Multi-process workers consume the assets saved by the cook director.
			if (IsRunningCookCommandlet() && !FParse::Param(FCommandLine::Get(), TEXT("CookWorker")))
			{
				if (!UACEPrepareRuntimeMaterialsCommandlet::PrepareMaterials())
					UE_LOG(LogACEWorldBakeEd, Fatal, TEXT("ACE runtime shader preparation failed; see preceding errors"));
			}
		});
	}
	virtual void ShutdownModule() override
	{
		FCoreDelegates::OnCommandletPreMain.Remove(CookHandle);
	}
};

IMPLEMENT_GAME_MODULE(FACEWorldBakeEditorModule, ACEWorldBakeEditor);
