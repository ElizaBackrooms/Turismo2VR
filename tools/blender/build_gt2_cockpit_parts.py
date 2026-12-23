"""
GT2 Custom Cockpit Parts Pack Builder (Blender 5.1.2)
Exports `app/src/main/assets/cockpit/gt2_cockpit_parts.glb` (<= 2.5 MB) containing:
- 16 Mirror Charms (CHARM_01..CHARM_16): cord top pivot at (0,0,0), hanging -Y glTF (-Z Blender), length ~0.11..0.14m
- 4 Custom Center Switch Panels (SWITCH_*): centered at (0,0,0), facing +Z glTF (-Y Blender), ~0.17m x 0.13m
- 5 Custom Shift Knobs (KNOB_*): bottom stem at (0,0,0), extending +Y glTF (+Z Blender)
- 4 Toggleable Dash Add-Ons (ADDON_*): centered at (0,0,0), ADDON_SHIFT_LIGHT_BAR has uv.x=0.7 on 7 LEDs
- 1 Modular Roll Cage (ROLL_CAGE_FIA): normalized cockpit glTF space X[-0.75,0.75], Y[0.24,1.24], Z[-0.50,0.95]
"""

from __future__ import annotations

import json
import math
import os
import struct
from pathlib import Path

import bmesh
import bpy
from mathutils import Euler, Matrix, Vector

OUT_GLB = Path(r"c:\Users\flowp\gt2\Turismo2VR\app\src\main\assets\cockpit\gt2_cockpit_parts.glb")
OUT_QA_DIR = Path(r"C:\Users\flowp\.gemini\antigravity\brain\f4828fbb-9287-496b-88ce-c7508d8b4b9f")


def g2b(gx: float, gy: float, gz: float) -> Vector:
    """Convert glTF (+X right, +Y up, +Z back) to Blender (+X right, +Y fwd, +Z up)."""
    return Vector((gx, -gz, gy))


def reset_scene() -> bpy.types.Scene:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE"
    scene.render.resolution_x = 1440
    scene.render.resolution_y = 900
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "AgX - Medium High Contrast"
    return scene


def _pbr_mat(name: str, rgba, metallic: float = 0.0, roughness: float = 0.45,
             coat: float = 0.0, emissive=None, emit_strength: float = 0.0) -> bpy.types.Material:
    mat = bpy.data.materials.new(name)
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = rgba
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    bsdf.inputs["Coat Weight"].default_value = coat
    if emissive is not None and emit_strength > 0.0:
        bsdf.inputs["Emission Color"].default_value = emissive
        bsdf.inputs["Emission Strength"].default_value = emit_strength
    return mat


def build_materials() -> tuple[list[bpy.types.Material], dict[str, int]]:
    specs = [
        ("carbon",       (0.045, 0.048, 0.056, 1.0), 0.08, 0.24, 0.60, None, 0.0),
        ("matte_black",  (0.025, 0.028, 0.032, 1.0), 0.00, 0.62, 0.00, None, 0.0),
        ("cord_dark",    (0.035, 0.035, 0.040, 1.0), 0.00, 0.78, 0.00, None, 0.0),
        ("aluminum",     (0.760, 0.785, 0.820, 1.0), 1.00, 0.22, 0.00, None, 0.0),
        ("chrome",       (0.900, 0.915, 0.940, 1.0), 1.00, 0.12, 0.00, None, 0.0),
        ("titanium",     (0.460, 0.480, 0.540, 1.0), 1.00, 0.28, 0.00, None, 0.0),
        ("burnt_ti",     (0.240, 0.340, 0.680, 1.0), 1.00, 0.20, 0.18, None, 0.0),
        ("gold_brass",   (0.840, 0.630, 0.180, 1.0), 1.00, 0.22, 0.00, None, 0.0),
        ("wood",         (0.280, 0.105, 0.038, 1.0), 0.00, 0.22, 0.75, None, 0.0),
        ("gt2_red",      (0.720, 0.035, 0.040, 1.0), 0.00, 0.40, 0.15, None, 0.0),
        ("gt2_blue",     (0.045, 0.180, 0.660, 1.0), 0.00, 0.38, 0.15, None, 0.0),
        ("rally_yellow", (0.880, 0.640, 0.040, 1.0), 0.00, 0.40, 0.00, None, 0.0),
        ("white_ivory",  (0.860, 0.850, 0.820, 1.0), 0.00, 0.45, 0.00, None, 0.0),
        ("pine_green",   (0.040, 0.360, 0.120, 1.0), 0.00, 0.65, 0.00, None, 0.0),
        ("nos_blue",     (0.035, 0.240, 0.820, 1.0), 0.88, 0.20, 0.35, None, 0.0),
        ("dial_dark",    (0.015, 0.018, 0.022, 1.0), 0.00, 0.25, 0.30, None, 0.0),
        ("emit_red",     (0.800, 0.050, 0.050, 1.0), 0.00, 0.30, 0.00, (1.00, 0.12, 0.08, 1.0), 2.5),
        ("emit_cyan",    (0.060, 0.700, 0.880, 1.0), 0.00, 0.25, 0.00, (0.12, 0.85, 1.00, 1.0), 2.6),
        ("emit_amber",   (0.880, 0.480, 0.040, 1.0), 0.00, 0.25, 0.00, (1.00, 0.55, 0.05, 1.0), 2.4),
        ("emit_green",   (0.080, 0.820, 0.240, 1.0), 0.00, 0.25, 0.00, (0.12, 0.95, 0.28, 1.0), 2.5),
        ("cage_steel",   (0.740, 0.760, 0.800, 1.0), 0.85, 0.28, 0.00, None, 0.0),
    ]
    mats = [_pbr_mat(f"MAT_{k}", c, m, r, ct, em, es) for k, c, m, r, ct, em, es in specs]
    mat_map = {k: idx for idx, (k, *_) in enumerate(specs)}
    return mats, mat_map


