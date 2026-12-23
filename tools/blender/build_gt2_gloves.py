import math
import os
import sys
import bpy
import bmesh
from mathutils import Matrix, Vector, Euler

OUT_ASSETS_DIR = r"c:\Users\flowp\gt2\Turismo2VR\app\src\main\assets\cockpit"
OUT_QA_DIR = r"C:\Users\flowp\.gemini\antigravity\brain\f4828fbb-9287-496b-88ce-c7508d8b4b9f"

# UV.x Zone IDs for runtime GloveStyle recoloring
ZONE_GLOVE_BODY = 0.1    # main leather body
ZONE_GLOVE_MID = 0.3     # secondary leather / fingers mid
ZONE_GLOVE_PALM = 0.5    # suede palm grip
ZONE_GLOVE_ACCENT = 0.7  # racing accent stripe & knuckle trim
ZONE_GLOVE_CUFF = 0.9    # cuff sleeve & carbon knuckle armor


def ensure_dirs():
    os.makedirs(OUT_ASSETS_DIR, exist_ok=True)
    os.makedirs(OUT_QA_DIR, exist_ok=True)


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = 'BLENDER_EEVEE'
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 720
    scene.view_settings.view_transform = 'AgX'
    scene.view_settings.look = 'AgX - Medium High Contrast'
    return scene


def make_vertex_color_material(name="GT2_Glove_Mat", roughness=0.46, metallic=0.08):
    mat = bpy.data.materials.new(name=name)
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Roughness"].default_value = roughness
        bsdf.inputs["Metallic"].default_value = metallic
        vcol = nt.nodes.new("ShaderNodeVertexColor")
        vcol.layer_name = "Color"
        nt.links.new(vcol.outputs["Color"], bsdf.inputs["Base Color"])
    return mat


def set_faces_style(bm, faces, rgba, zone_u=ZONE_GLOVE_BODY, v_scale=2.2):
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


def create_mesh_object(name, bm, mat, smooth=True, subdiv_levels=1):
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()

    if not mesh.color_attributes.get("Color"):
        mesh.color_attributes.new(name="Color", type='BYTE_COLOR', domain='CORNER')
    if not mesh.uv_layers.get("UVMap"):
        mesh.uv_layers.new(name="UVMap")

    if smooth and len(mesh.polygons) > 0:
        mesh.polygons.foreach_set('use_smooth', [True] * len(mesh.polygons))
        mesh.set_sharp_from_angle(angle=math.radians(48.0))

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    if mat:
        obj.data.materials.append(mat)

    if subdiv_levels > 0 and len(mesh.polygons) > 0:
        sub = obj.modifiers.new(name="Subsurf", type='SUBSURF')
        sub.levels = subdiv_levels
        sub.render_levels = subdiv_levels

    if len(mesh.polygons) > 0:
        wn = obj.modifiers.new(name="WeightedNormal", type='WEIGHTED_NORMAL')
        wn.keep_sharp = True
    return obj


def export_glb(obj, filename):
    bpy.ops.object.select_all(action='DESELECT')
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    path = os.path.join(OUT_ASSETS_DIR, filename)
    bpy.ops.export_scene.gltf(
        filepath=path,
        export_format='GLB',
        use_selection=True,
        export_yup=True,
        export_apply=True,
        export_attributes=True,
        export_texcoords=True,
        export_materials='EXPORT',
    )
    print(f"Exported {path}")


def catmull_rom_chain(points, radii, samples_per_seg=3):
    """Smoothly subdivide a polyline + radii via Catmull-Rom interpolation."""
    pts = [Vector(p) for p in points]
    n = len(pts)
    if n < 2:
        return pts, list(radii)
    ext_p = [pts[0] + (pts[0] - pts[1])] + pts + [pts[-1] + (pts[-1] - pts[-2])]
    ext_r = [radii[0]] + list(radii) + [radii[-1]]

    out_p = []
    out_r = []
    for i in range(1, len(ext_p) - 2):
        p0, p1, p2, p3 = ext_p[i - 1], ext_p[i], ext_p[i + 1], ext_p[i + 2]
        r1, r2 = ext_r[i], ext_r[i + 1]
        steps = samples_per_seg if i < len(ext_p) - 3 else samples_per_seg + 1
        for s in range(steps):
            t = s / float(samples_per_seg)
            t2 = t * t
            t3 = t2 * t
            pos = 0.5 * (
                (2.0 * p1)
                + (-p0 + p2) * t
                + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2
                + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3
            )
            rad = r1 + (r2 - r1) * t
            out_p.append(pos)
            out_r.append(rad)
    return out_p, out_r


