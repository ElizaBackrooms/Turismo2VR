"""
GT2 Wheel Shop 3D Asset Builder & Studio QA Renderer
Target: Blender 5.1.2 (Cycles OPTIX / AgX)

Exports `app/src/main/assets/cockpit/gt2_wheels.glb` (<= 2.0 MB) in canonical glTF wheel space:
- Centered at (0, 0, 0), axle along X, outward face toward +X
- Unit outer tire radius = 1.0 in YZ plane, total tire width = 1.0 along X (x in [-0.5, +0.5])
- UV.x material zone encoding:
    0.1 -> Tire rubber (tread & sidewall)
    0.3 -> Tire sidewall stripe / lettering ring AND caliper body on BRAKE_ASSEMBLY
    0.5 -> Metallic rim spoke & center face (bright neutral silver-white vertex color)
    0.7 -> Polished stepped outer barrel lip, lug nuts, and brake rotor steel disc
    0.9 -> Dark inner barrel & lug pocket

Named Mesh Parts:
- TIRE_SPORT
- BRAKE_ASSEMBLY
- RIM_STOCK_OEM
- RIM_RAYS_TE37
- RIM_ENKEI_RP01
- RIM_BBS_LM
- RIM_WATANABE_RS8
- RIM_OZ_SUPERTURISMO
- RIM_SPEEDLINE_CORSE
- RIM_ADVAN_RG
- RIM_WORK_EQUIP
- RIM_LM_CENTERLOCK
"""

from __future__ import annotations

import json
import math
import os
import struct
from pathlib import Path

import bmesh
import bpy
from mathutils import Matrix, Vector


SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
OUT_GLB = REPO_ROOT / "app" / "src" / "main" / "assets" / "cockpit" / "gt2_wheels.glb"
OUT_QA_DIR = Path(r"C:\Users\flowp\.gemini\antigravity\brain\b118a474-f3ec-4365-a1a6-5e7d30d8a3ed")
OUT_QA_PNG = OUT_QA_DIR / "gt2_wheels_qa.png"

# UV.x Material Zone IDs
ZONE_TIRE_RUBBER = 0.1
ZONE_ACCENT_STRIPE_CALIPER = 0.3
ZONE_RIM_SPOKE = 0.5
ZONE_POLISHED_ROTOR = 0.7
ZONE_DARK_BARREL = 0.9

# Vertex Colors (bright neutral silver-white on tintable zones so runtime tinting works cleanly)
COL_TIRE = (0.045, 0.047, 0.052, 1.0)
COL_TIRE_GROOVE = (0.022, 0.024, 0.028, 1.0)
COL_SIDEWALL_BAND = (0.90, 0.90, 0.90, 1.0)
COL_SPOKE_NEUTRAL = (0.90, 0.91, 0.93, 1.0)
COL_POLISHED = (0.93, 0.94, 0.96, 1.0)
COL_DARK_BARREL = (0.16, 0.17, 0.20, 1.0)
COL_ROTOR_STEEL = (0.76, 0.78, 0.82, 1.0)
COL_ROTOR_HAT = (0.18, 0.19, 0.22, 1.0)
COL_CALIPER_NEUTRAL = (0.90, 0.90, 0.90, 1.0)


def reset_scene() -> bpy.types.Scene:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "AgX - Medium High Contrast"
    scene.view_settings.exposure = 0.0
    return scene


def make_qa_material(name: str = "GT2_Wheel_VCol") -> bpy.types.Material:
    mat = bpy.data.materials.new(name=name)
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Roughness"].default_value = 0.34
        bsdf.inputs["Metallic"].default_value = 0.45
        vcol = nt.nodes.new("ShaderNodeVertexColor")
        vcol.layer_name = "Color"
        nt.links.new(vcol.outputs["Color"], bsdf.inputs["Base Color"])
    return mat


def create_mesh_object(
    name: str,
    bm: bmesh.types.BMesh,
    mat: bpy.types.Material,
    sharp_angle_deg: float = 42.0,
) -> bpy.types.Object:
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()

    if not mesh.color_attributes.get("Color"):
        mesh.color_attributes.new(name="Color", type="BYTE_COLOR", domain="CORNER")
    if not mesh.uv_layers.get("UVMap"):
        mesh.uv_layers.new(name="UVMap")

    if len(mesh.polygons) > 0:
        mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
        mesh.set_sharp_from_angle(angle=math.radians(sharp_angle_deg))

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    if mat:
        obj.data.materials.append(mat)

    if len(mesh.polygons) > 0:
        mod = obj.modifiers.new(name="WeightedNormal", type="WEIGHTED_NORMAL")
        mod.keep_sharp = True
    return obj


def set_faces_zone(bm: bmesh.types.BMesh, faces, rgba, zone_u: float, v_scale: float = 2.0):
    col_layer = bm.loops.layers.color.get("Color")
    if col_layer is None:
        col_layer = bm.loops.layers.color.new("Color")
    uv_layer = bm.loops.layers.uv.get("UVMap")
    if uv_layer is None:
        uv_layer = bm.loops.layers.uv.new("UVMap")
    col = (rgba[0], rgba[1], rgba[2], rgba[3] if len(rgba) > 3 else 1.0)
    for f in faces:
        if not f.is_valid:
            continue
        for loop in f.loops:
            loop[col_layer] = col
            co = loop.vert.co
            v_coord = ((co.x * 0.7 + co.y * 1.1 + co.z * 0.9) * v_scale) % 1.0
            loop[uv_layer].uv = (zone_u, v_coord)


# ==============================================================================
# Geometry Primitives (Axle = X, Radial = YZ plane)
# ==============================================================================