def _new_bm_obj(name: str, mats: list[bpy.types.Material]):
    mesh = bpy.data.meshes.new(name)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    for m in mats:
        obj.data.materials.append(m)
    return obj, mesh, bmesh.new()


def _finalize_bm_obj(obj: bpy.types.Object, mesh: bpy.types.Mesh, bm: bmesh.types.BMesh,
                     sharp_angle_deg: float = 44.0):
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    uv_layer = bm.loops.layers.uv.get("UVMap")
    if uv_layer is None:
        uv_layer = bm.loops.layers.uv.new("UVMap")
    # Ensure every loop has valid UV coordinates (preserve explicit uv.x if already set)
    for f in bm.faces:
        for l in f.loops:
            if l[uv_layer].uv.length < 1e-6:
                co = l.vert.co
                l[uv_layer].uv = (0.1, ((co.x + co.y + co.z) * 2.0) % 1.0)
    bm.to_mesh(mesh)
    bm.free()

    if len(mesh.polygons) > 0:
        mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
        mesh.set_sharp_from_angle(angle=math.radians(sharp_angle_deg))
    mod = obj.modifiers.new(name="WeightedNormal", type="WEIGHTED_NORMAL")
    mod.keep_sharp = True


def _tag_faces(bm: bmesh.types.BMesh, faces: list[bmesh.types.BMFace], mat_idx: int, zone_u: float = 0.1):
    uv_layer = bm.loops.layers.uv.get("UVMap")
    if uv_layer is None:
        uv_layer = bm.loops.layers.uv.new("UVMap")
    for f in faces:
        if not f.is_valid:
            continue
        f.material_index = mat_idx
        for l in f.loops:
            co = l.vert.co
            l[uv_layer].uv = (zone_u, ((co.x * 0.7 + co.y * 1.1 + co.z * 0.9) * 2.0) % 1.0)


def _add_box(bm: bmesh.types.BMesh, center: Vector, size: Vector, mat_idx: int,
             rot_euler=(0, 0, 0), bevel_amt: float = 0.0, zone_u: float = 0.1):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, "XYZ").to_matrix().to_4x4()
    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts = ret["verts"]
    for v in verts:
        v.co.x *= size[0]
        v.co.y *= size[1]
        v.co.z *= size[2]
        v.co = m @ v.co
    faces = list({f for v in verts for f in v.link_faces})
    _tag_faces(bm, faces, mat_idx, zone_u)
    if bevel_amt > 0.0:
        edges = list({e for f in faces for e in f.edges})
        bev = bmesh.ops.bevel(bm, geom=edges, offset=bevel_amt, segments=2, affect="EDGES")
        bf = [f for f in bev.get("faces", []) if f.is_valid]
        _tag_faces(bm, bf, mat_idx, zone_u)
    return faces


def _add_cyl(bm: bmesh.types.BMesh, p0: Vector, p1: Vector, r0: float, r1: float,
             segs: int, mat_idx: int, cap: bool = True, zone_u: float = 0.1):
    p0, p1 = Vector(p0), Vector(p1)
    axis = p1 - p0
    if axis.length < 1e-6:
        return []
    z_ax = axis.normalized()
    ref = Vector((1, 0, 0)) if abs(z_ax.x) < 0.85 else Vector((0, 1, 0))
    x_ax = z_ax.cross(ref).normalized()
    y_ax = z_ax.cross(x_ax).normalized()
    ring0 = [bm.verts.new(p0 + (x_ax * math.cos(2 * math.pi * i / segs) + y_ax * math.sin(2 * math.pi * i / segs)) * r0) for i in range(segs)]
    ring1 = [bm.verts.new(p1 + (x_ax * math.cos(2 * math.pi * i / segs) + y_ax * math.sin(2 * math.pi * i / segs)) * r1) for i in range(segs)]
    faces = []
    for i in range(segs):
        ni = (i + 1) % segs
        faces.append(bm.faces.new((ring0[i], ring0[ni], ring1[ni], ring1[i])))
    if cap:
        faces.append(bm.faces.new(list(reversed(ring0))))
        faces.append(bm.faces.new(ring1))
    _tag_faces(bm, faces, mat_idx, zone_u)
    return faces


def _add_sphere(bm: bmesh.types.BMesh, center: Vector, radii: Vector, mat_idx: int,
                u_segs: int = 16, v_segs: int = 12, rot_euler=(0, 0, 0), zone_u: float = 0.1):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, "XYZ").to_matrix().to_4x4()
    ret = bmesh.ops.create_uvsphere(bm, u_segments=u_segs, v_segments=v_segs, radius=1.0)
    verts = ret["verts"]
    for v in verts:
        v.co.x *= radii[0]
        v.co.y *= radii[1]
        v.co.z *= radii[2]
        v.co = m @ v.co
    faces = list({f for v in verts for f in v.link_faces})
    _tag_faces(bm, faces, mat_idx, zone_u)
    return faces