def add_organic_tube(bm, points, radii_xy, segs=14, col=(0.10, 0.11, 0.13, 1.0),
                     cap_start=True, cap_end=True, round_tip=True, twist_vec=None, zone_u=ZONE_GLOVE_BODY):
    """Lofted elliptical/organic tube along 3D points with optional rounded fingertip cap."""
    n = len(points)
    if n < 2:
        return []
    rings = []
    prev_x = None
    for idx, pt in enumerate(points):
        pt = Vector(pt)
        if idx == 0:
            tangent = (Vector(points[1]) - pt).normalized()
        elif idx == n - 1:
            tangent = (pt - Vector(points[-2])).normalized()
        else:
            tangent = (Vector(points[idx + 1]) - Vector(points[idx - 1])).normalized()
        if tangent.length < 1e-6:
            tangent = Vector((0, 1, 0))

        if prev_x is None:
            ref = Vector(twist_vec) if twist_vec is not None else (
                Vector((0, 0, 1)) if abs(tangent.z) < 0.90 else Vector((1, 0, 0))
            )
            x_ax = ref - tangent * ref.dot(tangent)
            if x_ax.length < 1e-5:
                x_ax = Vector((1, 0, 0))
            x_ax.normalize()
        else:
            # Parallel transport frame to avoid twisting seams
            x_ax = prev_x - tangent * prev_x.dot(tangent)
            if x_ax.length < 1e-5:
                x_ax = prev_x
            x_ax.normalize()
        prev_x = x_ax
        y_ax = tangent.cross(x_ax).normalized()

        rx, ry = radii_xy[idx]
        ring = []
        for s in range(segs):
            a = (2.0 * math.pi * s) / segs
            offset = x_ax * (math.cos(a) * rx) + y_ax * (math.sin(a) * ry)
            ring.append(bm.verts.new(pt + offset))
        rings.append(ring)

    new_faces = []
    for idx in range(len(rings) - 1):
        r0 = rings[idx]
        r1 = rings[idx + 1]
        for s in range(segs):
            ns = (s + 1) % segs
            new_faces.append(bm.faces.new((r0[s], r0[ns], r1[ns], r1[s])))

    if cap_start:
        if round_tip:
            p_start = Vector(points[0])
            t_start = (Vector(points[1]) - p_start).normalized()
            r_avg = 0.5 * (radii_xy[0][0] + radii_xy[0][1])
            tip_v = bm.verts.new(p_start - t_start * (r_avg * 0.55))
            for s in range(segs):
                ns = (s + 1) % segs
                new_faces.append(bm.faces.new((rings[0][ns], rings[0][s], tip_v)))
        else:
            new_faces.append(bm.faces.new(list(reversed(rings[0]))))

    if cap_end:
        if round_tip:
            p_end = Vector(points[-1])
            t_end = (p_end - Vector(points[-2])).normalized()
            r_avg = 0.5 * (radii_xy[-1][0] + radii_xy[-1][1])
            tip_v = bm.verts.new(p_end + t_end * (r_avg * 0.65))
            for s in range(segs):
                ns = (s + 1) % segs
                new_faces.append(bm.faces.new((rings[-1][s], rings[-1][ns], tip_v)))
        else:
            new_faces.append(bm.faces.new(rings[-1]))

    set_faces_style(bm, new_faces, col, zone_u=zone_u)
    return new_faces


