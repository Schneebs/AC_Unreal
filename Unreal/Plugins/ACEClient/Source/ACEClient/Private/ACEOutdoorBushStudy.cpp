#include "ACEOutdoorBushStudy.h"

#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

#if WITH_EDITORONLY_DATA
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTwoSidedSign.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

namespace ACEOutdoorBushStudy
{
	bool IsEnabled()
	{
		static const bool bEnabled = WITH_EDITOR && FParse::Param(FCommandLine::Get(), TEXT("ACEOutdoorBushStudy"));
		return bEnabled;
	}

	float SpeciesForSurface(uint32 SurfaceId)
	{
		// These stock Portal DAT surfaces are confined to the listed bush setups,
		// their small variants, and the associated reduced-detail GfxObjs.
		switch (SurfaceId)
		{
		case 0x08000007u: return 1.f; // Pink 020007A2, GfxObj 01003775–01003786.
		case 0x08000008u: return 2.f; // Purple 020007A3/02001293, GfxObj 01003787 and 010036D4.
		case 0x08000009u: return 3.f; // Yellow 020007A4/02001294, GfxObj 0100378A and 010036D5.
		case 0x080011D2u: return 4.f; // Woody 020002F3–020002F5/02001003, e.g. GfxObj 01000D1C.
		default: return 0.f;
		}
	}

#if WITH_EDITORONLY_DATA
	UMaterialExpression* WireMaterial(UMaterial* Material, UMaterialEditorOnlyData* Editor,
		UMaterialExpressionTextureSampleParameter2D* Sample, UMaterialExpression* Albedo)
	{
		auto& Expressions = Editor->ExpressionCollection;
		auto* Species = NewObject<UMaterialExpressionScalarParameter>(Material);
		Species->ParameterName = SpeciesParameter;
		Species->DefaultValue = 0.f;

		auto* Position = NewObject<UMaterialExpressionWorldPosition>(Material);
		Position->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		auto* Normal = NewObject<UMaterialExpressionVertexNormalWS>(Material);
		auto* Facing = NewObject<UMaterialExpressionTwoSidedSign>(Material);

		auto* Image = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		Image->ParameterName = Sample->ParameterName;
		Image->Texture = Sample->Texture;
		Image->SamplerType = Sample->SamplerType;

		auto* Finish = NewObject<UMaterialExpressionCustom>(Material);
		Finish->Description = TEXT("Bush leaf clusters");
		Finish->OutputType = CMOT_Float3;
		Finish->IncludeFilePaths.Add(TEXT("/ACERetail/OutdoorBushStudy.ush"));
		auto& Relief = Finish->AdditionalOutputs.AddDefaulted_GetRef();
		Relief.OutputName = TEXT("LeafNormal");
		Relief.OutputType = CMOT_Float3;
		Finish->RebuildOutputs();

		auto AddInput = [Finish](const TCHAR* Name, UMaterialExpression* Source, int32 Output = 0)
		{
			auto& Input = Finish->Inputs.AddDefaulted_GetRef();
			Input.InputName = Name;
			Input.Input.Connect(Output, Source);
		};
		AddInput(TEXT("Paint"), Albedo);
		AddInput(TEXT("Alpha"), Sample, 4);
		AddInput(TEXT("World"), Position);
		AddInput(TEXT("VertexNormal"), Normal);
		AddInput(TEXT("Facing"), Facing);
		AddInput(TEXT("Species"), Species);
		AddInput(TEXT("Image"), Image);
		AddInput(TEXT("UV"), Sample->Coordinates.Expression, Sample->Coordinates.OutputIndex);

		if (Editor->Normal.Expression)
		{
			// The tree study already has an explicit world-space normal.
			AddInput(TEXT("PriorNormal"), Editor->Normal.Expression, Editor->Normal.OutputIndex);
			Finish->Code = TEXT("LeafNormal = PriorNormal; ");
		}
		else
		{
			// Match the default tangent-space normal's sidedness for other masked scenery.
			Finish->Code = TEXT("LeafNormal = normalize(VertexNormal) * Facing; ");
		}
		Finish->Code += TEXT("[branch] if (Species < .5) return Paint; ")
			TEXT("return ACEOutdoorBushFinish(Paint, Alpha, World, VertexNormal * Facing, UV, ")
			TEXT("Species, Image, ImageSampler, LeafNormal);");

		for (UMaterialExpression* Expression : TArray<UMaterialExpression*>{Species, Position, Normal, Facing, Image, Finish})
			Expressions.AddExpression(Expression);

		Material->bTangentSpaceNormal = false;
		Editor->Normal.Connect(1, Finish);
		return Finish;
	}
#endif
}