def _add_tube(bm: bmesh.types.BMesh, points: list[Vector], radius: float, segs: int,
              mat_idx: int, cap: bool = True, closed: bool = False, zone_u: float = 0.1):
    pts = [Vector(p) for p in points]
    n = len(pts)
    if n < 2:
        return []
    rings = []
    prev_x = None
    for i, pt in enumerate(pts):
        if closed:
            t = (pts[(i + 1) % n] - pts[(i - 1) % n]).normalized()
        elif i == 0:
            t = (pts[1] - pts[0]).normalized()
        elif i == n - 1:
            t = (pts[-1] - pts[-2]).normalized()
        else:
            t = (pts[i + 1] - pts[i - 1]).normalized()
        if t.length < 1e-6:
            t = Vector((0, 0, 1))
        if prev_x is None:
            ref = Vector((0, 1, 0)) if abs(t.y) < 0.85 else Vector((1, 0, 0))
            x_ax = (ref - t * ref.dot(t)).normalized()
        else:
            x_ax = (prev_x - t * prev_x.dot(t))
            x_ax = x_ax.normalized() if x_ax.length > 1e-5 else prev_x
        prev_x = x_ax
        y_ax = t.cross(x_ax).normalized()
        rings.append([bm.verts.new(pt + (x_ax * math.cos(2 * math.pi * j / segs) + y_ax * math.sin(2 * math.pi * j / segs)) * radius) for j in range(segs)])
    faces = []
    limit = n if closed else n - 1
    for i in range(limit):
        r0, r1 = rings[i], rings[(i + 1) % n]
        for j in range(segs):
            nj = (j + 1) % segs
            faces.append(bm.faces.new((r0[j], r0[nj], r1[nj], r1[j])))
    if cap and not closed:
        faces.append(bm.faces.new(list(reversed(rings[0]))))
        faces.append(bm.faces.new(rings[-1]))
    _tag_faces(bm, faces, mat_idx, zone_u)
    return faces


def _add_charm_cord(bm: bmesh.types.BMesh, z_bot: float, mat_map: dict[str, int], r: float = 0.0014):
    """Cord top pivot strictly at (0,0,0), hanging down -Z in Blender (-Y in glTF)."""
    _add_cyl(bm, Vector((0, 0, 0.0)), Vector((0, 0, z_bot)), r, r, 8, mat_map["cord_dark"])
    _add_sphere(bm, Vector((0, 0, z_bot)), Vector((r * 2.0, r * 2.0, r * 2.0)), mat_map["chrome"], 8, 6)


# ==============================================================================
# 1. 16 GT2 MIRROR CHARMS (CHARM_01 .. CHARM_16)
# ==============================================================================