def add_lofted_sections(bm, sections, segs=18, col=(0.10, 0.11, 0.13, 1.0),
                        cap_start=True, cap_end=True, round_end=False, zone_u=ZONE_GLOVE_BODY):
    """
    Loft a series of custom 3D cross-section rings.
    Each section is (center: Vector, x_axis: Vector, y_axis: Vector, rx: float, ry: float, pinch_inward: float).
    """
    rings = []
    for center, x_ax, y_ax, rx, ry, pinch in sections:
        c = Vector(center)
        xa = Vector(x_ax).normalized()
        ya = Vector(y_ax).normalized()
        ring = []
        for s in range(segs):
            a = (2.0 * math.pi * s) / segs
            ca = math.cos(a)
            sa = math.sin(a)
            # Subtle anatomical palm-cup flattening/concavity on the -X (rim-facing) side
            local_x = ca * rx
            if ca < 0.0 and pinch != 0.0:
                local_x *= (1.0 - pinch * (-ca))
            ring.append(bm.verts.new(c + xa * local_x + ya * (sa * ry)))
        rings.append(ring)

    new_faces = []
    for idx in range(len(rings) - 1):
        r0 = rings[idx]
        r1 = rings[idx + 1]
        for s in range(segs):
            ns = (s + 1) % segs
            new_faces.append(bm.faces.new((r0[s], r0[ns], r1[ns], r1[s])))

    if cap_start:
        new_faces.append(bm.faces.new(list(reversed(rings[0]))))
    if cap_end:
        if round_end:
            c_end = Vector(sections[-1][0])
            c_prev = Vector(sections[-2][0])
            fwd = (c_end - c_prev).normalized()
            tip_v = bm.verts.new(c_end + fwd * 0.008)
            for s in range(segs):
                ns = (s + 1) % segs
                new_faces.append(bm.faces.new((rings[-1][s], rings[-1][ns], tip_v)))
        else:
            new_faces.append(bm.faces.new(rings[-1]))

    set_faces_style(bm, new_faces, col, zone_u=zone_u)
    return new_faces


def add_ellipsoid(bm, center, radii, rot_euler=(0, 0, 0), u_segs=14, v_segs=10, col=(0.12, 0.12, 0.14, 1.0), zone_u=ZONE_GLOVE_BODY):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, 'XYZ').to_matrix().to_4x4()
    ret = bmesh.ops.create_uvsphere(bm, u_segments=u_segs, v_segments=v_segs, radius=1.0)
    verts = ret['verts']
    for v in verts:
        v.co.x *= radii[0]
        v.co.y *= radii[1]
        v.co.z *= radii[2]
        v.co = m @ v.co
    faces = list({f for v in verts for f in v.link_faces})
    set_faces_style(bm, faces, col, zone_u=zone_u)
    return faces


def add_armor_plate(bm, center, size, rot_euler=(0, 0, 0), col=(0.16, 0.17, 0.20, 1.0), bevel_amt=0.004, zone_u=ZONE_GLOVE_CUFF):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, 'XYZ').to_matrix().to_4x4()
    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts = ret['verts']
    for v in verts:
        v.co.x *= size[0]
        v.co.y *= size[1]
        v.co.z *= size[2]
        v.co = m @ v.co
    faces = list({f for v in verts for f in v.link_faces})
    set_faces_style(bm, faces, col, zone_u=zone_u)
    if bevel_amt > 0.0:
        edges = list({e for f in faces for e in f.edges})
        bev = bmesh.ops.bevel(bm, geom=edges, offset=bevel_amt, segments=2, affect='EDGES')
        bev_faces = [f for f in bev.get('faces', []) if f.is_valid]
        set_faces_style(bm, bev_faces, col, zone_u=zone_u)
    return faces


