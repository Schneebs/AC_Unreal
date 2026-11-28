"""Run with UnrealEditor-Cmd -run=pythonscript and PythonScriptPlugin,GeometryScripting enabled."""
import math
from pathlib import Path

import unreal as ue


dest = "/Game/ACE/FacilityTest"
editor = ue.EditorAssetLibrary
tools = ue.AssetToolsHelpers.get_asset_tools()
graph = ue.MaterialEditingLibrary
prop = ue.MaterialProperty
editor.make_directory(dest)


def texture():
    task = ue.AssetImportTask()
    task.filename = str(Path(__file__).resolve().with_name("FacilityOak.png"))
    task.destination_path = dest
    task.automated = task.replace_existing = task.save = True
    tools.import_asset_tasks([task])
    return editor.load_asset(dest + "/FacilityOak")


def material(name):
    path = dest + "/" + name
    mat = editor.load_asset(path) if editor.does_asset_exist(path) else tools.create_asset(
        name, dest, ue.Material, ue.MaterialFactoryNew())
    graph.delete_all_material_expressions(mat)
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    return mat


def node(mat, kind, x, y, **values):
    expr = graph.create_material_expression(mat, getattr(ue, "MaterialExpression" + kind), x, y)
    for key, value in values.items():
        expr.set_editor_property(key, value)
    return expr


def connect(src, dst, pin, out=""):
    assert graph.connect_material_expressions(src, out, dst, pin)


wood = material("M_FacilityOak")
grain = node(wood, "TextureSample", -800, 0, texture=texture())
assert graph.connect_material_property(grain, "RGB", prop.MP_BASE_COLOR)
rough = node(wood, "Constant", -280, 210, r=0.48)
graph.connect_material_property(rough, "", prop.MP_ROUGHNESS)
# The arrival room uses an authored ambient fill. Give the wood a little bounce even
# with dynamic lighting disabled, plus a broad grazing highlight on the rounded rim.
rim = node(wood, "Fresnel", -800, 370, exponent=3.5, base_reflect_fraction=0.02)
sheen = node(wood, "Multiply", -575, 370, const_b=0.11)
connect(rim, sheen, "A")
fill = node(wood, "Add", -370, 365, const_b=0.30)
connect(sheen, fill, "A")
bounce = node(wood, "Multiply", -150, 360)
connect(grain, bounce, "A", "RGB")
connect(fill, bounce, "B")
graph.connect_material_property(bounce, "", prop.MP_EMISSIVE_COLOR)

shadow = material("M_FacilityFootShadow")
shadow.set_editor_property("blend_mode", ue.BlendMode.BLEND_TRANSLUCENT)
shadow.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
uv = node(shadow, "TextureCoordinate", -700, 0)
center = node(shadow, "Constant2Vector", -700, 160, r=.5, g=.5)
distance = node(shadow, "Distance", -500, 0)
connect(uv, distance, "A")
connect(center, distance, "B")
radius = node(shadow, "Multiply", -335, 0, const_b=2.0)
connect(distance, radius, "A")
falloff = node(shadow, "OneMinus", -165, 0)
connect(radius, falloff, "")
fade = node(shadow, "Saturate", 0, 0)
connect(falloff, fade, "")
opacity = node(shadow, "Multiply", 160, 0, const_b=0.49)
connect(fade, opacity, "A")
graph.connect_material_property(opacity, "", prop.MP_OPACITY)
for mat in (wood, shadow):
    graph.recompile_material(mat)
    editor.save_loaded_asset(mat, False)


class Surface:
    def __init__(self):
        self.points, self.normals, self.uvs, self.tris = [], [], [], []

    def vertex(self, point, normal, uv):
        index = len(self.points)
        self.points.append(ue.Vector(*point))
        self.normals.append(ue.Vector(*normal))
        self.uvs.append(ue.Vector2D(*uv))
        return index

    def tri(self, a, b, c):
        self.tris.append(ue.IntVector(a, c, b))  # UE faces clockwise

    def append(self, mesh, slot):
        buffers = ue.GeometryScriptSimpleMeshBuffers()
        buffers.vertices, buffers.normals, buffers.uv0 = self.points, self.normals, self.uvs
        buffers.triangles = self.tris
        mesh.append_buffers_to_mesh(buffers, material_id=slot)