def build_charms(mats: list[bpy.types.Material], mat_map: dict[str, int]) -> list[bpy.types.Object]:
    objs = []

    def make_charm(idx: int, builder):
        name = f"CHARM_{idx:02d}"
        obj, mesh, bm = _new_bm_obj(name, mats)
        builder(bm)
        _finalize_bm_obj(obj, mesh, bm)
        objs.append(obj)

    # 1. GT2 Split-Crest Medallion
    def c01(bm):
        _add_charm_cord(bm, -0.068, mat_map)
        _add_cyl(bm, Vector((0, -0.004, -0.092)), Vector((0, 0.004, -0.092)), 0.025, 0.025, 22, mat_map["gold_brass"])
        _add_box(bm, Vector((-0.009, 0.0, -0.092)), Vector((0.017, 0.009, 0.036)), mat_map["gt2_red"], bevel_amt=0.0015)
        _add_box(bm, Vector((0.009, 0.0, -0.092)), Vector((0.017, 0.009, 0.036)), mat_map["gt2_blue"], bevel_amt=0.0015)
        _add_box(bm, Vector((0.0, -0.0055, -0.092)), Vector((0.024, 0.003, 0.007)), mat_map["chrome"], bevel_amt=0.0008)

    # 2. Crimson JDM Tsurikawa Ring
    def c02(bm):
        _add_box(bm, Vector((0, 0, -0.030)), Vector((0.010, 0.003, 0.060)), mat_map["white_ivory"], bevel_amt=0.001)
        _add_box(bm, Vector((0, 0, -0.052)), Vector((0.014, 0.007, 0.009)), mat_map["chrome"], bevel_amt=0.001)
        pts = [Vector((math.cos(2 * math.pi * i / 20) * 0.026, 0.0, -0.084 + math.sin(2 * math.pi * i / 20) * 0.026)) for i in range(20)]
        _add_tube(bm, pts, 0.0052, 10, mat_map["gt2_red"], closed=True)

    # 3. Gold Championship Laurel Wreath
    def c03(bm):
        _add_charm_cord(bm, -0.065, mat_map)
        for sx in (-1.0, 1.0):
            pts = [Vector((sx * math.sin(t) * 0.026, 0.0, -0.095 - math.cos(t) * 0.024)) for t in [0.25 + 2.2 * k / 8 for k in range(9)]]
            _add_tube(bm, pts, 0.0032, 8, mat_map["gold_brass"])
        _add_cyl(bm, Vector((0, -0.003, -0.095)), Vector((0, 0.003, -0.095)), 0.012, 0.012, 14, mat_map["gold_brass"])

    # 4. Checkered Flag Motorsport Pennant
    def c04(bm):
        _add_charm_cord(bm, -0.062, mat_map)
        _add_cyl(bm, Vector((-0.018, 0, -0.062)), Vector((-0.018, 0, -0.122)), 0.0018, 0.0018, 8, mat_map["chrome"])
        for row in range(3):
            for col in range(4):
                mat_k = "white_ivory" if (row + col) % 2 == 0 else "matte_black"
                wave = math.sin(col * 0.9) * 0.0025
                _add_box(bm, Vector((-0.011 + col * 0.010, wave, -0.072 - row * 0.010)),
                         Vector((0.010, 0.003, 0.010)), mat_map[mat_k])

    # 5. White/Black Fuzzy Dice Pair
    def c05(bm):
        _add_charm_cord(bm, -0.060, mat_map)
        _add_box(bm, Vector((-0.013, 0.003, -0.092)), Vector((0.026, 0.026, 0.026)),
                 mat_map["white_ivory"], rot_euler=(0.25, 0.35, 0.15), bevel_amt=0.0035)
        _add_box(bm, Vector((0.014, -0.004, -0.106)), Vector((0.025, 0.025, 0.025)),
                 mat_map["matte_black"], rot_euler=(-0.2, -0.3, 0.25), bevel_amt=0.0035)
        for dx, dz in ((-0.006, 0.006), (0.006, -0.006), (0.0, 0.0)):
            _add_sphere(bm, Vector((0.014 + dx, -0.017, -0.106 + dz)), Vector((0.0025, 0.002, 0.0025)), mat_map["white_ivory"], 8, 6)

    # 6. Mini Gold BBS Mesh Wheel
    def c06(bm):
        _add_charm_cord(bm, -0.066, mat_map)
        _add_cyl(bm, Vector((0, -0.009, -0.095)), Vector((0, 0.009, -0.095)), 0.027, 0.027, 20, mat_map["chrome"])
        _add_cyl(bm, Vector((0, -0.007, -0.095)), Vector((0, 0.007, -0.095)), 0.022, 0.022, 18, mat_map["gold_brass"])
        for i in range(8):
            a = 2 * math.pi * i / 8
            _add_box(bm, Vector((math.cos(a) * 0.011, -0.008, -0.095 + math.sin(a) * 0.011)),
                     Vector((0.020, 0.003, 0.003)), mat_map["gold_brass"], rot_euler=(0, -a, 0))
        _add_cyl(bm, Vector((0, -0.010, -0.095)), Vector((0, 0.010, -0.095)), 0.007, 0.007, 12, mat_map["gt2_red"])

    # 7. Chrome Twin-Scroll Turbocharger
    def c07(bm):
        _add_charm_cord(bm, -0.068, mat_map)
        _add_cyl(bm, Vector((0, -0.009, -0.095)), Vector((0, 0.009, -0.095)), 0.023, 0.023, 18, mat_map["chrome"])
        _add_cyl(bm, Vector((0, -0.014, -0.095)), Vector((0, -0.008, -0.095)), 0.012, 0.015, 14, mat_map["dial_dark"])
        _add_cyl(bm, Vector((0.018, 0.0, -0.075)), Vector((0.018, 0.0, -0.092)), 0.007, 0.007, 10, mat_map["chrome"])
        _add_cyl(bm, Vector((-0.016, 0.0, -0.078)), Vector((-0.016, 0.0, -0.092)), 0.006, 0.006, 10, mat_map["gold_brass"])

    # 8. Blue Mini Nitrous Bottle
    def c08(bm):
        _add_charm_cord(bm, -0.065, mat_map)
        _add_cyl(bm, Vector((0, 0, -0.122)), Vector((0, 0, -0.078)), 0.014, 0.014, 16, mat_map["nos_blue"])
        _add_sphere(bm, Vector((0, 0, -0.078)), Vector((0.014, 0.014, 0.010)), mat_map["nos_blue"], 14, 8)
        _add_cyl(bm, Vector((0, 0, -0.068)), Vector((0, 0, -0.062)), 0.005, 0.005, 10, mat_map["gold_brass"])
        _add_box(bm, Vector((0, -0.014, -0.100)), Vector((0.016, 0.002, 0.012)), mat_map["white_ivory"])

    # 9. Alpine Pine Air Freshener
    def c09(bm):
        _add_charm_cord(bm, -0.062, mat_map)
        for z, w, h in ((-0.074, 0.022, 0.018), (-0.088, 0.032, 0.018), (-0.103, 0.042, 0.018)):
            _add_box(bm, Vector((0, 0, z)), Vector((w, 0.003, h)), mat_map["pine_green"], bevel_amt=0.0008)
        _add_box(bm, Vector((0, 0, -0.118)), Vector((0.009, 0.003, 0.012)), mat_map["white_ivory"])

    # 10. Golden Maneki-Neko Cat
    def c10(bm):
        _add_charm_cord(bm, -0.064, mat_map)
        _add_sphere(bm, Vector((0, 0, -0.104)), Vector((0.018, 0.016, 0.022)), mat_map["gold_brass"], 14, 10)
        _add_sphere(bm, Vector((0, 0, -0.078)), Vector((0.015, 0.014, 0.014)), mat_map["gold_brass"], 14, 10)
        for sx in (-0.010, 0.010):
            _add_cyl(bm, Vector((sx, 0, -0.068)), Vector((sx * 1.2, 0, -0.060)), 0.005, 0.001, 8, mat_map["gold_brass"])
        _add_cyl(bm, Vector((0.016, -0.004, -0.088)), Vector((0.018, -0.006, -0.072)), 0.005, 0.005, 8, mat_map["gold_brass"])
        _add_cyl(bm, Vector((0, 0, -0.090)), Vector((0, 0, -0.086)), 0.015, 0.015, 14, mat_map["gt2_red"])

    # 11. East City Omamori Charm
    def c11(bm):
        _add_charm_cord(bm, -0.064, mat_map)
        _add_box(bm, Vector((0, 0, -0.094)), Vector((0.028, 0.009, 0.046)), mat_map["gt2_red"], bevel_amt=0.002)
        _add_box(bm, Vector((0, -0.005, -0.094)), Vector((0.018, 0.002, 0.030)), mat_map["gold_brass"], bevel_amt=0.0008)
        _add_box(bm, Vector((0, 0, -0.068)), Vector((0.012, 0.010, 0.006)), mat_map["rally_yellow"])

    # 12. GT2 Mini Racing Helmet
    def c12(bm):
        _add_charm_cord(bm, -0.064, mat_map)
        _add_sphere(bm, Vector((0, 0, -0.092)), Vector((0.022, 0.026, 0.022)), mat_map["white_ivory"], 16, 12)
        _add_box(bm, Vector((0, -0.020, -0.090)), Vector((0.028, 0.012, 0.012)), mat_map["dial_dark"], bevel_amt=0.002)
        _add_box(bm, Vector((0, 0.0, -0.071)), Vector((0.008, 0.040, 0.005)), mat_map["gt2_blue"])

    # 13. Machined Billet Piston & Con-Rod
    def c13(bm):
        _add_charm_cord(bm, -0.062, mat_map)
        _add_cyl(bm, Vector((0, 0, -0.088)), Vector((0, 0, -0.066)), 0.017, 0.017, 18, mat_map["aluminum"])
        _add_box(bm, Vector((0, 0, -0.102)), Vector((0.007, 0.005, 0.028)), mat_map["titanium"], bevel_amt=0.001)
        _add_cyl(bm, Vector((0, -0.004, -0.118)), Vector((0, 0.004, -0.118)), 0.011, 0.011, 14, mat_map["aluminum"])

    # 14. Vintage Le Mans Stopwatch
    def c14(bm):
        _add_charm_cord(bm, -0.064, mat_map)
        _add_cyl(bm, Vector((0, -0.005, -0.094)), Vector((0, 0.005, -0.094)), 0.022, 0.022, 20, mat_map["chrome"])
        _add_cyl(bm, Vector((0, -0.006, -0.094)), Vector((0, -0.004, -0.094)), 0.018, 0.018, 18, mat_map["white_ivory"])
        _add_cyl(bm, Vector((0, 0, -0.072)), Vector((0, 0, -0.065)), 0.005, 0.005, 10, mat_map["chrome"])
        _add_box(bm, Vector((0.004, -0.007, -0.090)), Vector((0.002, 0.002, 0.012)), mat_map["gt2_red"], rot_euler=(0, 0.4, 0))

    # 15. GT2 Gold Trophy Cup
    def c15(bm):
        _add_charm_cord(bm, -0.062, mat_map)
        _add_cyl(bm, Vector((0, 0, -0.092)), Vector((0, 0, -0.068)), 0.009, 0.018, 16, mat_map["gold_brass"])
        _add_cyl(bm, Vector((0, 0, -0.110)), Vector((0, 0, -0.092)), 0.005, 0.004, 12, mat_map["gold_brass"])
        _add_box(bm, Vector((0, 0, -0.116)), Vector((0.022, 0.022, 0.012)), mat_map["matte_black"], bevel_amt=0.0015)

    # 16. Mini Carbon Steering Wheel
    def c16(bm):
        _add_charm_cord(bm, -0.064, mat_map)
        pts = [Vector((math.cos(2 * math.pi * i / 20) * 0.026, 0.0, -0.094 + math.sin(2 * math.pi * i / 20) * 0.026)) for i in range(20)]
        _add_tube(bm, pts, 0.0042, 8, mat_map["carbon"], closed=True)
        _add_box(bm, Vector((0, 0, -0.068)), Vector((0.006, 0.009, 0.009)), mat_map["rally_yellow"])
        for ang in (0.0, math.pi, -math.pi * 0.5):
            _add_box(bm, Vector((math.cos(ang) * 0.012, 0.0, -0.094 + math.sin(ang) * 0.012)),
                     Vector((0.022, 0.003, 0.006)), mat_map["aluminum"], rot_euler=(0, -ang, 0))
        _add_cyl(bm, Vector((0, -0.004, -0.094)), Vector((0, 0.004, -0.094)), 0.008, 0.008, 12, mat_map["gt2_red"])

    builders = [c01, c02, c03, c04, c05, c06, c07, c08, c09, c10, c11, c12, c13, c14, c15, c16]
    for i, fn in enumerate(builders, start=1):
        make_charm(i, fn)
    return objs


