#pragma once

#include "Dat/ACESetupMeshBuilder.h"

// Retail CPolygon / D3DPolyRender::ConstructMesh drawing semantics, shared by
// environment cells and GfxObj parts. Materials must cull back faces: each
// authored side has its own winding, normal, UVs and surface.
namespace ACEPolygonMeshBuilder
{
    // Valid for one part of one appearance. Its distance models share the
    // close model's surface table, texture replacements and original palette.
    struct FPartSurfaces
    {
        TMap<uint32, FACEDatDecodedSurface> Resolved;
        TSet<uint32> Failed;
    };

    void Append(const TMap<uint16, FACEDatPolygon>& Polygons,
        const TMap<uint16, FACEDatSWVertex>& Vertices, const TArray<uint32>& Surfaces,
        FACEDatTextureResolver* Textures, int32 PartIndex, const FACEObjDesc* Appearance,
        float WorldScale, TArray<FACEBuiltMeshSection>& OutSections, FPartSurfaces* Shared = nullptr,
        const TSet<uint16>* Apertures = nullptr);
}
