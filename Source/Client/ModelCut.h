// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "ModelAnimationData.h"
#include "Rendering.h"

FO_BEGIN_NAMESPACE

// One mesh in its own bind space; indices address Vertices and form a triangle list
struct ModelCutGeometry
{
    vector<Vertex3D> Vertices {};
    vector<vindex_t> Indices {};
};

// Removes what lies inside the unit sphere or the -1..1 cube that mesh_to_unit maps mesh positions into.
// Returns whether the geometry changed
auto CutModelGeometryVolume(ModelCutGeometry& geometry, ModelCutShapeKind kind, const mat44& mesh_to_unit) -> bool;

// Splits the skin along half of the subtree weight and binds every vertex to its own side only; the flags are
// indexed by mesh blend index. Returns whether the geometry changed
auto SeverModelGeometry(ModelCutGeometry& geometry, const vector<bool>& subtree_skin_bones) -> bool;

// Drops the vertices that no triangle references anymore
void CompactModelCutGeometry(ModelCutGeometry& geometry);

FO_END_NAMESPACE

#endif