# ==============================================================================
# 2. 4 CUSTOM CENTER SWITCH PANELS (0.17m x 0.13m, centered at (0,0,0), facing +Z glTF / -Y Blender)
# ==============================================================================

def build_switch_panels(mats: list[bpy.types.Material], mat_map: dict[str, int]) -> list[bpy.types.Object]:
    objs = []

    def make_panel(name: str, fn):
        obj, mesh, bm = _new_bm_obj(name, mats)
        fn(bm)
        _finalize_bm_obj(obj, mesh, bm)
        objs.append(obj)

    def p_carbon(bm):
        _add_box(bm, Vector((0, 0, 0)), Vector((0.170, 0.016, 0.130)), mat_map["carbon"], bevel_amt=0.003)
        for tx in (-0.054, -0.018, 0.018, 0.054):
            _add_cyl(bm, Vector((tx, -0.008, 0.028)), Vector((tx, -0.026, 0.036)), 0.0035, 0.0028, 8, mat_map["chrome"])
            _add_box(bm, Vector((tx, -0.012, 0.044)), Vector((0.014, 0.012, 0.018)), mat_map["gt2_red"], bevel_amt=0.001)
        _add_cyl(bm, Vector((-0.035, -0.008, -0.026)), Vector((-0.035, -0.018, -0.026)), 0.015, 0.014, 16, mat_map["emit_red"])
        _add_cyl(bm, Vector((0.035, -0.008, -0.026)), Vector((0.035, -0.016, -0.026)), 0.010, 0.010, 12, mat_map["emit_amber"])

    def p_wrc(bm):
        _add_box(bm, Vector((0, 0, 0)), Vector((0.170, 0.016, 0.130)), mat_map["matte_black"], bevel_amt=0.003)
        for idx, bx in enumerate((-0.055, -0.033, -0.011, 0.011, 0.033, 0.055)):
            m_k = "rally_yellow" if idx % 2 == 0 else "gt2_red"
            _add_box(bm, Vector((bx, -0.012, 0.026)), Vector((0.014, 0.014, 0.024)), mat_map[m_k], bevel_amt=0.0015)
        _add_cyl(bm, Vector((-0.042, -0.008, -0.028)), Vector((-0.042, -0.022, -0.028)), 0.014, 0.012, 14, mat_map["rally_yellow"])
        _add_box(bm, Vector((0.030, -0.012, -0.028)), Vector((0.046, 0.010, 0.022)), mat_map["emit_amber"], bevel_amt=0.0015)

    def p_jdm_din(bm):
        _add_box(bm, Vector((0, 0, 0)), Vector((0.170, 0.018, 0.130)), mat_map["aluminum"], bevel_amt=0.003)
        _add_box(bm, Vector((0, -0.008, 0.024)), Vector((0.146, 0.008, 0.048)), mat_map["dial_dark"], bevel_amt=0.002)
        _add_box(bm, Vector((-0.012, -0.012, 0.024)), Vector((0.095, 0.003, 0.028)), mat_map["emit_cyan"])
        _add_cyl(bm, Vector((0.054, -0.009, 0.024)), Vector((0.054, -0.022, 0.024)), 0.012, 0.011, 14, mat_map["chrome"])
        _add_box(bm, Vector((-0.020, -0.010, -0.030)), Vector((0.090, 0.008, 0.032)), mat_map["matte_black"], bevel_amt=0.002)
        _add_box(bm, Vector((-0.020, -0.014, -0.030)), Vector((0.058, 0.002, 0.016)), mat_map["emit_amber"])

    def p_night(bm):
        _add_box(bm, Vector((0, 0, 0)), Vector((0.170, 0.016, 0.130)), mat_map["carbon"], bevel_amt=0.003)
        for row, rz in enumerate((0.028, -0.026)):
            for col, cx in enumerate((-0.048, -0.016, 0.016, 0.048)):
                _add_box(bm, Vector((cx, -0.011, rz)), Vector((0.022, 0.012, 0.028)), mat_map["matte_black"], bevel_amt=0.002)
                em = "emit_cyan" if row == 0 else ("emit_green" if col < 2 else "emit_amber")
                _add_box(bm, Vector((cx, -0.017, rz + 0.006)), Vector((0.014, 0.002, 0.006)), mat_map[em])

    make_panel("SWITCH_CARBON_TOGGLE", p_carbon)
    make_panel("SWITCH_WRC_BREAKER", p_wrc)
    make_panel("SWITCH_JDM_DIN_DECK", p_jdm_din)
    make_panel("SWITCH_NIGHT_MOTORSPORT", p_night)
    return objs