# ==============================================================================
# ORGANIC RACING GLOVE BUILDER
# ==============================================================================
def build_racing_glove(is_left=False, is_open=False):
    """
    Build an anatomical GT2 motorsport racing glove.
    Right hand at 3 o'clock (+X rim):
      - Rim tube runs along Blender Z at (0, 0, Z), radius ~0.019m.
      - Driver is at -Y, car front is +Y, steering wheel hub is at -X.
      - Palm cups the inner/driver-facing side of the rim (-X, -Y).
      - Back of hand & carbon knuckle armor face OUTWARD (+X) and toward driver (-Y).
      - 4 fingers extend from outer knuckles (+X, -Y) forward around outer (+X) -> front (+Y) -> inner-front (-X, +Y).
      - Thumb wraps from inner-upper palm (-X, -Y, +Z) onto the inner/driver-facing front of the rim.
      - Wrist & racing sleeve extend back toward -Y, tapering slightly inward (-X) and downward (-Z).
    """
    bm = bmesh.new()

    # GT2 Motorsport Glove Palette
    leather_dark = (0.075, 0.082, 0.098, 1.0)
    leather_mid = (0.125, 0.140, 0.172, 1.0)
    suede_palm = (0.048, 0.052, 0.062, 1.0)
    carbon_armor = (0.165, 0.175, 0.205, 1.0)
    cuff_navy = (0.085, 0.150, 0.320, 1.0)
    stripe_crimson = (0.86, 0.14, 0.16, 1.0)
    stripe_white = (0.90, 0.92, 0.95, 1.0)

    # 1. Contoured Forearm Sleeve & Wrist (single continuous lofted mesh with per-band colors)
    # Extends back toward -Y, tapering slightly inward (-X) and downward (-Z)
    sleeve_sections = [
        # (center, x_ax, y_ax, rx, ry, pinch, band_col, zone_u)
        (Vector((-0.029, -0.255, -0.035)), Vector((0.88, -0.47, 0.0)), Vector((0.0, 0.0, 1.0)), 0.035, 0.040, 0.0, cuff_navy, ZONE_GLOVE_CUFF),
        (Vector((-0.022, -0.215, -0.027)), Vector((0.88, -0.47, 0.0)), Vector((0.0, 0.0, 1.0)), 0.0335, 0.0385, 0.0, cuff_navy, ZONE_GLOVE_CUFF),
        (Vector((-0.016, -0.175, -0.020)), Vector((0.88, -0.47, 0.0)), Vector((0.0, 0.0, 1.0)), 0.032, 0.037, 0.0, stripe_white, ZONE_GLOVE_ACCENT),
        (Vector((-0.013, -0.158, -0.017)), Vector((0.87, -0.49, 0.0)), Vector((0.0, 0.0, 1.0)), 0.031, 0.036, 0.0, stripe_crimson, ZONE_GLOVE_ACCENT),
        (Vector((-0.010, -0.140, -0.014)), Vector((0.86, -0.51, 0.0)), Vector((0.0, 0.0, 1.0)), 0.0295, 0.035, 0.0, cuff_navy, ZONE_GLOVE_CUFF),
        (Vector((-0.006, -0.118, -0.010)), Vector((0.85, -0.52, 0.0)), Vector((0.0, 0.0, 1.0)), 0.0275, 0.034, 0.0, cuff_navy, ZONE_GLOVE_CUFF),
        (Vector((-0.003, -0.102, -0.007)), Vector((0.84, -0.54, 0.0)), Vector((0.0, 0.0, 1.0)), 0.026, 0.033, 0.0, leather_dark, ZONE_GLOVE_BODY),
    ]
    sleeve_rings = []
    for center, x_ax, y_ax, rx, ry, pinch, _, _ in sleeve_sections:
        c = Vector(center)
        xa = Vector(x_ax).normalized()
        ya = Vector(y_ax).normalized()
        ring = []
        for s in range(18):
            a = (2.0 * math.pi * s) / 18
            ring.append(bm.verts.new(c + xa * (math.cos(a) * rx) + ya * (math.sin(a) * ry)))
        sleeve_rings.append(ring)
    for idx in range(len(sleeve_rings) - 1):
        r0 = sleeve_rings[idx]
        r1 = sleeve_rings[idx + 1]
        band_faces = []
        for s in range(18):
            ns = (s + 1) % 18
            band_faces.append(bm.faces.new((r0[s], r0[ns], r1[ns], r1[s])))
        set_faces_style(bm, band_faces, sleeve_sections[idx][6], zone_u=sleeve_sections[idx][7])
    cap_faces = [bm.faces.new(list(reversed(sleeve_rings[0])))]
    set_faces_style(bm, cap_faces, cuff_navy, zone_u=ZONE_GLOVE_CUFF)

    # Velcro wrist strap wrapping cleanly over the outer/back of wrist (+X, -Y)
    add_armor_plate(
        bm,
        center=Vector((0.017, -0.098, -0.005)),
        size=(0.014, 0.024, 0.052),
        rot_euler=(0.0, 0.0, -0.54),
        col=leather_mid,
        bevel_amt=0.0035,
        zone_u=ZONE_GLOVE_MID,
    )

    # 2. Organic Lofted Palm & Metacarpal Hand Body
    # Cups the inner/driver-facing side of the rim (-X, -Y), while back of hand faces (+X, -Y).
    if not is_open:
        palm_sections = [
            (Vector((-0.003, -0.102, -0.007)), Vector((0.84, -0.54, 0.0)), Vector((0.0, 0.0, 1.0)), 0.026, 0.033, 0.0),
            (Vector(( 0.002, -0.072, -0.003)), Vector((0.82, -0.57, 0.0)), Vector((0.0, 0.0, 1.0)), 0.024, 0.041, 0.14),
            (Vector(( 0.007, -0.042,  0.000)), Vector((0.80, -0.60, 0.0)), Vector((0.0, 0.0, 1.0)), 0.022, 0.044, 0.24),
            (Vector(( 0.013, -0.016,  0.000)), Vector((0.78, -0.62, 0.0)), Vector((0.0, 0.0, 1.0)), 0.019, 0.042, 0.22),
            (Vector(( 0.021, -0.002,  0.000)), Vector((0.76, -0.65, 0.0)), Vector((0.0, 0.0, 1.0)), 0.014, 0.038, 0.12),
        ]
    else:
        # Open hand aligned with 6DoF Quest Touch (-Z forward = Blender +Y, +Y up = Blender +Z)
        palm_sections = [
            (Vector((-0.003, -0.102, -0.007)), Vector((0.92, -0.39, 0.0)), Vector((0.0, 0.0, 1.0)), 0.025, 0.033, 0.0),
            (Vector(( 0.001, -0.070, -0.003)), Vector((0.94, -0.34, 0.0)), Vector((0.0, 0.0, 1.0)), 0.023, 0.040, 0.10),
            (Vector(( 0.004, -0.036,  0.000)), Vector((0.96, -0.28, 0.0)), Vector((0.0, 0.0, 1.0)), 0.020, 0.043, 0.15),
            (Vector(( 0.006, -0.004,  0.001)), Vector((0.98, -0.20, 0.0)), Vector((0.0, 0.0, 1.0)), 0.017, 0.041, 0.12),
            (Vector(( 0.007,  0.014,  0.001)), Vector((0.99, -0.12, 0.0)), Vector((0.0, 0.0, 1.0)), 0.013, 0.037, 0.08),
        ]
    add_lofted_sections(bm, palm_sections, segs=18, col=leather_dark, cap_start=False, cap_end=True, round_end=True, zone_u=ZONE_GLOVE_BODY)

    # Padded suede palm grip patch on the INNER / DRIVER-FACING side (-X, -Y)
    if not is_open:
        add_ellipsoid(
            bm,
            center=(-0.008, -0.026, -0.001),
            radii=(0.010, 0.026, 0.035),
            rot_euler=(0.0, 0.0, -0.58),
            u_segs=14,
            v_segs=10,
            col=suede_palm,
            zone_u=ZONE_GLOVE_PALM,
        )
    else:
        add_ellipsoid(
            bm,
            center=(-0.011, -0.026, -0.001),
            radii=(0.009, 0.030, 0.034),
            rot_euler=(0.0, 0.0, -0.22),
            u_segs=14,
            v_segs=10,
            col=suede_palm,
            zone_u=ZONE_GLOVE_PALM,
        )

    # Carbon Knuckle Armor on the OUTER / DRIVER-FACING back of hand (+X, -Y) — NEVER toward -X hub!
    if not is_open:
        knuckle_center = Vector((0.025, -0.022, 0.000))
        knuckle_rot = (0.0, -0.04, -0.60)
    else:
        knuckle_center = Vector((0.021, -0.014, 0.001))
        knuckle_rot = (0.0, -0.04, -0.22)

    add_armor_plate(
        bm,
        center=knuckle_center,
        size=(0.015, 0.032, 0.076),
        rot_euler=knuckle_rot,
        col=carbon_armor,
        bevel_amt=0.0045,
        zone_u=ZONE_GLOVE_CUFF,
    )
    # Crimson racing accent strip on outer knuckle armor
    add_armor_plate(
        bm,
        center=knuckle_center + Vector((0.0055, -0.004, 0.000)),
        size=(0.0045, 0.008, 0.062),
        rot_euler=knuckle_rot,
        col=stripe_crimson,
        bevel_amt=0.0015,
        zone_u=ZONE_GLOVE_ACCENT,
    )

    # 3. Four Smooth Organic Subdivided Fingers (Index, Middle, Ring, Pinky)
    # Extend from outer knuckles (+X, -Y) forward around outer (+X) -> front (+Y) -> inner-front (-X, +Y)
    finger_specs = [
        # (z_off, base_r, col, zone_u)
        ( 0.030, 0.0098, leather_mid,  ZONE_GLOVE_MID),   # Index
        ( 0.010, 0.0102, leather_dark, ZONE_GLOVE_BODY),  # Middle
        (-0.011, 0.0096, leather_mid,  ZONE_GLOVE_MID),   # Ring
        (-0.031, 0.0086, leather_dark, ZONE_GLOVE_BODY),  # Pinky
    ]

    for idx_f, (z_off, fr, fcol, fzone) in enumerate(finger_specs):
        # Slight anatomical cascade so pinky sits slightly further back than middle
        y_knuckle_shift = -0.003 * abs(idx_f - 1.2)
        if not is_open:
            knuckle = Vector((0.024, -0.004 + y_knuckle_shift, z_off))
            # Wrap cleanly around the 0.019m rim tube at (0, 0, z_off):
            # outer (+X, -Y) -> outer-front (+X, +Y) -> front (+Y) -> inner-front (-X, +Y)
            p1 = Vector((0.028,  0.015, z_off))
            p2 = Vector((0.009,  0.028, z_off))
            p3 = Vector((-0.015, 0.022, z_off))
            ctrl_pts = [knuckle, p1, p2, p3]
            ctrl_rad = [fr * 1.06, fr * 0.98, fr * 0.88, fr * 0.76]
        else:
            knuckle = Vector((0.010, 0.010 + y_knuckle_shift, z_off))
            # Natural semi-open reaching pose pointing forward (+Y in Blender = -Z OpenXR)
            scale_len = 1.0 - 0.08 * max(0, idx_f - 1)
            p1 = knuckle + Vector((-0.002, 0.030 * scale_len, 0.0))
            p2 = p1 + Vector((-0.011, 0.024 * scale_len, 0.0))
            p3 = p2 + Vector((-0.014, 0.015 * scale_len, 0.0))
            ctrl_pts = [knuckle, p1, p2, p3]
            ctrl_rad = [fr * 1.05, fr * 0.96, fr * 0.86, fr * 0.74]

        smooth_pts, smooth_r = catmull_rom_chain(ctrl_pts, ctrl_rad, samples_per_seg=3)
        # Slightly oval finger cross-section (wider in Z, flatter radially)
        radii_xy = [(r * 0.94, r * 1.05) for r in smooth_r]
        add_organic_tube(
            bm,
            smooth_pts,
            radii_xy,
            segs=12,
            col=fcol,
            cap_start=True,
            cap_end=True,
            round_tip=True,
            twist_vec=(0.0, 0.0, 1.0),
            zone_u=fzone,
        )
        # Individual proximal knuckle guard on outer-back of each finger
        add_ellipsoid(
            bm,
            center=knuckle + Vector((0.004, -0.002, 0.0)),
            radii=(fr * 0.55, fr * 0.75, fr * 0.85),
            col=carbon_armor,
            zone_u=ZONE_GLOVE_CUFF,
        )

    # 4. Thumb (wraps from inner-upper palm (-X, -Y, +Z) onto inner/driver-facing front of rim)
    if not is_open:
        thumb_pts = [
            Vector((-0.010, -0.042, 0.022)),
            Vector((-0.018, -0.024, 0.033)),
            Vector((-0.014, -0.002, 0.034)),
            Vector((-0.002,  0.015, 0.026)),
        ]
        thumb_r = [0.0135, 0.0118, 0.0104, 0.0088]
    else:
        thumb_pts = [
            Vector((-0.010, -0.040, 0.024)),
            Vector((-0.016, -0.016, 0.038)),
            Vector((-0.018,  0.008, 0.045)),
            Vector((-0.015,  0.028, 0.046)),
        ]
        thumb_r = [0.0135, 0.0118, 0.0104, 0.0088]

    t_pts, t_r = catmull_rom_chain(thumb_pts, thumb_r, samples_per_seg=3)
    add_organic_tube(
        bm,
        t_pts,
        [(r * 0.96, r * 1.06) for r in t_r],
        segs=12,
        col=leather_mid,
        cap_start=True,
        cap_end=True,
        round_tip=True,
        twist_vec=(1.0, 0.0, 0.0),
        zone_u=ZONE_GLOVE_MID,
    )

    if is_left:
        # Mirror cleanly across X=0 for Left Hand at 9 o'clock (-X) and fix outward CCW normals
        bmesh.ops.scale(bm, vec=(-1.0, 1.0, 1.0), verts=bm.verts)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)

    return bm