def add_revolved_profile(
    bm: bmesh.types.BMesh,
    profile_xr: list[tuple[float, float, tuple, float]],
    segs: int = 48,
    closed_profile: bool = False,
):
    """
    Revolve a 2D (x, r) profile around the X axis.
    profile_xr: list of (x, r, rgba, zone_u) where (rgba, zone_u) applies to the band
                between this point and the next point.
    """
    n_pts = len(profile_xr)
    rings = []
    for i in range(n_pts):
        x, r, _, _ = profile_xr[i]
        ring = []
        for s in range(segs):
            ang = 2.0 * math.pi * s / segs
            y = r * math.cos(ang)
            z = r * math.sin(ang)
            ring.append(bm.verts.new((x, y, z)))
        rings.append(ring)

    limit = n_pts if closed_profile else n_pts - 1
    for i in range(limit):
        r0 = rings[i]
        r1 = rings[(i + 1) % n_pts]
        _, _, rgba, zone_u = profile_xr[i]
        band_faces = []
        for s in range(segs):
            sn = (s + 1) % segs
            f = bm.faces.new((r0[s], r0[sn], r1[sn], r1[s]))
            band_faces.append(f)
        set_faces_zone(bm, band_faces, rgba, zone_u)


def add_box_oriented(
    bm: bmesh.types.BMesh,
    center: Vector,
    x_dir: Vector,
    y_dir: Vector,
    z_dir: Vector,
    sx: float,
    sy: float,
    sz: float,
    rgba,
    zone_u: float,
):
    hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
    corners = []
    for ix in (-1, 1):
        for iy in (-1, 1):
            for iz in (-1, 1):
                p = center + x_dir * (ix * hx) + y_dir * (iy * hy) + z_dir * (iz * hz)
                corners.append(bm.verts.new(p))
    # 0:(---), 1:(--+), 2:(-+-), 3:(-++), 4:(+--), 5:(+-+), 6:(++-), 7:(+++)
    quads = [
        (0, 1, 3, 2),
        (4, 6, 7, 5),
        (0, 4, 5, 1),
        (2, 3, 7, 6),
        (0, 2, 6, 4),
        (1, 5, 7, 3),
    ]
    faces = [bm.faces.new([corners[i] for i in q]) for q in quads]
    set_faces_zone(bm, faces, rgba, zone_u)
    return faces


def add_lofted_spoke(
    bm: bmesh.types.BMesh,
    angle: float,
    stations: list[tuple[float, float, float, float]],
    rgba,
    zone_u: float,
    cap_start: bool = True,
    cap_end: bool = True,
    bevel_top: float = 0.82,
):
    """
    Loft a sculpted 3D spoke along radial angle in YZ plane.
    stations: list of (r, x_center, width_tangential, thickness_x)
    Creates a chamfered hexagonal cross-section at each station for crisp specular highlights.
    """
    rad = Vector((0.0, math.cos(angle), math.sin(angle)))
    tan = Vector((0.0, -math.sin(angle), math.cos(angle)))
    ax = Vector((1.0, 0.0, 0.0))

    rings = []
    for r, xc, w, t in stations:
        c = rad * r + ax * xc
        hw = w * 0.5
        ht = t * 0.5
        hw_top = hw * bevel_top
        # 6-point chamfered section: front-left, front-right, mid-right, back-right, back-left, mid-left
        pts = [
            c + ax * ht - tan * hw_top,
            c + ax * ht + tan * hw_top,
            c + ax * (ht * 0.25) + tan * hw,
            c - ax * ht + tan * (hw * 0.90),
            c - ax * ht - tan * (hw * 0.90),
            c + ax * (ht * 0.25) - tan * hw,
        ]
        rings.append([bm.verts.new(p) for p in pts])

    faces = []
    for i in range(len(rings) - 1):
        r0 = rings[i]
        r1 = rings[i + 1]
        for j in range(6):
            jn = (j + 1) % 6
            faces.append(bm.faces.new((r0[j], r0[jn], r1[jn], r1[j])))
    if cap_start:
        faces.append(bm.faces.new(list(reversed(rings[0]))))
    if cap_end:
        faces.append(bm.faces.new(rings[-1]))
    set_faces_zone(bm, faces, rgba, zone_u)
    return faces


def add_cylinder_x(
    bm: bmesh.types.BMesh,
    center: Vector,
    radius: float,
    x_min: float,
    x_max: float,
    segs: int,
    rgba,
    zone_u: float,
    cap_front: bool = True,
    cap_back: bool = True,
):
    r0 = []
    r1 = []
    for s in range(segs):
        ang = 2.0 * math.pi * s / segs
        dy = radius * math.cos(ang)
        dz = radius * math.sin(ang)
        r0.append(bm.verts.new((x_min, center.y + dy, center.z + dz)))
        r1.append(bm.verts.new((x_max, center.y + dy, center.z + dz)))
    faces = []
    for s in range(segs):
        sn = (s + 1) % segs
        faces.append(bm.faces.new((r0[s], r0[sn], r1[sn], r1[s])))
    if cap_back:
        faces.append(bm.faces.new(list(reversed(r0))))
    if cap_front:
        faces.append(bm.faces.new(r1))
    set_faces_zone(bm, faces, rgba, zone_u)
    return faces


def add_disc_x(
    bm: bmesh.types.BMesh,
    x_pos: float,
    r_inner: float,
    r_outer: float,
    segs: int,
    rgba,
    zone_u: float,
    flip_normal: bool = False,
):
    r0 = []
    r1 = []
    for s in range(segs):
        ang = 2.0 * math.pi * s / segs
        c, sn_v = math.cos(ang), math.sin(ang)
        r0.append(bm.verts.new((x_pos, r_inner * c, r_inner * sn_v)))
        r1.append(bm.verts.new((x_pos, r_outer * c, r_outer * sn_v)))
    faces = []
    for s in range(segs):
        sn = (s + 1) % segs
        if flip_normal:
            faces.append(bm.faces.new((r0[s], r1[s], r1[sn], r0[sn])))
        else:
            faces.append(bm.faces.new((r0[s], r0[sn], r1[sn], r1[s])))
    set_faces_zone(bm, faces, rgba, zone_u)