# ==============================================================================
# 3. 5 CUSTOM SHIFT KNOBS (bottom stem at (0,0,0), extending +Y glTF / +Z Blender)
# ==============================================================================

def build_shift_knobs(mats: list[bpy.types.Material], mat_map: dict[str, int]) -> list[bpy.types.Object]:
    objs = []

    def make_knob(name: str, fn):
        obj, mesh, bm = _new_bm_obj(name, mats)
        fn(bm)
        _finalize_bm_obj(obj, mesh, bm)
        objs.append(obj)

    def k_ti_sphere(bm):
        _add_cyl(bm, Vector((0, 0, 0.0)), Vector((0, 0, 0.016)), 0.011, 0.013, 14, mat_map["titanium"])
        _add_sphere(bm, Vector((0, 0, 0.040)), Vector((0.025, 0.025, 0.025)), mat_map["titanium"], 20, 14)
        _add_cyl(bm, Vector((0, 0, 0.062)), Vector((0, 0, 0.065)), 0.010, 0.010, 14, mat_map["gt2_red"])

    def k_burnt_tear(bm):
        _add_cyl(bm, Vector((0, 0, 0.0)), Vector((0, 0, 0.022)), 0.010, 0.015, 16, mat_map["burnt_ti"])
        _add_cyl(bm, Vector((0, 0, 0.022)), Vector((0, 0, 0.056)), 0.015, 0.024, 18, mat_map["burnt_ti"])
        _add_sphere(bm, Vector((0, 0, 0.056)), Vector((0.024, 0.024, 0.018)), mat_map["burnt_ti"], 18, 12)

    def k_chrome_gated(bm):
        _add_cyl(bm, Vector((0, 0, 0.0)), Vector((0, 0, 0.014)), 0.010, 0.012, 14, mat_map["chrome"])
        _add_sphere(bm, Vector((0, 0, 0.038)), Vector((0.025, 0.025, 0.025)), mat_map["chrome"], 20, 14)
        _add_cyl(bm, Vector((0, 0, 0.060)), Vector((0, 0, 0.063)), 0.011, 0.011, 14, mat_map["matte_black"])

    def k_wrc_seq(bm):
        _add_cyl(bm, Vector((0, 0, 0.0)), Vector((0, 0, 0.020)), 0.011, 0.014, 14, mat_map["aluminum"])
        _add_cyl(bm, Vector((0, 0, 0.020)), Vector((0, 0, 0.095)), 0.018, 0.019, 18, mat_map["matte_black"])
        for z in (0.035, 0.055, 0.075):
            _add_cyl(bm, Vector((0, 0, z)), Vector((0, 0, z + 0.005)), 0.0195, 0.0195, 18, mat_map["rally_yellow"])
        _add_sphere(bm, Vector((0, 0, 0.095)), Vector((0.019, 0.019, 0.014)), mat_map["aluminum"], 16, 10)

    def k_wood(bm):
        _add_cyl(bm, Vector((0, 0, 0.0)), Vector((0, 0, 0.018)), 0.010, 0.014, 14, mat_map["gold_brass"])
        _add_cyl(bm, Vector((0, 0, 0.018)), Vector((0, 0, 0.052)), 0.014, 0.023, 18, mat_map["wood"])
        _add_sphere(bm, Vector((0, 0, 0.052)), Vector((0.023, 0.023, 0.018)), mat_map["wood"], 18, 12)
        _add_cyl(bm, Vector((0, 0, 0.068)), Vector((0, 0, 0.070)), 0.009, 0.009, 14, mat_map["gold_brass"])

    make_knob("KNOB_TITANIUM_SPHERE", k_ti_sphere)
    make_knob("KNOB_BURNT_TEARDROP", k_burnt_tear)
    make_knob("KNOB_CHROME_GATED", k_chrome_gated)
    make_knob("KNOB_WRC_SEQUENTIAL", k_wrc_seq)
    make_knob("KNOB_HERITAGE_WOOD", k_wood)
    return objs