def setup_qa_studio(scene):
    world = bpy.data.worlds.new("QA_World")
    scene.world = world
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs[0].default_value = (0.14, 0.16, 0.20, 1.0)
        bg.inputs[1].default_value = 0.7

    key_data = bpy.data.lights.new("KeyLight", type='AREA')
    key_data.energy = 110.0
    key_data.size = 0.9
    key_obj = bpy.data.objects.new("KeyLight", key_data)
    key_obj.location = (0.45, -0.75, 0.75)
    scene.collection.objects.link(key_obj)

    fill_data = bpy.data.lights.new("FillLight", type='AREA')
    fill_data.energy = 55.0
    fill_data.size = 1.2
    fill_obj = bpy.data.objects.new("FillLight", fill_data)
    fill_obj.location = (-0.65, -0.55, 0.45)
    scene.collection.objects.link(fill_obj)

    front_data = bpy.data.lights.new("FrontLight", type='AREA')
    front_data.energy = 70.0
    front_data.size = 1.0
    front_obj = bpy.data.objects.new("FrontLight", front_data)
    front_obj.location = (0.0, 0.85, 0.35)
    scene.collection.objects.link(front_obj)


def point_cam(cam_obj, loc, target):
    cam_obj.location = Vector(loc)
    direction = Vector(target) - cam_obj.location
    cam_obj.rotation_euler = direction.to_track_quat('-Z', 'Y').to_euler()