# ==============================================================================
# 1. TIRE_SPORT (Unit outer radius = 1.0, width = 1.0 in x in [-0.5, +0.5])
# ==============================================================================

def build_tire_sport() -> bmesh.types.BMesh:
    bm = bmesh.new()
    segs = 56

    # Closed cross-section profile around the tire carcass.
    # Outer tread at r=1.0, 3 circumferential grooves (r=0.978), rounded shoulders,
    # curved sidewall, subtle raised sidewall stripe band (uv.x=0.3) on +X outer face,
    # inner bead lip down to r=0.675 wrapping around the rim barrel.
    profile = [
        # Inner bead (-X side) up to inner sidewall
        (-0.415, 0.675, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.435, 0.705, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.470, 0.765, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.495, 0.840, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.500, 0.905, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.482, 0.955, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.440, 0.986, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.370, 0.998, COL_TIRE, ZONE_TIRE_RUBBER),
        # Tread with 3 circumferential grooves
        (-0.240, 1.000, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (-0.225, 0.976, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (-0.195, 0.976, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.180, 1.000, COL_TIRE, ZONE_TIRE_RUBBER),
        (-0.030, 1.000, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (-0.015, 0.974, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (0.015, 0.974, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (0.030, 1.000, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.180, 1.000, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (0.195, 0.976, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (0.225, 0.976, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.240, 1.000, COL_TIRE, ZONE_TIRE_RUBBER),
        # Outer (+X) shoulder & curved sidewall
        (0.370, 0.998, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.440, 0.986, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.482, 0.955, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.500, 0.905, COL_TIRE, ZONE_TIRE_RUBBER),
        # Subtle sidewall stripe / lettering ring (uv.x = 0.3)
        (0.496, 0.855, COL_SIDEWALL_BAND, ZONE_ACCENT_STRIPE_CALIPER),
        (0.498, 0.844, COL_SIDEWALL_BAND, ZONE_ACCENT_STRIPE_CALIPER),
        (0.494, 0.830, COL_SIDEWALL_BAND, ZONE_ACCENT_STRIPE_CALIPER),
        (0.488, 0.818, COL_TIRE, ZONE_TIRE_RUBBER),
        # Lower outer sidewall to bead lip
        (0.465, 0.750, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.435, 0.705, COL_TIRE, ZONE_TIRE_RUBBER),
        (0.415, 0.675, COL_TIRE, ZONE_TIRE_RUBBER),
        # Inner cavity wall (closed carcass)
        (0.340, 0.675, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (0.340, 0.750, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (-0.340, 0.750, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
        (-0.340, 0.675, COL_TIRE_GROOVE, ZONE_TIRE_RUBBER),
    ]
    add_revolved_profile(bm, profile, segs=segs, closed_profile=True)
    return bm


# ==============================================================================
# 2. BRAKE_ASSEMBLY (Rotor r=0.54 at x=0.12 + Hat + 4-piston Caliper at +Z/+Y)
# ==============================================================================

def build_brake_assembly() -> bmesh.types.BMesh:
    bm = bmesh.new()
    segs = 48

    # Ventilated brake rotor disc centered at x = 0.12 (x in [0.085, 0.155]), r in [0.29, 0.54]
    # Outer friction plate (+X) and inner friction plate (-X) with ventilated cooling gap
    rotor_outer_profile = [
        (0.155, 0.290, COL_ROTOR_STEEL, ZONE_POLISHED_ROTOR),
        (0.155, 0.540, COL_ROTOR_STEEL, ZONE_POLISHED_ROTOR),
        (0.132, 0.540, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.132, 0.300, COL_ROTOR_HAT, ZONE_DARK_BARREL),
    ]
    add_revolved_profile(bm, rotor_outer_profile, segs=segs, closed_profile=True)

    rotor_inner_profile = [
        (0.108, 0.300, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.108, 0.540, COL_ROTOR_STEEL, ZONE_POLISHED_ROTOR),
        (0.085, 0.540, COL_ROTOR_STEEL, ZONE_POLISHED_ROTOR),
        (0.085, 0.290, COL_ROTOR_HAT, ZONE_DARK_BARREL),
    ]
    add_revolved_profile(bm, rotor_inner_profile, segs=segs, closed_profile=True)

    # Ventilated radial cooling vanes between the two rotor plates (16 vanes)
    for k in range(16):
        ang = 2.0 * math.pi * k / 16.0
        rad = Vector((0.0, math.cos(ang), math.sin(ang)))
        tan = Vector((0.0, -math.sin(ang), math.cos(ang)))
        ax = Vector((1.0, 0.0, 0.0))
        add_box_oriented(
            bm,
            center=ax * 0.120 + rad * 0.425,
            x_dir=ax,
            y_dir=rad,
            z_dir=tan,
            sx=0.026,
            sy=0.215,
            sz=0.014,
            rgba=COL_ROTOR_HAT,
            zone_u=ZONE_DARK_BARREL,
        )

    # Slotted / cross-drilled surface detail ribs on +X rotor face (8 angled slots)
    for k in range(8):
        ang = 2.0 * math.pi * k / 8.0 + 0.18
        rad = Vector((0.0, math.cos(ang), math.sin(ang)))
        tan = Vector((0.0, -math.sin(ang), math.cos(ang)))
        slot_dir = (rad * 0.85 + tan * 0.52).normalized()
        slot_perp = Vector((0.0, -slot_dir.z, slot_dir.y))
        ax = Vector((1.0, 0.0, 0.0))
        add_box_oriented(
            bm,
            center=ax * 0.156 + rad * 0.420,
            x_dir=ax,
            y_dir=slot_dir,
            z_dir=slot_perp,
            sx=0.004,
            sy=0.175,
            sz=0.012,
            rgba=COL_ROTOR_HAT,
            zone_u=ZONE_DARK_BARREL,
        )

    # Anodized aluminum rotor hat (r in [0.10, 0.295], x in [0.09, 0.205])
    hat_profile = [
        (0.095, 0.295, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.200, 0.285, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.205, 0.255, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.205, 0.105, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.185, 0.105, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.185, 0.250, COL_ROTOR_HAT, ZONE_DARK_BARREL),
        (0.095, 0.265, COL_ROTOR_HAT, ZONE_DARK_BARREL),
    ]
    add_revolved_profile(bm, hat_profile, segs=36, closed_profile=True)

    # Sculpted 4-piston monoblock brake caliper at rear-top (+Z / +Y arc: 22° to 74°)
    # Kept strictly within x in [0.045, 0.215] and r in [0.38, 0.575] to clear all 10 rims.
    arc_segs = 10
    ang_start = math.radians(22.0)
    ang_end = math.radians(74.0)

    def caliper_arc_loft(x_in: float, x_out: float, r_in: float, r_out: float, rgba, zone_u: float):
        rings = []
        for i in range(arc_segs + 1):
            t = i / float(arc_segs)
            ang = ang_start + (ang_end - ang_start) * t
            # Taper ends slightly for sculpted monoblock silhouette
            end_taper = 1.0 - 0.14 * ((2.0 * t - 1.0) ** 4)
            r_lo = r_in + (1.0 - end_taper) * 0.025
            r_hi = r_out - (1.0 - end_taper) * 0.015
            c, s = math.cos(ang), math.sin(ang)
            pts = [
                (x_in, r_lo * c, r_lo * s),
                (x_out, r_lo * c, r_lo * s),
                (x_out, r_hi * c, r_hi * s),
                (x_in, r_hi * c, r_hi * s),
            ]
            rings.append([bm.verts.new(p) for p in pts])
        faces = []
        for i in range(arc_segs):
            r0, r1 = rings[i], rings[i + 1]
            for j in range(4):
                jn = (j + 1) % 4
                faces.append(bm.faces.new((r0[j], r0[jn], r1[jn], r1[j])))
        faces.append(bm.faces.new(list(reversed(rings[0]))))
        faces.append(bm.faces.new(rings[-1]))
        set_faces_zone(bm, faces, rgba, zone_u)

    # Outer & inner caliper halves + top bridge
    caliper_arc_loft(0.160, 0.212, 0.385, 0.565, COL_CALIPER_NEUTRAL, ZONE_ACCENT_STRIPE_CALIPER)
    caliper_arc_loft(0.048, 0.082, 0.390, 0.560, COL_CALIPER_NEUTRAL, ZONE_ACCENT_STRIPE_CALIPER)
    caliper_arc_loft(0.075, 0.168, 0.535, 0.575, COL_CALIPER_NEUTRAL, ZONE_ACCENT_STRIPE_CALIPER)

    # 2 prominent piston housings on outer face + 2 on inner face + 2 bridge ribs
    for p_deg in (36.0, 60.0):
        ang = math.radians(p_deg)
        c, s = math.cos(ang), math.sin(ang)
        add_cylinder_x(
            bm, Vector((0.0, 0.475 * c, 0.475 * s)), 0.052, 0.175, 0.220, 14,
            COL_CALIPER_NEUTRAL, ZONE_ACCENT_STRIPE_CALIPER,
        )
        add_cylinder_x(
            bm, Vector((0.0, 0.475 * c, 0.475 * s)), 0.048, 0.040, 0.070, 12,
            COL_CALIPER_NEUTRAL, ZONE_ACCENT_STRIPE_CALIPER,
        )

    for b_deg in (30.0, 48.0, 66.0):
        ang = math.radians(b_deg)
        rad = Vector((0.0, math.cos(ang), math.sin(ang)))
        tan = Vector((0.0, -math.sin(ang), math.cos(ang)))
        ax = Vector((1.0, 0.0, 0.0))
        add_box_oriented(
            bm,
            center=ax * 0.120 + rad * 0.566,
            x_dir=ax,
            y_dir=rad,
            z_dir=tan,
            sx=0.140,
            sy=0.022,
            sz=0.024,
            rgba=COL_CALIPER_NEUTRAL,
            zone_u=ZONE_ACCENT_STRIPE_CALIPER,
        )

    # Bleed nipple (metallic silver on top)
    b_ang = math.radians(48.0)
    add_cylinder_x(
        bm, Vector((0.0, 0.585 * math.cos(b_ang), 0.585 * math.sin(b_ang))),
        0.014, 0.145, 0.185, 8, COL_POLISHED, ZONE_POLISHED_ROTOR,
    )

    return bm


# ==============================================================================
# Shared Rim Barrel & 5-Lug / Centerlock Hub Builders
# ==============================================================================

def add_rim_barrel(
    bm: bmesh.types.BMesh,
    lip_depth: float = 0.08,
    stepped_lip: bool = True,
    segs: int = 48,
):
    """
    Barrel outer bead fits cleanly inside TIRE_SPORT at r = 0.695..0.700, x in [-0.435, +0.435].
    Outer stepped lip uses ZONE_POLISHED_ROTOR (0.7); inner barrel uses ZONE_DARK_BARREL (0.9).
    """
    x_lip_in = 0.435 - lip_depth
    if stepped_lip:
        profile = [
            (-0.435, 0.698, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.435, 0.665, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.370, 0.642, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.100, 0.628, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (x_lip_in - 0.03, 0.625, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (x_lip_in, 0.638, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (x_lip_in + lip_depth * 0.48, 0.642, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (x_lip_in + lip_depth * 0.58, 0.668, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (0.415, 0.672, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (0.435, 0.698, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (0.435, 0.700, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (0.370, 0.675, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.370, 0.675, COL_DARK_BARREL, ZONE_DARK_BARREL),
        ]
    else:
        profile = [
            (-0.435, 0.698, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.435, 0.665, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.370, 0.642, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (x_lip_in, 0.628, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (0.415, 0.668, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (0.435, 0.698, COL_POLISHED, ZONE_POLISHED_ROTOR),
            (0.435, 0.700, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (0.370, 0.675, COL_DARK_BARREL, ZONE_DARK_BARREL),
            (-0.370, 0.675, COL_DARK_BARREL, ZONE_DARK_BARREL),
        ]
    add_revolved_profile(bm, profile, segs=segs, closed_profile=True)


def add_5lug_hub(
    bm: bmesh.types.BMesh,
    x_face: float = 0.275,
    r_outer: float = 0.215,
    r_lug: float = 0.138,
    cap_protrusion: float = 0.032,
    hex_cap: bool = False,
):
    # Outer metallic hub flange + recessed dark lug bowl + center cap
    profile = [
        (x_face - 0.045, r_outer, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (x_face, r_outer, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (x_face, r_outer * 0.84, COL_DARK_BARREL, ZONE_DARK_BARREL),
        (x_face - 0.028, r_outer * 0.78, COL_DARK_BARREL, ZONE_DARK_BARREL),
        (x_face - 0.028, 0.072, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (x_face + cap_protrusion * 0.5, 0.068, COL_POLISHED, ZONE_POLISHED_ROTOR),
        (x_face + cap_protrusion, 0.052, COL_POLISHED, ZONE_POLISHED_ROTOR),
        (x_face + cap_protrusion, 0.0, COL_POLISHED, ZONE_POLISHED_ROTOR),
    ]
    add_revolved_profile(bm, profile, segs=30, closed_profile=False)
    # Back cap to close hub
    add_disc_x(bm, x_face - 0.045, 0.0, r_outer, 24, COL_DARK_BARREL, ZONE_DARK_BARREL, flip_normal=True)

    if hex_cap:
        add_cylinder_x(
            bm, Vector((0.0, 0.0, 0.0)), 0.092,
            x_face - 0.015, x_face + cap_protrusion + 0.025,
            6, COL_POLISHED, ZONE_POLISHED_ROTOR,
        )

    # 5 lug pockets (dark) + 5 hex lug nuts (polished)
    for k in range(5):
        ang = 2.0 * math.pi * k / 5.0
        cy = r_lug * math.cos(ang)
        cz = r_lug * math.sin(ang)
        add_cylinder_x(
            bm, Vector((0.0, cy, cz)), 0.027,
            x_face - 0.032, x_face - 0.018, 10,
            COL_DARK_BARREL, ZONE_DARK_BARREL,
        )
        add_cylinder_x(
            bm, Vector((0.0, cy, cz)), 0.018,
            x_face - 0.022, x_face + 0.008, 6,
            COL_POLISHED, ZONE_POLISHED_ROTOR,
        )


def add_perimeter_rivets(bm: bmesh.types.BMesh, r_rivet: float, x_pos: float, count: int = 24):
    for k in range(count):
        ang = 2.0 * math.pi * k / count
        add_cylinder_x(
            bm,
            Vector((0.0, r_rivet * math.cos(ang), r_rivet * math.sin(ang))),
            0.010,
            x_pos - 0.004,
            x_pos + 0.011,
            6,
            COL_POLISHED,
            ZONE_POLISHED_ROTOR,
        )


# ==============================================================================
# 3. 10 Iconic GT2 Wheel Shop 3D Rims
# ==============================================================================

def build_rim_stock_oem() -> bmesh.types.BMesh:
    """RIM_STOCK_OEM: clean GT2 factory 5-spoke concave alloy"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.065, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.285, r_outer=0.210, cap_protrusion=0.022)
    for k in range(5):
        ang = 2.0 * math.pi * k / 5.0
        stations = [
            (0.185, 0.278, 0.135, 0.048),
            (0.320, 0.308, 0.122, 0.044),
            (0.490, 0.348, 0.108, 0.040),
            (0.635, 0.372, 0.118, 0.036),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE)
    return bm


def build_rim_rays_te37() -> bmesh.types.BMesh:
    """RIM_RAYS_TE37: deep concave 6-spoke Volk/Rays forged"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.085, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.245, r_outer=0.205, cap_protrusion=0.018)
    for k in range(6):
        ang = 2.0 * math.pi * k / 6.0
        stations = [
            (0.180, 0.240, 0.108, 0.046),
            (0.310, 0.278, 0.100, 0.042),
            (0.480, 0.330, 0.092, 0.038),
            (0.632, 0.355, 0.096, 0.034),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.90)
    return bm


def build_rim_enkei_rp01() -> bmesh.types.BMesh:
    """RIM_ENKEI_RP01: classic 5-spoke split-lip JDM street"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.075, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.295, r_outer=0.195, cap_protrusion=0.028)
    for k in range(5):
        ang = 2.0 * math.pi * k / 5.0
        stations = [
            (0.175, 0.290, 0.092, 0.042),
            (0.340, 0.322, 0.076, 0.038),
            (0.510, 0.350, 0.068, 0.035),
            (0.635, 0.365, 0.088, 0.032),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.72)
    return bm


def build_rim_bbs_lm() -> bmesh.types.BMesh:
    """RIM_BBS_LM: 2-piece stepped chrome lip + 10-pair Y-mesh + hex center cap"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.105, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.275, r_outer=0.190, cap_protrusion=0.035, hex_cap=True)
    # 10 Y-pairs (20 angled mesh struts) + 20 perimeter assembly bolts
    for k in range(10):
        ang_base = 2.0 * math.pi * k / 10.0
        for side in (-1.0, 1.0):
            # Inner stem at ang_base, outer tip splayed +- 13 deg
            ang_out = ang_base + side * math.radians(13.5)
            p_in = Vector((0.275, 0.178 * math.cos(ang_base), 0.178 * math.sin(ang_base)))
            p_mid = Vector((0.305, 0.390 * math.cos((ang_base + ang_out) * 0.5),
                            0.390 * math.sin((ang_base + ang_out) * 0.5)))
            p_out = Vector((0.332, 0.628 * math.cos(ang_out), 0.628 * math.sin(ang_out)))
            for a, b, w in ((p_in, p_mid, 0.036), (p_mid, p_out, 0.032)):
                d = (b - a)
                length = d.length
                dir_v = d.normalized()
                ax = Vector((1.0, 0.0, 0.0))
                perp = ax.cross(dir_v).normalized()
                norm = dir_v.cross(perp).normalized()
                add_box_oriented(
                    bm, (a + b) * 0.5, norm, dir_v, perp,
                    sx=0.032, sy=length + 0.015, sz=w,
                    rgba=COL_SPOKE_NEUTRAL, zone_u=ZONE_RIM_SPOKE,
                )
    add_perimeter_rivets(bm, r_rivet=0.630, x_pos=0.335, count=20)
    return bm


def build_rim_watanabe_rs8() -> bmesh.types.BMesh:
    """RIM_WATANABE_RS8: classic 8-spoke curved banana-spoke JDM heritage"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.115, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.255, r_outer=0.195, cap_protrusion=0.038)
    for k in range(8):
        ang = 2.0 * math.pi * k / 8.0
        # Curved banana profile arching outward toward +X in the middle
        stations = [
            (0.175, 0.255, 0.095, 0.048),
            (0.320, 0.312, 0.112, 0.052),
            (0.475, 0.336, 0.105, 0.048),
            (0.622, 0.320, 0.088, 0.040),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.62)
    return bm


def build_rim_oz_superturismo() -> bmesh.types.BMesh:
    """RIM_OZ_SUPERTURISMO: 16-spoke tarmac rally multi-spoke"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.050, stepped_lip=False)
    add_5lug_hub(bm, x_face=0.315, r_outer=0.220, cap_protrusion=0.025)
    for k in range(16):
        ang = 2.0 * math.pi * k / 16.0
        stations = [
            (0.195, 0.312, 0.044, 0.040),
            (0.380, 0.345, 0.038, 0.036),
            (0.550, 0.372, 0.035, 0.032),
            (0.640, 0.385, 0.038, 0.028),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.80)
    return bm


def build_rim_speedline_corse() -> bmesh.types.BMesh:
    """RIM_SPEEDLINE_CORSE: 5-spoke Group A rally deep-dish"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.100, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.265, r_outer=0.215, cap_protrusion=0.025)
    # Recessed inner strengthening ring
    ring_prof = [
        (0.285, 0.505, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.315, 0.505, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.315, 0.545, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.285, 0.545, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
    ]
    add_revolved_profile(bm, ring_prof, segs=40, closed_profile=True)
    for k in range(5):
        ang = 2.0 * math.pi * k / 5.0
        stations = [
            (0.185, 0.265, 0.165, 0.056),
            (0.350, 0.295, 0.155, 0.052),
            (0.510, 0.322, 0.145, 0.048),
            (0.628, 0.335, 0.160, 0.042),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.86)
    return bm


def build_rim_advan_rg() -> bmesh.types.BMesh:
    """RIM_ADVAN_RG: 6-spoke stepped lightweight track"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.068, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.275, r_outer=0.195, cap_protrusion=0.020)
    for k in range(6):
        ang = 2.0 * math.pi * k / 6.0
        stations = [
            (0.175, 0.272, 0.095, 0.044),
            (0.295, 0.310, 0.072, 0.040),
            (0.490, 0.348, 0.062, 0.036),
            (0.634, 0.368, 0.078, 0.032),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.76)
    return bm


def build_rim_work_equip() -> bmesh.types.BMesh:
    """RIM_WORK_EQUIP: 4-spoke cross-star deep dish with rivets"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.125, stepped_lip=True)
    add_5lug_hub(bm, x_face=0.255, r_outer=0.210, cap_protrusion=0.036)
    for k in range(4):
        ang = 2.0 * math.pi * k / 4.0 + math.radians(45.0)
        stations = [
            (0.185, 0.262, 0.185, 0.052),
            (0.340, 0.285, 0.155, 0.048),
            (0.500, 0.305, 0.175, 0.044),
            (0.625, 0.310, 0.210, 0.038),
        ]
        add_lofted_spoke(bm, ang, stations, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE, bevel_top=0.84)
    add_perimeter_rivets(bm, r_rivet=0.625, x_pos=0.316, count=20)
    return bm


def build_rim_lm_centerlock() -> bmesh.types.BMesh:
    """RIM_LM_CENTERLOCK: Le Mans aero centerlock turbine wheel"""
    bm = bmesh.new()
    add_rim_barrel(bm, lip_depth=0.055, stepped_lip=False)

    # Centerlock hub + prominent hex nut + aero disc shroud
    hub_prof = [
        (0.250, 0.170, COL_DARK_BARREL, ZONE_DARK_BARREL),
        (0.355, 0.165, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.355, 0.110, COL_DARK_BARREL, ZONE_DARK_BARREL),
        (0.335, 0.095, COL_DARK_BARREL, ZONE_DARK_BARREL),
        (0.335, 0.0, COL_DARK_BARREL, ZONE_DARK_BARREL),
    ]
    add_revolved_profile(bm, hub_prof, segs=30, closed_profile=False)
    add_disc_x(bm, 0.250, 0.0, 0.170, 24, COL_DARK_BARREL, ZONE_DARK_BARREL, flip_normal=True)
    # Centerlock hex nut
    add_cylinder_x(
        bm, Vector((0.0, 0.0, 0.0)), 0.082, 0.330, 0.405, 6,
        COL_POLISHED, ZONE_POLISHED_ROTOR,
    )
    add_cylinder_x(
        bm, Vector((0.0, 0.0, 0.0)), 0.048, 0.402, 0.422, 12,
        COL_DARK_BARREL, ZONE_DARK_BARREL,
    )

    # Outer aero ring + 14 angled turbine cooling blades
    aero_ring = [
        (0.350, 0.545, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.382, 0.545, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.382, 0.635, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
        (0.350, 0.635, COL_SPOKE_NEUTRAL, ZONE_RIM_SPOKE),
    ]
    add_revolved_profile(bm, aero_ring, segs=44, closed_profile=True)

    for k in range(14):
        ang = 2.0 * math.pi * k / 14.0
        # Angled turbine fin
        rad = Vector((0.0, math.cos(ang), math.sin(ang)))
        tan = Vector((0.0, -math.sin(ang), math.cos(ang)))
        blade_dir = (rad * 0.88 + tan * 0.47).normalized()
        blade_perp = Vector((0.0, -blade_dir.z, blade_dir.y))
        tilt_x = (Vector((0.88, 0.0, 0.0)) + blade_perp * 0.47).normalized()
        tilt_z = blade_dir.cross(tilt_x).normalized()
        add_box_oriented(
            bm,
            center=Vector((0.338, 0.0, 0.0)) + rad * 0.335,
            x_dir=tilt_x,
            y_dir=blade_dir,
            z_dir=tilt_z,
            sx=0.048,
            sy=0.350,
            sz=0.022,
            rgba=COL_SPOKE_NEUTRAL,
            zone_u=ZONE_RIM_SPOKE,
        )
    return bm


# ==============================================================================
# GLB Export & Verification
# ==============================================================================

def export_gt2_wheels_glb(glb_out: Path, objs: list[bpy.types.Object]) -> int:
    glb_out.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.export_scene.gltf(
        filepath=str(glb_out),
        export_format="GLB",
        use_selection=True,
        export_yup=True,
        export_apply=True,
        export_attributes=True,
        export_texcoords=True,
        export_materials="EXPORT",
    )
    size_bytes = glb_out.stat().st_size
    print(f"[EXPORT] {glb_out} -> {size_bytes:,} bytes ({size_bytes / (1024 * 1024):.3f} MB)")
    return size_bytes


def verify_glb(glb_path: Path, expected_names: list[str]):
    data = glb_path.read_bytes()
    size_bytes = len(data)
    assert size_bytes <= 2 * 1024 * 1024, f"GLB size {size_bytes} exceeds 2.0 MB limit!"
    magic, version, _ = struct.unpack_from("<III", data, 0)
    assert magic == 0x46546C67 and version == 2
    chunk_len, chunk_type = struct.unpack_from("<II", data, 12)
    assert chunk_type == 0x4E4F534A
    gltf = json.loads(data[20 : 20 + chunk_len].decode("utf-8"))

    nodes = {n["name"]: n for n in gltf.get("nodes", []) if "name" in n}
    meshes = gltf.get("meshes", [])
    accessors = gltf.get("accessors", [])

    total_tris = 0
    for name in expected_names:
        assert name in nodes, f"Missing node '{name}' in GLB!"
        mesh_idx = nodes[name]["mesh"]
        prim = meshes[mesh_idx]["primitives"][0]
        attrs = prim["attributes"]
        for req in ("POSITION", "NORMAL", "TEXCOORD_0", "COLOR_0"):
            assert req in attrs, f"Node '{name}' missing {req}!"
        idx_acc = accessors[prim["indices"]]
        tris = idx_acc["count"] // 3
        total_tris += tris
        pos_acc = accessors[attrs["POSITION"]]
        print(
            f"  [MESH] {name:20s} | tris={tris:5d} | min={[round(v,3) for v in pos_acc['min']]} | max={[round(v,3) for v in pos_acc['max']]}"
        )
    print(f"[VERIFY] All {len(expected_names)} named meshes OK! Total tris={total_tris:,}, size={size_bytes:,} bytes")


# ==============================================================================
# Studio QA Render (Cycles OPTIX with fallback to BLENDER_EEVEE)
# ==============================================================================

def setup_studio_render(scene: bpy.types.Scene):
    scene.render.resolution_x = 1920
    scene.render.resolution_y = 1080
    try:
        scene.render.engine = "CYCLES"
        prefs = bpy.context.preferences.addons["cycles"].preferences
        prefs.compute_device_type = "OPTIX"
        prefs.get_devices()
        optix_ok = False
        for dev in prefs.devices:
            is_optix = dev.type == "OPTIX"
            dev.use = is_optix
            if is_optix:
                optix_ok = True
        if not optix_ok:
            raise RuntimeError("No OPTIX GPU")
        scene.cycles.device = "GPU"
        scene.cycles.samples = 48
        scene.cycles.use_adaptive_sampling = True
        scene.cycles.adaptive_threshold = 0.02
        scene.cycles.use_denoising = True
        scene.cycles.denoiser = "OPTIX"
    except Exception as exc:
        print(f"[QA] Cycles OPTIX unavailable ({exc}), falling back to BLENDER_EEVEE")
        scene.render.engine = "BLENDER_EEVEE"

    world = bpy.data.worlds.new("StudioWorld")
    scene.world = world
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.045, 0.050, 0.062, 1.0)
        bg.inputs["Strength"].default_value = 0.45

    def add_area(name: str, loc, rot_deg, energy: float, size: float, color=(1.0, 1.0, 1.0)):
        ldata = bpy.data.lights.new(name=name, type="AREA")
        ldata.energy = energy
        ldata.size = size
        ldata.color = color
        lobj = bpy.data.objects.new(name=name, object_data=ldata)
        lobj.location = loc
        lobj.rotation_euler = tuple(math.radians(a) for a in rot_deg)
        scene.collection.objects.link(lobj)

    add_area("KeyLight", (8.0, -5.0, 6.0), (55.0, 0.0, 52.0), 1600.0, 6.0, (1.0, 0.98, 0.95))
    add_area("FillLight", (6.0, 6.0, 3.0), (70.0, 0.0, 130.0), 750.0, 7.0, (0.85, 0.92, 1.0))
    add_area("RimLight", (-5.0, 0.0, 7.5), (40.0, 0.0, -90.0), 900.0, 6.0, (1.0, 1.0, 1.0))


def render_qa_lineup(scene: bpy.types.Scene, objs_by_name: dict[str, bpy.types.Object]):
    OUT_QA_DIR.mkdir(parents=True, exist_ok=True)
    setup_studio_render(scene)

    rim_names = [
        "RIM_STOCK_OEM",
        "RIM_RAYS_TE37",
        "RIM_ENKEI_RP01",
        "RIM_BBS_LM",
        "RIM_WATANABE_RS8",
        "RIM_OZ_SUPERTURISMO",
        "RIM_SPEEDLINE_CORSE",
        "RIM_ADVAN_RG",
        "RIM_WORK_EQUIP",
        "RIM_LM_CENTERLOCK",
    ]

    # Place 10 rims in a 2x5 studio grid facing +X, angled slightly toward camera (+X, -Y)
    # Hero wheel: TIRE_SPORT + BRAKE_ASSEMBLY + duplicate of RIM_RAYS_TE37?
    # Even better: mount TIRE_SPORT and BRAKE_ASSEMBLY onto RIM_RAYS_TE37 (slot 0,1)
    # or show TIRE_SPORT + BRAKE_ASSEMBLY on RIM_STOCK_OEM and keep all 10 rims clearly visible!
    # Let's place TIRE_SPORT and BRAKE_ASSEMBLY on RIM_STOCK_OEM (top-left hero) so we verify
    # tire/brake/rim fitment, AND all 9 other rims beside it, plus a subtle studio floor.
    for idx, rname in enumerate(rim_names):
        col = idx % 5
        row = idx // 5
        y_pos = (col - 2.0) * 2.25
        z_pos = (0.5 - row) * 2.25 + 1.25
        o = objs_by_name[rname]
        o.location = (0.0, y_pos, z_pos)
        o.rotation_euler = (0.0, 0.0, math.radians(-22.0))

    # Mount TIRE_SPORT and BRAKE_ASSEMBLY onto RIM_STOCK_OEM (idx=0) to verify fitment & caliper clearance
    hero_loc = objs_by_name["RIM_STOCK_OEM"].location
    hero_rot = objs_by_name["RIM_STOCK_OEM"].rotation_euler
    for extra in ("TIRE_SPORT", "BRAKE_ASSEMBLY"):
        eo = objs_by_name[extra]
        eo.location = hero_loc
        eo.rotation_euler = hero_rot

    # Also add a duplicate of BRAKE_ASSEMBLY standalone at bottom-right? No, keep only exported objects
    # or add a clean ground plane for studio grounding
    bpy.ops.mesh.primitive_plane_add(size=24.0, location=(0.0, 0.0, -1.05))
    floor = bpy.context.active_object
    fmat = bpy.data.materials.new("StudioFloor")
    fbsdf = fmat.node_tree.nodes.get("Principled BSDF")
    if fbsdf:
        fbsdf.inputs["Base Color"].default_value = (0.04, 0.042, 0.048, 1.0)
        fbsdf.inputs["Roughness"].default_value = 0.65
    floor.data.materials.append(fmat)

    cam_data = bpy.data.cameras.new("QACam")
    cam_data.lens = 36.0
    cam_obj = bpy.data.objects.new("QACam", cam_data)
    scene.collection.objects.link(cam_obj)
    scene.camera = cam_obj

    cam_pos = Vector((13.6, -2.6, 2.0))
    target = Vector((0.0, 0.0, 1.25))
    direction = (target - cam_pos).normalized()
    cam_obj.location = cam_pos
    cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()

    scene.render.filepath = str(OUT_QA_PNG)
    bpy.ops.render.render(write_still=True)
    print(f"[QA] Rendered {OUT_QA_PNG}")


def main():
    scene = reset_scene()
    mat = make_qa_material()

    builders = [
        ("TIRE_SPORT", build_tire_sport),
        ("BRAKE_ASSEMBLY", build_brake_assembly),
        ("RIM_STOCK_OEM", build_rim_stock_oem),
        ("RIM_RAYS_TE37", build_rim_rays_te37),
        ("RIM_ENKEI_RP01", build_rim_enkei_rp01),
        ("RIM_BBS_LM", build_rim_bbs_lm),
        ("RIM_WATANABE_RS8", build_rim_watanabe_rs8),
        ("RIM_OZ_SUPERTURISMO", build_rim_oz_superturismo),
        ("RIM_SPEEDLINE_CORSE", build_rim_speedline_corse),
        ("RIM_ADVAN_RG", build_rim_advan_rg),
        ("RIM_WORK_EQUIP", build_rim_work_equip),
        ("RIM_LM_CENTERLOCK", build_rim_lm_centerlock),
    ]

    objs = []
    objs_by_name = {}
    for name, fn in builders:
        bm = fn()
        obj = create_mesh_object(name, bm, mat)
        objs.append(obj)
        objs_by_name[name] = obj

    # Export all 12 named meshes centered at (0,0,0)
    export_gt2_wheels_glb(OUT_GLB, objs)
    verify_glb(OUT_GLB, [name for name, _ in builders])

    # Render studio QA lineup
    render_qa_lineup(scene, objs_by_name)


if __name__ == "__main__":
    main()