# ==============================================================================
# 4. 4 TOGGLEABLE DASH ADD-ONS (centered at (0,0,0), facing +Z glTF / -Y Blender)
# ==============================================================================

def build_dash_addons(mats: list[bpy.types.Material], mat_map: dict[str, int]) -> list[bpy.types.Object]:
    objs = []

    def make_addon(name: str, fn):
        obj, mesh, bm = _new_bm_obj(name, mats)
        fn(bm)
        _finalize_bm_obj(obj, mesh, bm)
        objs.append(obj)

    def a_triple_pod(bm):
        _add_box(bm, Vector((0, 0.01, -0.026)), Vector((0.185, 0.072, 0.012)), mat_map["carbon"], bevel_amt=0.003)
        for gx in (-0.058, 0.0, 0.058):
            _add_cyl(bm, Vector((gx, -0.022, 0.008)), Vector((gx, 0.032, 0.008)), 0.026, 0.024, 18, mat_map["carbon"])
            _add_cyl(bm, Vector((gx, -0.027, 0.008)), Vector((gx, -0.022, 0.008)), 0.026, 0.026, 18, mat_map["chrome"])
            _add_cyl(bm, Vector((gx, -0.028, 0.008)), Vector((gx, -0.026, 0.008)), 0.021, 0.021, 16, mat_map["dial_dark"])
            _add_box(bm, Vector((gx + 0.004, -0.0295, 0.012)), Vector((0.0025, 0.002, 0.015)), mat_map["emit_red"], rot_euler=(0, 0.5, 0))

    def a_lap_timer(bm):
        _add_box(bm, Vector((0, 0, 0)), Vector((0.115, 0.024, 0.068)), mat_map["matte_black"], bevel_amt=0.004)
        _add_box(bm, Vector((0, -0.012, 0.004)), Vector((0.092, 0.003, 0.042)), mat_map["emit_cyan"])
        for bx in (-0.032, -0.011, 0.011, 0.032):
            _add_box(bm, Vector((bx, -0.013, -0.024)), Vector((0.012, 0.004, 0.007)), mat_map["aluminum"])

    def a_shift_bar(bm):
        _add_box(bm, Vector((0, 0, 0)), Vector((0.145, 0.022, 0.024)), mat_map["carbon"], bevel_amt=0.003)
        # 7 LEDs strictly with uv.x = 0.7 for live RPM glow in runtime shader
        for idx, lx in enumerate((-0.051, -0.034, -0.017, 0.0, 0.017, 0.034, 0.051)):
            m_k = "emit_green" if idx < 3 else ("emit_amber" if idx < 5 else "emit_red")
            _add_box(bm, Vector((lx, -0.012, 0.0)), Vector((0.011, 0.004, 0.010)),
                     mat_map[m_k], bevel_amt=0.0005, zone_u=0.7)

    def a_dash_trophy(bm):
        _add_box(bm, Vector((0, 0, -0.038)), Vector((0.044, 0.044, 0.014)), mat_map["matte_black"], bevel_amt=0.002)
        _add_cyl(bm, Vector((0, 0, -0.031)), Vector((0, 0, -0.005)), 0.007, 0.006, 12, mat_map["gold_brass"])
        _add_cyl(bm, Vector((0, 0, -0.005)), Vector((0, 0, 0.038)), 0.012, 0.026, 18, mat_map["gold_brass"])
        for sx in (-1.0, 1.0):
            pts = [Vector((sx * 0.020, 0, 0.030)), Vector((sx * 0.032, 0, 0.022)), Vector((sx * 0.018, 0, 0.008))]
            _add_tube(bm, pts, 0.0028, 8, mat_map["gold_brass"])

    make_addon("ADDON_TRIPLE_GAUGE_POD", a_triple_pod)
    make_addon("ADDON_LAP_TIMER", a_lap_timer)
    make_addon("ADDON_SHIFT_LIGHT_BAR", a_shift_bar)
    make_addon("ADDON_DASH_TROPHY", a_dash_trophy)
    return objs


# ==============================================================================
# 5. MODULAR FIA ROLL CAGE (ROLL_CAGE_FIA) in normalized cockpit glTF space
# ==============================================================================