def render_qa_shots(scene, right_grip_obj, left_grip_obj):
    wheel_path = os.path.join(OUT_ASSETS_DIR, "wheel_jdm_sport.glb")
    if os.path.exists(wheel_path):
        bpy.ops.import_scene.gltf(filepath=wheel_path)
    else:
        print(f"Warning: {wheel_path} not found, rendering gloves without wheel")

    # Position gloves at 3 o'clock (+0.165) and 9 o'clock (-0.165) on the wheel rim
    right_grip_obj.location = (0.165, 0.0, 0.0)
    left_grip_obj.location = (-0.165, 0.0, 0.0)

    cam_data = bpy.data.cameras.new("QA_Cam")
    cam_data.lens = 38.0
    cam_data.clip_start = 0.01
    cam_obj = bpy.data.objects.new("QA_Cam", cam_data)
    scene.collection.objects.link(cam_obj)
    scene.camera = cam_obj

    shots = [
        ("gt2_gloves_qa.png", (0.16, -0.46, 0.18), (0.04, 0.0, 0.0)),
    ]
    for fname, loc, tgt in shots:
        point_cam(cam_obj, loc, tgt)
        scene.render.filepath = os.path.join(OUT_QA_DIR, fname)
        bpy.ops.render.render(write_still=True)
        print(f"Rendered QA shot: {scene.render.filepath}")


def main():
    ensure_dirs()
    scene = reset_scene()
    mat = make_vertex_color_material()

    g_right_grip = create_mesh_object("glove_right_grip", build_racing_glove(False, False), mat, subdiv_levels=1)
    g_left_grip = create_mesh_object("glove_left_grip", build_racing_glove(True, False), mat, subdiv_levels=1)
    g_right_open = create_mesh_object("glove_right_open", build_racing_glove(False, True), mat, subdiv_levels=1)
    g_left_open = create_mesh_object("glove_left_open", build_racing_glove(True, True), mat, subdiv_levels=1)

    export_glb(g_right_grip, "glove_right_grip.glb")
    export_glb(g_left_grip, "glove_left_grip.glb")
    export_glb(g_right_open, "glove_right_open.glb")
    export_glb(g_left_open, "glove_left_open.glb")

    # Hide open gloves for the wheel-gripping QA renders
    g_right_open.hide_render = True
    g_left_open.hide_render = True

    setup_qa_studio(scene)
    render_qa_shots(scene, g_right_grip, g_left_grip)


if __name__ == "__main__":
    main()