board, contacts = Surface(), Surface()


def rounded_ring(cx, cy, hx, hy, radius):
    result = []
    for q, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        for i in range(5):
            theta = math.pi * (q + i / 4) / 2
            nx, ny = math.cos(theta), math.sin(theta)
            result.append((cx + sx*(hx-radius) + radius*nx, cy + sy*(hy-radius) + radius*ny, nx, ny))
    return result


def timber(bottom, top, z0, z1, corner, bevel, is_top):
    rings = []
    # Cross sections follow a quarter circle at each lip, preserving the original outside dimensions.
    for end, pitch in [(0, a) for a in (-90, -60, -30, 0)] + [(1, a) for a in (0, 30, 60, 90)]:
        s, c = math.sin(math.radians(pitch)), math.cos(math.radians(pitch))
        z = (z1-bevel if end else z0+bevel) + bevel*s
        t = (z-z0)/(z1-z0)
        cx, cy, hx, hy = (a*(1-t)+b*t for a, b in zip(bottom, top))
        inset = bevel*(1-c)
        rings.append([(x,y,z,nx*c,ny*c,s) for x,y,nx,ny in
                      rounded_ring(cx,cy,hx-inset,hy-inset,corner-inset)])
    for lower, upper in zip(rings, rings[1:]):
        for i in range(len(lower)):
            j = (i+1) % len(lower)
            along_x = abs(lower[j][0]-lower[i][0]) >= abs(lower[j][1]-lower[i][1])
            ids = []
            for x,y,z,nx,ny,nz in (lower[i],lower[j],upper[j],upper[i]):
                if is_top:
                    u = .5-x/182 if along_x else .5+y/148
                    v = .44+(z1-z)/100
                else:
                    u,v = (z1-z)/(z1-z0), (.22+x/100 if along_x else .48+y/100)
                ids.append(board.vertex((x,y,z),(nx,ny,nz),(u,v)))
            board.tri(ids[0],ids[1],ids[2])
            board.tri(ids[0],ids[2],ids[3])
    for ring, up, xy in ((rings[0],False,bottom),(rings[-1],True,top)):
        nx = (0,0,1 if up else -1)
        def cap(x,y):
            return board.vertex((x,y,ring[0][2]),nx,(.5-x/182,.5-y/148))
        center_id = cap(*xy[:2])
        ids = [cap(v[0],v[1]) for v in ring]
        for i, a in enumerate(ids):
            b = ids[(i+1)%len(ids)]
            board.tri(center_id, a if up else b, b if up else a)


# Setup 0200011F, part 010006BA. Measurements and taper are in DAT-local cm.
timber((0,0,91,40),(0,0,91,40),79.2175,92,3.2,1.65,True)
for sx in (-1,1):
    for sy in (-1,1):
        x, y = sx*66, sy*27
        timber((x,y,6,5),(sx*62,sy*24,10,8),0,79.2175,1.3,.65,False)
        ids = [contacts.vertex((x+dx*17,y+dy*15,.32),(0,0,1),((dx+1)/2,(dy+1)/2))
               for dx,dy in ((-1,-1),(1,-1),(1,1),(-1,1))]
        contacts.tri(ids[0],ids[1],ids[2])
        contacts.tri(ids[0],ids[2],ids[3])

mesh = ue.DynamicMesh()
board.append(mesh, 0)
contacts.append(mesh, 1)
path = dest + "/SM_FacilityTable"
if editor.does_asset_exist(path):
    static = editor.load_asset(path)
    opts = ue.GeometryScriptCopyMeshToAssetOptions()
    opts.enable_recompute_normals = False
    ue.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(mesh, static, opts, ue.GeometryScriptMeshWriteLOD())
else:
    opts = ue.GeometryScriptCreateNewStaticMeshAssetOptions()
    opts.enable_collision = False
    opts.enable_recompute_tangents = True
    static, outcome = ue.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(mesh, path, opts)
    assert outcome == ue.GeometryScriptOutcomePins.SUCCESS
static.set_editor_property("static_materials", [ue.StaticMaterial(wood,"Oak"),ue.StaticMaterial(shadow,"FootShadow")])
assert editor.save_loaded_asset(static, False)
ue.log("Facility table asset saved with %d wood triangles and %d shadow triangles" % (len(board.tris),len(contacts.tris)))