def build_roll_cage(mats: list[bpy.types.Material], mat_map: dict[str, int]) -> bpy.types.Object:
    obj, mesh, bm = _new_bm_obj("ROLL_CAGE_FIA", mats)
    m_cage = mat_map["cage_steel"]
    m_pad = mat_map["matte_black"]

    # Normalized cockpit space: glTF X[-0.75,0.75], Y[0.24,1.24], Z[-0.50,0.95]
    # Blender: X[-0.75,0.75], Y[-0.95,0.50], Z[0.24,1.24] (windshield Z>0.88, Y>0.45 unobstructed)
    for sx in (-1.0, 1.0):
        # A-pillar + roof side rail + rear down-bar
        _add_tube(bm, [
            Vector((sx * 0.65,  0.39, 0.28)),
            Vector((sx * 0.64,  0.38, 0.85)),
            Vector((sx * 0.58,  0.12, 1.15)),
            Vector((sx * 0.58, -0.45, 1.16)),
            Vector((sx * 0.63, -0.88, 0.30)),
        ], 0.019, 10, m_cage, zone_u=0.9)
        # Side-impact door bar
        _add_tube(bm, [
            Vector((sx * 0.64,  0.37, 0.42)),
            Vector((sx * 0.64, -0.44, 0.62)),
        ], 0.017, 10, m_cage, zone_u=0.9)
        # Foam roll-bar padding near driver head
        _add_cyl(bm, Vector((sx * 0.58, 0.02, 1.155)), Vector((sx * 0.58, -0.34, 1.16)),
                 0.025, 0.025, 10, m_pad, zone_u=0.3)

    # Main hoop behind seats
    _add_tube(bm, [
        Vector((-0.61, -0.45, 0.26)),
        Vector((-0.59, -0.45, 1.16)),
        Vector(( 0.59, -0.45, 1.16)),
        Vector(( 0.61, -0.45, 0.26)),
    ], 0.020, 10, m_cage, zone_u=0.9)
    # Diagonal cross-brace & harness bar
    _add_tube(bm, [Vector((-0.57, -0.45, 1.14)), Vector((0.59, -0.45, 0.30))], 0.016, 8, m_cage, zone_u=0.9)
    _add_tube(bm, [Vector((-0.59, -0.45, 0.72)), Vector((0.59, -0.45, 0.72))], 0.016, 8, m_cage, zone_u=0.9)
    # Roof front cross-bar (Z=1.16, Y=0.11 -> windshield clear)
    _add_tube(bm, [Vector((-0.58, 0.11, 1.16)), Vector((0.58, 0.11, 1.16))], 0.017, 8, m_cage, zone_u=0.9)

    _finalize_bm_obj(obj, mesh, bm)
    return obj


# ==============================================================================
# EXPORT, VERIFY & QA RENDER
# ==============================================================================

def export_and_verify(objs: list[bpy.types.Object]):
    OUT_GLB.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.export_scene.gltf(
        filepath=str(OUT_GLB),
        export_format="GLB",
        use_selection=True,
        export_apply=True,
        export_yup=True,
        export_texcoords=True,
        export_normals=True,
        export_tangents=True,
        export_attributes=True,
        export_materials="EXPORT",
    )
    size_bytes = OUT_GLB.stat().st_size
    print(f"[EXPORT] {OUT_GLB} -> {size_bytes:,} bytes ({size_bytes / (1024*1024):.3f} MB)")
    assert size_bytes <= 2_500_000, f"GLB {size_bytes} exceeds 2.5 MB limit!"

    data = OUT_GLB.read_bytes()
    clen, _ = struct.unpack_from("<II", data, 12)
    gltf = json.loads(data[20 : 20 + clen].decode("utf-8"))
    nodes = gltf.get("nodes", [])
    print(f"[VERIFY] {len(nodes)} nodes, {len(gltf.get('materials', []))} materials:")
    for n in nodes:
        name = n.get("name", "?")
        mesh = gltf["meshes"][n["mesh"]]
        tris = sum(gltf["accessors"][p["indices"]]["count"] // 3 for p in mesh["primitives"])
        print(f"  {name}: {tris:,} tris")


def render_qa(scene: bpy.types.Scene, charms, switches, knobs, addons, cage):
    world = bpy.data.worlds.new("PartsQAWorld")
    scene.world = world
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.10, 0.12, 0.15, 1.0)
        bg.inputs["Strength"].default_value = 0.9

    for name, loc, energy, size in (
        ("Key", (0.8, -1.6, 1.4), 180.0, 2.2),
        ("Fill", (-1.1, -1.0, 0.9), 90.0, 2.0),
    ):
        ld = bpy.data.lights.new(name, type="AREA")
        ld.energy = energy
        ld.size = size
        lo = bpy.data.objects.new(name, ld)
        scene.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (Vector((0, 0, 0.1)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()

    # Arrange grid for gt2_parts_qa.png with clean spacing between rows
    for i, c in enumerate(charms):
        row, col = i // 8, i % 8
        c.location = ((col - 3.5) * 0.12, 0.0, 0.42 - row * 0.16)
    for i, s in enumerate(switches):
        s.location = ((i - 1.5) * 0.22, 0.0, 0.00)
    for i, k in enumerate(knobs):
        k.location = ((i - 2.0) * 0.14, 0.0, -0.21)
    for i, a in enumerate(addons):
        a.location = ((i - 1.5) * 0.24, 0.0, -0.35)
    cage.hide_render = True

    cam_d = bpy.data.cameras.new("PartsCam")
    cam_d.lens = 42.0
    cam = bpy.data.objects.new("PartsCam", cam_d)
    scene.collection.objects.link(cam)
    scene.camera = cam
    cam.location = Vector((0.0, -1.65, 0.04))
    cam.rotation_euler = (Vector((0.0, 0.0, 0.02)) - cam.location).to_track_quat("-Z", "Y").to_euler()

    OUT_QA_DIR.mkdir(parents=True, exist_ok=True)
    out_png = OUT_QA_DIR / "gt2_parts_qa.png"
    scene.render.filepath = str(out_png)
    bpy.ops.render.render(write_still=True)
    print(f"[QA] Rendered {out_png}")


def main():
    scene = reset_scene()
    mats, mat_map = build_materials()
    charms = build_charms(mats, mat_map)
    switches = build_switch_panels(mats, mat_map)
    knobs = build_shift_knobs(mats, mat_map)
    addons = build_dash_addons(mats, mat_map)
    cage = build_roll_cage(mats, mat_map)
    all_objs = charms + switches + knobs + addons + [cage]
    export_and_verify(all_objs)
    render_qa(scene, charms, switches, knobs, addons, cage)


if __name__ == "__main__":
    main()
