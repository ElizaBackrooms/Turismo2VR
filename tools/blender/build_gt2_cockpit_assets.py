import math
import os
import bpy
import bmesh
from mathutils import Matrix, Vector, Euler

OUT_ASSETS_DIR = r"c:\Users\flowp\gt2\Turismo2VR\app\src\main\assets\cockpit"
OUT_QA_DIR = r"C:\Users\flowp\.gemini\antigravity\brain\f4828fbb-9287-496b-88ce-c7508d8b4b9f"

# Material Zone IDs encoded in uv.x for live Interior Customization in vr_renderer.cpp
ZONE_DASH = 0.1
ZONE_TRIM = 0.3
ZONE_FABRIC = 0.5
ZONE_STITCH = 0.7
ZONE_METAL = 0.9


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


def make_vertex_color_material(name="GT2_VCol_Mat", roughness=0.45, metallic=0.10):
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


def create_mesh_object(name, bm, mat, smooth=True, weighted_normal=True, sharp_angle_deg=48.0):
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
        mesh.set_sharp_from_angle(angle=math.radians(sharp_angle_deg))

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    if mat:
        obj.data.materials.append(mat)

    if weighted_normal and len(mesh.polygons) > 0:
        mod = obj.modifiers.new(name="WeightedNormal", type='WEIGHTED_NORMAL')
        mod.keep_sharp = True
    return obj


def set_faces_style(bm, faces, rgba, zone_u=ZONE_DASH, v_scale=2.2):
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


def catmull_rom_chain(points, subdiv=4):
    pts = [Vector(p) for p in points]
    if len(pts) < 2 or subdiv <= 1:
        return pts
    ext = [pts[0] + (pts[0] - pts[1])] + pts + [pts[-1] + (pts[-1] - pts[-2])]
    out = []
    for i in range(1, len(ext) - 2):
        p0, p1, p2, p3 = ext[i - 1], ext[i], ext[i + 1], ext[i + 2]
        for s in range(subdiv):
            t = s / float(subdiv)
            t2 = t * t
            t3 = t2 * t
            pt = 0.5 * (
                (2.0 * p1)
                + (-p0 + p2) * t
                + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2
                + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3
            )
            out.append(pt)
    out.append(pts[-1])
    return out


def fillet_polyline(points, radius=0.06, arc_segs=5):
    pts = [Vector(p) for p in points]
    if len(pts) < 3:
        return pts
    out = [pts[0]]
    for i in range(1, len(pts) - 1):
        p_prev, p_curr, p_next = pts[i - 1], pts[i], pts[i + 1]
        v1 = p_prev - p_curr
        v2 = p_next - p_curr
        l1, l2 = v1.length, v2.length
        if l1 < 1e-5 or l2 < 1e-5:
            out.append(p_curr)
            continue
        d = min(radius, l1 * 0.42, l2 * 0.42)
        a_pt = p_curr + v1.normalized() * d
        b_pt = p_curr + v2.normalized() * d
        for s in range(arc_segs + 1):
            t = s / float(arc_segs)
            # Quadratic Bezier corner fillet for smooth bend
            q = (1.0 - t) ** 2 * a_pt + 2.0 * (1.0 - t) * t * p_curr + (t ** 2) * b_pt
            out.append(q)
    out.append(pts[-1])
    return out


def add_lofted_sweep(bm, rings, closed_ring=True, cap_start=False, cap_end=False,
                     col=(0.12, 0.12, 0.14, 1.0), zone_u=ZONE_DASH):
    if len(rings) < 2:
        return []
    bm_rings = [[bm.verts.new(Vector(pt)) for pt in r] for r in rings]
    n_pts = len(bm_rings[0])
    new_faces = []
    for i in range(len(bm_rings) - 1):
        r0 = bm_rings[i]
        r1 = bm_rings[i + 1]
        limit = n_pts if closed_ring else n_pts - 1
        for j in range(limit):
            nj = (j + 1) % n_pts
            v00, v01, v11, v10 = r0[j], r0[nj], r1[nj], r1[j]
            if (v00.co - v01.co).length < 1e-6 or (v10.co - v11.co).length < 1e-6:
                continue
            try:
                f = bm.faces.new((v00, v01, v11, v10))
                new_faces.append(f)
            except ValueError:
                pass
    if cap_start and closed_ring and n_pts >= 3:
        try:
            new_faces.append(bm.faces.new(list(reversed(bm_rings[0]))))
        except ValueError:
            pass
    if cap_end and closed_ring and n_pts >= 3:
        try:
            new_faces.append(bm.faces.new(bm_rings[-1]))
        except ValueError:
            pass
    set_faces_style(bm, new_faces, col, zone_u)
    return new_faces


def add_cylinder_segment(bm, p0, p1, r0, r1, segs=14, col=(0.12, 0.12, 0.14, 1.0),
                         zone_u=ZONE_METAL, cap_ends=True):
    p0 = Vector(p0)
    p1 = Vector(p1)
    d = p1 - p0
    if d.length < 1e-6:
        return []
    z_axis = d.normalized()
    up = Vector((0, 0, 1)) if abs(z_axis.z) < 0.92 else Vector((1, 0, 0))
    x_axis = up.cross(z_axis).normalized()
    y_axis = z_axis.cross(x_axis).normalized()

    ring0, ring1 = [], []
    for i in range(segs):
        a = (2.0 * math.pi * i) / segs
        dir_vec = x_axis * math.cos(a) + y_axis * math.sin(a)
        ring0.append(bm.verts.new(p0 + dir_vec * r0))
        ring1.append(bm.verts.new(p1 + dir_vec * r1))

    new_faces = []
    for i in range(segs):
        ni = (i + 1) % segs
        new_faces.append(bm.faces.new((ring0[i], ring0[ni], ring1[ni], ring1[i])))
    if cap_ends:
        new_faces.append(bm.faces.new(list(reversed(ring0))))
        new_faces.append(bm.faces.new(ring1))
    set_faces_style(bm, new_faces, col, zone_u)
    return new_faces


def add_capsule_chain(bm, points, radii, segs=12, col=(0.10, 0.11, 0.13, 1.0),
                      zone_u=ZONE_METAL, cap_start=True, cap_end=True, closed_loop=False):
    if len(points) < 2:
        return []
    rings = []
    n = len(points)
    for idx, pt in enumerate(points):
        pt = Vector(pt)
        if closed_loop:
            tangent = (Vector(points[(idx + 1) % n]) - Vector(points[(idx - 1) % n])).normalized()
        elif idx == 0:
            tangent = (Vector(points[1]) - pt).normalized()
        elif idx == n - 1:
            tangent = (pt - Vector(points[-2])).normalized()
        else:
            tangent = (Vector(points[idx + 1]) - Vector(points[idx - 1])).normalized()
        if tangent.length < 1e-6:
            tangent = Vector((0, 0, 1))
        up = Vector((0, 0, 1)) if abs(tangent.z) < 0.92 else Vector((1, 0, 0))
        x_ax = up.cross(tangent).normalized()
        y_ax = tangent.cross(x_ax).normalized()
        r = radii[idx] if isinstance(radii, (list, tuple)) else radii
        ring = []
        for s in range(segs):
            a = (2.0 * math.pi * s) / segs
            ring.append(bm.verts.new(pt + (x_ax * math.cos(a) + y_ax * math.sin(a)) * r))
        rings.append(ring)

    new_faces = []
    limit = n if closed_loop else n - 1
    for idx in range(limit):
        r0 = rings[idx]
        r1 = rings[(idx + 1) % n]
        for s in range(segs):
            ns = (s + 1) % segs
            new_faces.append(bm.faces.new((r0[s], r0[ns], r1[ns], r1[s])))
    if not closed_loop:
        if cap_start:
            new_faces.append(bm.faces.new(list(reversed(rings[0]))))
        if cap_end:
            new_faces.append(bm.faces.new(rings[-1]))
    set_faces_style(bm, new_faces, col, zone_u)
    return new_faces


def add_smooth_tube(bm, points, radius=0.019, fillet_r=0.07, segs=12,
                    col=(0.82, 0.84, 0.88, 1.0), zone_u=ZONE_METAL, cap_ends=True):
    smooth_pts = fillet_polyline(points, radius=fillet_r, arc_segs=5)
    radii = [radius] * len(smooth_pts)
    return add_capsule_chain(bm, smooth_pts, radii, segs=segs, col=col, zone_u=zone_u,
                             cap_start=cap_ends, cap_end=cap_ends)


def add_beveled_panel(bm, center, size, rot_euler=(0, 0, 0), col=(0.15, 0.15, 0.17, 1.0),
                      zone_u=ZONE_TRIM, bevel_amt=0.004, segments=2):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, 'XYZ').to_matrix().to_4x4()
    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts = ret['verts']
    for v in verts:
        v.co.x *= size[0]
        v.co.y *= size[1]
        v.co.z *= size[2]
        v.co = m @ v.co
    faces = list({f for v in verts for f in v.link_faces})
    set_faces_style(bm, faces, col, zone_u)
    if bevel_amt > 0.0:
        edges = list({e for f in faces for e in f.edges})
        bev = bmesh.ops.bevel(bm, geom=edges, offset=bevel_amt, segments=segments, affect='EDGES')
        bev_faces = [f for f in bev.get('faces', []) if f.is_valid]
        set_faces_style(bm, bev_faces, col, zone_u)
    return faces


def add_ellipsoid(bm, center, radii, rot_euler=(0, 0, 0), u_segs=16, v_segs=12,
                  col=(0.12, 0.12, 0.14, 1.0), zone_u=ZONE_FABRIC):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, 'XYZ').to_matrix().to_4x4()
    ret = bmesh.ops.create_uvsphere(bm, u_segments=u_segs, v_segments=v_segs, radius=1.0)
    verts = ret['verts']
    for v in verts:
        v.co.x *= radii[0]
        v.co.y *= radii[1]
        v.co.z *= radii[2]
        v.co = m @ v.co
    faces = list({f for v in verts for f in v.link_faces})
    set_faces_style(bm, faces, col, zone_u)
    return faces


def add_hex_bolt(bm, pos, normal, radius=0.0032, depth=0.0025, col=(0.78, 0.80, 0.85, 1.0)):
    n = Vector(normal).normalized()
    add_cylinder_segment(bm, Vector(pos), Vector(pos) + n * depth, radius, radius * 0.92,
                         segs=6, col=col, zone_u=ZONE_METAL)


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


# ==============================================================================
# 1. UPGRADED STEERING WHEELS (Rim plane strictly at Y=0, R=0.165m)
# ==============================================================================
def add_sculpted_spoke(bm, ang, r_in, r_out, dish_y, w_in, w_out, thick, col, zone_u=ZONE_METAL,
                       hollowed=True, buttons=None):
    dx, dz = math.cos(ang), math.sin(ang)
    px, pz = -dz, dx  # perpendicular in XZ plane
    steps = 5
    rings = []
    for s in range(steps):
        t = s / float(steps - 1)
        r = r_in + (r_out - r_in) * t
        y_center = dish_y * ((1.0 - t) ** 1.15)
        w = (w_in * (1.0 - t) + w_out * t) * 0.5
        if hollowed and 0.22 < t < 0.78:
            # Sculpted waisted profile for sporty look
            w *= 0.86
        th = thick * (0.55 - 0.12 * t)
        c = Vector((dx * r, y_center, dz * r))
        # Octagonal beveled cross-section for smooth shading
        ring = [
            c + Vector((px * w * 0.75, -th, pz * w * 0.75)),
            c + Vector((px * w, -th * 0.35, pz * w)),
            c + Vector((px * w, th * 0.35, pz * w)),
            c + Vector((px * w * 0.75, th, pz * w * 0.75)),
            c + Vector((-px * w * 0.75, th, -pz * w * 0.75)),
            c + Vector((-px * w, th * 0.35, -pz * w)),
            c + Vector((-px * w, -th * 0.35, -pz * w)),
            c + Vector((-px * w * 0.75, -th, -pz * w * 0.75)),
        ]
        rings.append(ring)
    add_lofted_sweep(bm, rings, closed_ring=True, cap_start=True, cap_end=True, col=col, zone_u=zone_u)

    if hollowed:
        # Dark recessed weight-reduction pocket on front face of spoke
        r_mid = (r_in + r_out) * 0.52
        y_mid = dish_y * 0.48
        pocket_c = Vector((dx * r_mid, y_mid - thick * 0.46, dz * r_mid))
        add_cylinder_segment(bm, pocket_c, pocket_c + Vector((0, 0.003, 0)),
                             w_out * 0.24, w_out * 0.20, segs=12, col=(0.05, 0.05, 0.06, 1.0),
                             zone_u=ZONE_TRIM)

    if buttons:
        for b_off_r, b_col in buttons:
            r_b = r_in + (r_out - r_in) * b_off_r
            y_b = dish_y * ((1.0 - b_off_r) ** 1.15) - thick * 0.55
            pos = Vector((dx * r_b, y_b, dz * r_b))
            add_cylinder_segment(bm, pos, pos + Vector((0, -0.004, 0)), 0.0065, 0.0055,
                                 segs=12, col=b_col, zone_u=ZONE_STITCH)


def build_gt2_yoke_wheel():
    """6th Steering Wheel: GT2 Endurance butterfly/cut-top carbon yoke with rotary dials & shift-light bezel."""
    bm = bmesh.new()
    R = 0.165
    carbon_col = (0.075, 0.080, 0.095, 1.0)
    grip_col = (0.115, 0.120, 0.140, 1.0)
    metal_col = (0.74, 0.77, 0.82, 1.0)
    hub_col = (0.09, 0.095, 0.115, 1.0)

    # Left & right ergonomic butterfly side grips (centered at Y=0, X=+/-0.165 at Z=0 for glove alignment)
    for sx in (-1.0, 1.0):
        grip_pts = [
            Vector((sx * 0.115, 0.0,  0.092)),
            Vector((sx * 0.152, 0.0,  0.068)),
            Vector((sx * 0.165, 0.0,  0.024)),
            Vector((sx * 0.165, 0.0, -0.024)),
            Vector((sx * 0.150, 0.0, -0.070)),
            Vector((sx * 0.110, 0.0, -0.096)),
        ]
        radii = [0.0155, 0.0185, 0.0205, 0.0205, 0.0185, 0.0150]
        add_capsule_chain(bm, grip_pts, radii, segs=16, col=grip_col, zone_u=ZONE_FABRIC)
        # Thumb bolster nubs at 10/2 o'clock
        add_ellipsoid(bm, (sx * 0.142, -0.006, 0.052), (0.016, 0.014, 0.018),
                      col=grip_col, zone_u=ZONE_FABRIC)

    # Cut-top carbon arch bridge + lower butterfly strut (smoothly tucked into grips)
    add_smooth_tube(bm, [(-0.118, 0.0, 0.090), (-0.06, 0.0, 0.096), (0.0, 0.0, 0.098),
                         (0.06, 0.0, 0.096), (0.118, 0.0, 0.090)],
                    radius=0.0125, fillet_r=0.05, segs=12, col=carbon_col, zone_u=ZONE_TRIM)
    add_smooth_tube(bm, [(-0.112, 0.0, -0.094), (-0.055, 0.0, -0.088), (0.0, 0.0, -0.084),
                         (0.055, 0.0, -0.088), (0.112, 0.0, -0.094)],
                    radius=0.0115, fillet_r=0.05, segs=12, col=carbon_col, zone_u=ZONE_TRIM)

    # Central carbon yoke faceplate & tapered spokes connecting grips to hub
    add_beveled_panel(bm, (0.0, 0.006, 0.0), (0.215, 0.013, 0.110),
                      col=carbon_col, zone_u=ZONE_TRIM, bevel_amt=0.0035)
    for sx in (-1.0, 1.0):
        add_cylinder_segment(bm, (sx * 0.095, 0.005, 0.0), (sx * 0.155, 0.002, 0.0),
                             0.018, 0.014, segs=12, col=carbon_col, zone_u=ZONE_TRIM)

    # Top Shift-Light Bezel & 7 RPM LEDs
    add_beveled_panel(bm, (0.0, -0.004, 0.082), (0.105, 0.016, 0.022),
                      col=(0.05, 0.055, 0.07, 1.0), zone_u=ZONE_TRIM, bevel_amt=0.0025)
    for idx, lx in enumerate((-0.036, -0.024, -0.012, 0.0, 0.012, 0.024, 0.036)):
        lcol = (0.16, 0.92, 0.36, 1.0) if idx < 3 else ((0.96, 0.78, 0.12, 1.0) if idx < 5 else (0.96, 0.16, 0.16, 1.0))
        add_beveled_panel(bm, (lx, -0.013, 0.082), (0.008, 0.003, 0.008),
                          col=lcol, zone_u=ZONE_STITCH, bevel_amt=0.0005)

    # 3 Rotary Dials (TC, ABS, Brake Bias) + 4 Thumb Buttons
    dial_specs = [
        (-0.044, -0.024, (0.90, 0.18, 0.18, 1.0)),
        ( 0.000, -0.032, (0.96, 0.78, 0.12, 1.0)),
        ( 0.044, -0.024, (0.18, 0.56, 0.94, 1.0)),
    ]
    for dx, dz, dcol in dial_specs:
        add_cylinder_segment(bm, (dx, -0.014, dz), (dx, -0.002, dz), 0.010, 0.011,
                             segs=14, col=dcol, zone_u=ZONE_STITCH)
        add_cylinder_segment(bm, (dx, -0.0155, dz), (dx, -0.013, dz), 0.005, 0.005,
                             segs=10, col=metal_col, zone_u=ZONE_METAL)

    btn_specs = [
        (-0.082,  0.026, (0.18, 0.56, 0.94, 1.0)),
        (-0.082, -0.018, (0.96, 0.78, 0.12, 1.0)),
        ( 0.082,  0.026, (0.90, 0.18, 0.18, 1.0)),
        ( 0.082, -0.018, (0.18, 0.88, 0.36, 1.0)),
    ]
    for bx, bz, bcol in btn_specs:
        add_cylinder_segment(bm, (bx, -0.008, bz), (bx, 0.001, bz), 0.0065, 0.0065,
                             segs=10, col=bcol, zone_u=ZONE_STITCH)

    # Center Hub Boss + 6 Hex Bolts + Carbon Shift Paddles
    add_cylinder_segment(bm, (0, 0.008, 0), (0, 0.068, 0), 0.044, 0.038,
                         segs=24, col=hub_col, zone_u=ZONE_TRIM)
    add_cylinder_segment(bm, (0, -0.005, 0), (0, 0.008, 0), 0.028, 0.032,
                         segs=20, col=metal_col, zone_u=ZONE_METAL)
    for b in range(6):
        ba = (2.0 * math.pi * b) / 6.0 + math.pi / 6.0
        add_hex_bolt(bm, (math.cos(ba) * 0.022, -0.006, math.sin(ba) * 0.022),
                     (0.0, -1.0, 0.0), radius=0.0025, depth=0.0020)
    for sx in (-1.0, 1.0):
        add_beveled_panel(bm, (sx * 0.086, 0.034, 0.008), (0.030, 0.005, 0.084),
                          rot_euler=(0.0, sx * 0.14, 0.0), col=carbon_col, zone_u=ZONE_METAL, bevel_amt=0.002)

    return bm


def build_steering_wheel(style):
    if style == "gt2_yoke":
        return build_gt2_yoke_wheel()
    bm = bmesh.new()
    R = 0.165
    ring_segs = 48
    tube_segs = 18

    if style == "jdm_sport":
        rim_col = (0.085, 0.09, 0.105, 1.0)
        grip_col = (0.12, 0.125, 0.145, 1.0)
        stripe_col = (0.88, 0.14, 0.15, 1.0)
        spoke_col = (0.68, 0.72, 0.78, 1.0)
        hub_col = (0.11, 0.12, 0.14, 1.0)
        emblem_col = (0.88, 0.18, 0.20, 1.0)
        dish_y = 0.018
        tube_r = 0.0182
        flat_bottom = False
        rim_zone = ZONE_FABRIC
    elif style == "euro_gt":
        rim_col = (0.10, 0.09, 0.085, 1.0)
        grip_col = (0.14, 0.125, 0.115, 1.0)
        stripe_col = (0.15, 0.14, 0.135, 1.0)
        spoke_col = (0.78, 0.80, 0.84, 1.0)
        hub_col = (0.12, 0.11, 0.11, 1.0)
        emblem_col = (0.20, 0.48, 0.88, 1.0)
        dish_y = 0.014
        tube_r = 0.0188
        flat_bottom = False
        rim_zone = ZONE_FABRIC
    elif style == "muscle_classic":
        rim_col = (0.36, 0.16, 0.065, 1.0)  # walnut wood
        grip_col = (0.40, 0.18, 0.075, 1.0)
        stripe_col = (0.32, 0.14, 0.055, 1.0)
        spoke_col = (0.86, 0.88, 0.92, 1.0)  # chrome
        hub_col = (0.80, 0.82, 0.86, 1.0)
        emblem_col = (0.85, 0.20, 0.15, 1.0)
        dish_y = 0.045
        tube_r = 0.0162
        flat_bottom = False
        rim_zone = ZONE_TRIM
    elif style == "rally_wrc":
        rim_col = (0.10, 0.105, 0.12, 1.0)  # matte alcantara
        grip_col = (0.13, 0.135, 0.15, 1.0)
        stripe_col = (0.96, 0.78, 0.08, 1.0)  # yellow 12 o'clock
        spoke_col = (0.15, 0.16, 0.19, 1.0)  # anodized black
        hub_col = (0.09, 0.095, 0.11, 1.0)
        emblem_col = (0.96, 0.78, 0.08, 1.0)
        dish_y = 0.055
        tube_r = 0.0192
        flat_bottom = False
        rim_zone = ZONE_FABRIC
    else:  # race_lm
        rim_col = (0.09, 0.095, 0.11, 1.0)
        grip_col = (0.14, 0.145, 0.17, 1.0)
        stripe_col = (0.15, 0.56, 0.96, 1.0)
        spoke_col = (0.13, 0.14, 0.17, 1.0)
        hub_col = (0.10, 0.11, 0.13, 1.0)
        emblem_col = (0.15, 0.56, 0.96, 1.0)
        dish_y = 0.010
        tube_r = 0.0188
        flat_bottom = True
        rim_zone = ZONE_TRIM

    # Contoured Rim (strictly centered at Y=0) with 10 & 2 thumb bolsters + oval ergonomic cross-section
    rings = []
    ring_colors = []
    ring_zones = []
    for i in range(ring_segs):
        u = (2.0 * math.pi * i) / ring_segs
        cu, su = math.cos(u), math.sin(u)
        rx = R * cu
        rz = R * su
        if flat_bottom and rz < -R * 0.73:
            rz = -R * 0.73 - (rz + R * 0.73) * 0.14

        ang_top = abs(math.atan2(cu, su))
        bolster = 1.0
        # Ergonomic thumb rests around 10 & 2 o'clock and 9 & 3 o'clock palm swells
        if 0.42 < ang_top < 1.12:
            bolster = 1.15 + 0.06 * math.sin((ang_top - 0.42) / 0.70 * math.pi)
        elif style == "race_lm" and abs(cu) > 0.75:
            bolster = 1.14

        if ang_top < 0.11 and style in ("jdm_sport", "rally_wrc", "race_lm"):
            col, z_id = stripe_col, ZONE_STITCH
        elif abs(cu) > 0.74:
            col, z_id = grip_col, rim_zone
        else:
            col, z_id = rim_col, rim_zone

        radial = Vector((cu, 0.0, su)).normalized()
        fwd = Vector((0.0, 1.0, 0.0))
        ring = []
        for j in range(tube_segs):
            v = (2.0 * math.pi * j) / tube_segs
            cv, sv = math.cos(v), math.sin(v)
            tr = tube_r * bolster
            # Subtle inner finger ridge on driver-back (+Y) side
            inner_bump = 1.0 + (0.08 * math.sin(u * 12.0) if style == "muscle_classic" and cv < -0.3 else 0.0)
            pt = Vector((rx, 0.0, rz)) + radial * (tr * cv * inner_bump) + fwd * (tr * sv * 0.90)
            ring.append(bm.verts.new(pt))
        rings.append(ring)
        ring_colors.append(col)
        ring_zones.append(z_id)

    for i in range(ring_segs):
        ni = (i + 1) % ring_segs
        r0, r1 = rings[i], rings[ni]
        f_list = [bm.faces.new((r0[j], r1[j], r1[(j + 1) % tube_segs], r0[(j + 1) % tube_segs]))
                  for j in range(tube_segs)]
        set_faces_style(bm, f_list, ring_colors[i], ring_zones[i])

    # Sculpted Hollowed Spokes (9, 3, 6 o'clock)
    spoke_specs = [
        (math.pi, 0.036, R - tube_r * 0.50, 0.036, 0.028,
         [(0.42, (0.90, 0.16, 0.16, 1.0))] if style == "rally_wrc" else None),
        (0.0, 0.036, R - tube_r * 0.50, 0.036, 0.028,
         [(0.42, (0.16, 0.52, 0.94, 1.0))] if style == "rally_wrc" else None),
        (-math.pi * 0.5, 0.036, (R * 0.73 if flat_bottom else R) - tube_r * 0.50, 0.042, 0.030, None),
    ]
    for ang, r_in, r_out, w_in, w_out, btns in spoke_specs:
        add_sculpted_spoke(bm, ang, r_in, r_out, dish_y, w_in, w_out, 0.011,
                           spoke_col, zone_u=ZONE_METAL, hollowed=(style != "euro_gt"), buttons=btns)

    # Center Hub / Horn Pad / Column Boss + 6 Hex Bolts
    add_cylinder_segment(bm, (0, dish_y - 0.005, 0), (0, dish_y + 0.056, 0), 0.045, 0.038,
                         segs=24, col=hub_col, zone_u=ZONE_TRIM)
    add_cylinder_segment(bm, (0, dish_y - 0.010, 0), (0, dish_y - 0.004, 0), 0.035, 0.038,
                         segs=24, col=spoke_col, zone_u=ZONE_METAL)
    add_cylinder_segment(bm, (0, dish_y - 0.013, 0), (0, dish_y - 0.009, 0), 0.017, 0.017,
                         segs=18, col=emblem_col, zone_u=ZONE_STITCH)
    for b in range(6):
        ba = (2.0 * math.pi * b) / 6.0 + math.pi / 6.0
        add_hex_bolt(bm, (math.cos(ba) * 0.026, dish_y - 0.0105, math.sin(ba) * 0.026),
                     (0.0, -1.0, 0.0), radius=0.0028, depth=0.0022)

    # Sculpted Shift Paddles on modern wheels
    if style in ("jdm_sport", "euro_gt", "race_lm"):
        pad_col = (0.78, 0.80, 0.84, 1.0) if style != "race_lm" else (0.14, 0.15, 0.18, 1.0)
        for sx in (-1.0, 1.0):
            add_beveled_panel(bm, (sx * 0.078, dish_y + 0.026, 0.012), (0.028, 0.005, 0.078),
                              rot_euler=(0.0, sx * 0.14, 0.0), col=pad_col, zone_u=ZONE_METAL, bevel_amt=0.002)

    if style == "race_lm":
        # Top shift-LED bar + rotary brake-bias/TC dials
        add_beveled_panel(bm, (0.0, dish_y - 0.008, 0.050), (0.078, 0.013, 0.017),
                          col=(0.07, 0.08, 0.10, 1.0), zone_u=ZONE_TRIM, bevel_amt=0.002)
        for idx, lx in enumerate((-0.025, -0.0125, 0.0, 0.0125, 0.025)):
            lcol = (0.18, 0.92, 0.36, 1.0) if idx < 3 else ((0.96, 0.78, 0.12, 1.0) if idx == 3 else (0.96, 0.16, 0.16, 1.0))
            add_beveled_panel(bm, (lx, dish_y - 0.0155, 0.050), (0.007, 0.003, 0.006),
                              col=lcol, zone_u=ZONE_STITCH, bevel_amt=0.0005)
        for dx, dcol in ((-0.024, (0.90, 0.18, 0.18, 1.0)), (0.024, (0.18, 0.56, 0.94, 1.0))):
            add_cylinder_segment(bm, (dx, dish_y - 0.015, -0.019), (dx, dish_y - 0.008, -0.019),
                                 0.0075, 0.0075, segs=12, col=dcol, zone_u=ZONE_STITCH)

    return bm


# ==============================================================================
# 2. SCULPTED ORGANIC SEATS & SHIFTERS
# ==============================================================================
def build_seat(style="bucket"):
    bm = bmesh.new()
    is_bucket = (style == "bucket")
    is_classic = (style == "classic_touring")

    if is_bucket:
        fabric_dark = (0.095, 0.105, 0.125, 1.0)
        fabric_center = (0.145, 0.165, 0.205, 1.0)
        stitch_col = (0.86, 0.16, 0.18, 1.0)
    elif is_classic:
        fabric_dark = (0.18, 0.095, 0.070, 1.0)     # vintage oxblood/saddle leatherette
        fabric_center = (0.25, 0.135, 0.095, 1.0)
        stitch_col = (0.88, 0.78, 0.56, 1.0)
    else:
        fabric_dark = (0.14, 0.11, 0.09, 1.0)
        fabric_center = (0.20, 0.15, 0.12, 1.0)
        stitch_col = (0.82, 0.72, 0.52, 1.0)
    shell_back = (0.065, 0.070, 0.085, 1.0)
    metal_col = (0.76, 0.79, 0.84, 1.0)

    # 1. Sculpted Seat Base Cushion (curved loft from rear Y=-0.20 to front knee roll Y=+0.26)
    base_rings = []
    for s in range(7):
        t = s / 6.0
        y = -0.19 + 0.45 * t
        # Subtle dip in middle, raised front thigh support
        z_bot = 0.015 + 0.025 * (t ** 1.6)
        z_top = 0.105 + 0.032 * (t ** 1.5) - 0.012 * math.sin(t * math.pi)
        w = 0.175 + 0.015 * math.sin(t * math.pi)
        ring = [
            (0.0, y, z_bot),
            (w * 0.65, y, z_bot + 0.008),
            (w, y, (z_bot + z_top) * 0.5),
            (w * 0.85, y, z_top),
            (0.0, y, z_top - 0.012),
            (-w * 0.85, y, z_top),
            (-w, y, (z_bot + z_top) * 0.5),
            (-w * 0.65, y, z_bot + 0.008),
        ]
        base_rings.append(ring)
    add_lofted_sweep(bm, base_rings, closed_ring=True, cap_start=True, cap_end=True,
                     col=fabric_center, zone_u=ZONE_FABRIC)

    # 2. Curved Thigh Bolsters (Left & Right)
    bolster_h = 0.155 if is_bucket else 0.130
    for sx in (-1.0, 1.0):
        b_rings = []
        for s in range(6):
            t = s / 5.0
            y = -0.18 + 0.43 * t
            x_in = sx * (0.155 + 0.010 * t)
            x_out = sx * (0.235 + 0.008 * math.sin(t * math.pi))
            z_b = 0.025 + 0.020 * t
            z_t = bolster_h * (0.85 + 0.18 * math.sin(t * math.pi))
            xm = (x_in + x_out) * 0.5
            zm = (z_b + z_t) * 0.5
            ring = [
                (xm, y, z_b),
                (x_out, y, zm - 0.015),
                (x_out, y, zm + 0.020),
                (xm, y, z_t),
                (x_in, y, zm + 0.015),
                (x_in, y, zm - 0.020),
            ]
            if sx < 0:
                ring = list(reversed(ring))
            b_rings.append(ring)
        add_lofted_sweep(bm, b_rings, closed_ring=True, cap_start=True, cap_end=True,
                         col=fabric_dark, zone_u=ZONE_FABRIC)

    # 3. Contoured Reclined Backrest + Lumbar + Shoulder Wings
    recline = math.radians(-16.0)
    rot_m = Euler((recline, 0.0, 0.0), 'XYZ').to_matrix()
    back_origin = Vector((0.0, -0.18, 0.10))

    back_rings = []
    for s in range(11):
        t = s / 10.0
        h = 0.66 * t
        # Width flares at shoulders (t ~ 0.68), tapers smoothly into neck at top (t -> 1.0)
        shoulder_flare = 0.052 * math.sin(max(0.0, (t - 0.30) / 0.70) * math.pi)
        neck_taper = 1.0 - 0.48 * max(0.0, (t - 0.78) / 0.22) ** 1.5
        w = (0.185 + shoulder_flare) * neck_taper
        if not is_bucket:
            w *= 0.94
        # Curved wrap-around depth (concave front face)
        wing_fwd = (0.078 if is_bucket else 0.054) * (0.60 + 0.55 * math.sin(t * math.pi)) * neck_taper
        lumbar = 0.024 * math.sin(t * math.pi)
        thick = (0.088 - 0.022 * t) * (0.75 + 0.25 * neck_taper)
        local_ring = [
            Vector((0.0, lumbar + 0.01, h)),
            Vector((w * 0.55, lumbar + wing_fwd * 0.35, h)),
            Vector((w, wing_fwd, h)),
            Vector((w * 0.88, -thick * 0.7, h)),
            Vector((0.0, -thick, h)),
            Vector((-w * 0.88, -thick * 0.7, h)),
            Vector((-w, wing_fwd, h)),
            Vector((-w * 0.55, lumbar + wing_fwd * 0.35, h)),
        ]
        world_ring = [back_origin + rot_m @ p for p in local_ring]
        back_rings.append(world_ring)
    add_lofted_sweep(bm, back_rings, closed_ring=True, cap_start=True, cap_end=True,
                     col=fabric_center, zone_u=ZONE_FABRIC)

    # Rear FRP / Carbon Shell Backing on bucket seat
    if is_bucket:
        shell_rings = []
        for s in range(8):
            t = s / 7.0
            h = 0.04 + 0.58 * t
            w = 0.175 + 0.042 * math.sin(max(0.0, (t - 0.35) / 0.65) * math.pi)
            local_ring = [
                Vector((0.0, -0.082, h)),
                Vector((w * 0.85, -0.062, h)),
                Vector((w * 0.92, -0.045, h)),
                Vector((0.0, -0.098, h)),
                Vector((-w * 0.92, -0.045, h)),
                Vector((-w * 0.85, -0.062, h)),
            ]
            shell_rings.append([back_origin + rot_m @ p for p in local_ring])
        add_lofted_sweep(bm, shell_rings, closed_ring=True, cap_start=True, cap_end=True,
                         col=shell_back, zone_u=ZONE_TRIM)

    # 4. Integrated / Sculpted Headrest
    hr_base = back_origin + rot_m @ Vector((0.0, -0.015, 0.63))
    add_ellipsoid(bm, hr_base + Vector((0.0, 0.01, 0.105)),
                  (0.115 if is_bucket else 0.125, 0.068, 0.110),
                  rot_euler=(recline * 0.65, 0.0, 0.0), u_segs=18, v_segs=12,
                  col=fabric_dark, zone_u=ZONE_FABRIC)
    # Stitching accent band on headrest
    add_ellipsoid(bm, hr_base + Vector((0.0, 0.062, 0.115)),
                  (0.065, 0.012, 0.016),
                  rot_euler=(recline * 0.65, 0.0, 0.0), u_segs=12, v_segs=8,
                  col=stitch_col, zone_u=ZONE_STITCH)

    if is_bucket:
        for sx in (-0.068, 0.068):
            bz_pos = back_origin + rot_m @ Vector((sx, -0.02, 0.56))
            add_beveled_panel(bm, bz_pos, (0.056, 0.045, 0.032), rot_euler=(recline, 0.0, 0.0),
                              col=metal_col, zone_u=ZONE_METAL, bevel_amt=0.004)
    elif is_classic:
        # Classic ribbed touring pleats on backrest & seat cushion + chrome recliner hinges
        for rz in (0.12, 0.20, 0.28, 0.36, 0.44, 0.52):
            y_proud = 0.016 + 0.024 * math.sin((rz / 0.66) * math.pi)
            rib_pos = back_origin + rot_m @ Vector((0.0, y_proud, rz))
            add_beveled_panel(bm, rib_pos, (0.20, 0.018, 0.042), rot_euler=(recline, 0.0, 0.0),
                              col=fabric_dark, zone_u=ZONE_FABRIC, bevel_amt=0.006)
        for ry in (-0.11, -0.03, 0.05, 0.13, 0.20):
            add_beveled_panel(bm, (0.0, ry, 0.095), (0.21, 0.052, 0.018),
                              col=fabric_dark, zone_u=ZONE_FABRIC, bevel_amt=0.006)
        for sx in (-0.215, 0.215):
            add_cylinder_segment(bm, (sx * 0.92, -0.17, 0.11), (sx * 1.06, -0.17, 0.11),
                                 0.026, 0.022, segs=14, col=metal_col, zone_u=ZONE_METAL)
        for sx in (-0.050, 0.050):
            p0 = back_origin + rot_m @ Vector((sx, -0.02, 0.60))
            p1 = hr_base + Vector((sx, 0.0, 0.03))
            add_cylinder_segment(bm, p0, p1, 0.007, 0.007, segs=10, col=metal_col, zone_u=ZONE_METAL)
    else:
        # Twin chrome headrest posts for GT leather seat
        for sx in (-0.052, 0.052):
            p0 = back_origin + rot_m @ Vector((sx, -0.02, 0.60))
            p1 = hr_base + Vector((sx, 0.0, 0.03))
            add_cylinder_segment(bm, p0, p1, 0.007, 0.007, segs=10, col=metal_col, zone_u=ZONE_METAL)

    return bm


def build_sport_shifter():
    bm = bmesh.new()
    boot_col = (0.095, 0.10, 0.12, 1.0)
    ring_col = (0.74, 0.77, 0.82, 1.0)
    knob_col = (0.12, 0.13, 0.16, 1.0)
    cap_col = (0.86, 0.16, 0.16, 1.0)

    # Brushed bezel ring
    add_cylinder_segment(bm, (0, 0, 0.0), (0, 0, 0.012), 0.066, 0.061, segs=24, col=ring_col, zone_u=ZONE_METAL)
    # Pleated organic leather boot (undulating radial folds)
    boot_rings = []
    segs = 20
    for s in range(7):
        t = s / 6.0
        z = 0.010 + 0.098 * t
        r_base = 0.056 * (1.0 - t) + 0.015 * t
        ring = []
        for i in range(segs):
            a = (2.0 * math.pi * i) / segs
            pleat = 1.0 + 0.12 * math.sin(a * 4.0 + t * 2.2) * math.sin(t * math.pi)
            ring.append((math.cos(a) * r_base * pleat, math.sin(a) * r_base * pleat, z))
        boot_rings.append(ring)
    add_lofted_sweep(bm, boot_rings, closed_ring=True, cap_start=False, cap_end=True,
                     col=boot_col, zone_u=ZONE_FABRIC)
    # Brushed stalk & teardrop shift knob
    add_cylinder_segment(bm, (0, 0, 0.104), (0, 0, 0.176), 0.0085, 0.0085, segs=14, col=ring_col, zone_u=ZONE_METAL)
    add_ellipsoid(bm, (0, 0, 0.196), (0.025, 0.025, 0.029), u_segs=18, v_segs=14, col=knob_col, zone_u=ZONE_TRIM)
    add_cylinder_segment(bm, (0, 0, 0.220), (0, 0, 0.226), 0.013, 0.011, segs=16, col=cap_col, zone_u=ZONE_STITCH)
    return bm


def build_gated_shifter():
    bm = bmesh.new()
    plate_col = (0.80, 0.83, 0.87, 1.0)
    recess_col = (0.04, 0.045, 0.055, 1.0)
    chrome_col = (0.88, 0.90, 0.94, 1.0)

    # Machined oval/rounded-rect H-gate bezel & dark slot bed
    add_cylinder_segment(bm, (0, 0, 0.0), (0, 0, 0.014), 0.070, 0.066, segs=28, col=plate_col, zone_u=ZONE_METAL)
    add_cylinder_segment(bm, (0, 0, 0.012), (0, 0, 0.0155), 0.054, 0.054, segs=24, col=recess_col, zone_u=ZONE_TRIM)
    # Raised H-gate dividers
    for gx in (-0.022, 0.0, 0.022):
        add_beveled_panel(bm, (gx, 0.0, 0.017), (0.007, 0.078, 0.006), col=plate_col, zone_u=ZONE_METAL, bevel_amt=0.001)
    add_beveled_panel(bm, (0.0, 0.0, 0.017), (0.066, 0.008, 0.006), col=plate_col, zone_u=ZONE_METAL, bevel_amt=0.001)
    for b in range(6):
        ba = (2.0 * math.pi * b) / 6.0
        add_hex_bolt(bm, (math.cos(ba) * 0.060, math.sin(ba) * 0.060, 0.014), (0, 0, 1), radius=0.0028, depth=0.002)

    # Tall chrome stalk + spherical polished knob
    add_cylinder_segment(bm, (0, 0, 0.015), (0, -0.010, 0.185), 0.0075, 0.0075, segs=14, col=chrome_col, zone_u=ZONE_METAL)
    add_ellipsoid(bm, (0, -0.011, 0.205), (0.024, 0.024, 0.024), u_segs=20, v_segs=14, col=chrome_col, zone_u=ZONE_METAL)
    return bm


def build_rally_seq_shifter():
    bm = bmesh.new()
    tower_col = (0.14, 0.15, 0.18, 1.0)
    alloy_col = (0.76, 0.79, 0.84, 1.0)
    grip_col = (0.08, 0.09, 0.11, 1.0)
    anodized_red = (0.88, 0.16, 0.16, 1.0)
    anodized_blue = (0.18, 0.52, 0.92, 1.0)

    add_beveled_panel(bm, (0.0, 0.0, 0.012), (0.13, 0.18, 0.024), col=tower_col, zone_u=ZONE_TRIM, bevel_amt=0.003)
    for sx in (-0.052, 0.052):
        for sy in (-0.075, 0.075):
            add_hex_bolt(bm, (sx, sy, 0.024), (0, 0, 1), radius=0.003, depth=0.0025)

    # Sequential shifter (left side X=-0.032)
    add_beveled_panel(bm, (-0.032, 0.0, 0.065), (0.048, 0.09, 0.085), col=tower_col, zone_u=ZONE_TRIM, bevel_amt=0.005)
    add_cylinder_segment(bm, (-0.032, 0.0, 0.105), (-0.032, -0.020, 0.255), 0.008, 0.008, segs=12, col=alloy_col, zone_u=ZONE_METAL)
    add_cylinder_segment(bm, (-0.032, -0.020, 0.250), (-0.032, -0.026, 0.328), 0.016, 0.017, segs=16, col=anodized_red, zone_u=ZONE_STITCH)

    # Hydraulic handbrake lever (right side X=+0.034)
    add_beveled_panel(bm, (0.034, 0.01, 0.055), (0.040, 0.09, 0.065), col=tower_col, zone_u=ZONE_TRIM, bevel_amt=0.005)
    add_cylinder_segment(bm, (0.034, 0.01, 0.085), (0.034, -0.035, 0.265), 0.0075, 0.0075, segs=12, col=alloy_col, zone_u=ZONE_METAL)
    add_cylinder_segment(bm, (0.034, -0.035, 0.260), (0.034, -0.046, 0.335), 0.015, 0.015, segs=16, col=grip_col, zone_u=ZONE_FABRIC)
    add_cylinder_segment(bm, (0.034, -0.046, 0.332), (0.034, -0.048, 0.343), 0.014, 0.012, segs=16, col=anodized_blue, zone_u=ZONE_STITCH)
    return bm


# ==============================================================================
# 3. 8 UNIQUE SCULPTED COCKPIT INTERIOR MODULES
#    OpenXR unit box: X in [-0.75, +0.75], floor Y=0.24, roof Y=1.24,
#                     cowl Z=-0.50, rear Z=+0.95, driver at -X (LHD).
#    In Blender (export_yup=True):
#      X in [-0.75, +0.75], Z in [0.24, 1.24], Y in [-0.95 (rear), +0.50 (cowl)]
#      Gauge opening at Blender (-0.33, +0.42, +0.89)
#      Forward windshield (Z > 0.88, Y > 0.45) kept 100% open & unobstructed!
# ==============================================================================
COCKPIT_PRESETS = {
    "jdm_90s": {
        "dash": (0.10, 0.11, 0.13, 1.0),
        "trim": (0.18, 0.20, 0.24, 1.0),
        "fabric": (0.13, 0.14, 0.17, 1.0),
        "stitch": (0.86, 0.16, 0.18, 1.0),
        "metal": (0.72, 0.75, 0.80, 1.0),
        "dash_z": 0.90, "cowl_y": 0.50, "visor_w": 0.18, "wrap_driver": 0.045,
        "has_roof": True, "has_cage": False, "roadster": False, "mid_bulkhead": False,
        "trim_inlay": "carbon",
    },
    "jdm_compact": {
        "dash": (0.13, 0.14, 0.16, 1.0),
        "trim": (0.20, 0.22, 0.25, 1.0),
        "fabric": (0.17, 0.19, 0.22, 1.0),
        "stitch": (0.88, 0.22, 0.18, 1.0),
        "metal": (0.68, 0.71, 0.76, 1.0),
        "dash_z": 0.88, "cowl_y": 0.49, "visor_w": 0.16, "wrap_driver": 0.015,
        "has_roof": True, "has_cage": False, "roadster": False, "mid_bulkhead": False,
        "trim_inlay": "slate",
    },
    "euro_gt": {
        "dash": (0.11, 0.095, 0.088, 1.0),
        "trim": (0.34, 0.18, 0.08, 1.0),  # burled walnut inlay
        "fabric": (0.24, 0.17, 0.12, 1.0),  # saddle tan leather
        "stitch": (0.82, 0.74, 0.56, 1.0),
        "metal": (0.80, 0.83, 0.87, 1.0),
        "dash_z": 0.90, "cowl_y": 0.50, "visor_w": 0.17, "wrap_driver": 0.025,
        "has_roof": True, "has_cage": False, "roadster": False, "mid_bulkhead": False,
        "trim_inlay": "wood",
    },
    "muscle_classic": {
        "dash": (0.09, 0.09, 0.10, 1.0),
        "trim": (0.16, 0.17, 0.19, 1.0),
        "fabric": (0.12, 0.12, 0.14, 1.0),
        "stitch": (0.88, 0.30, 0.12, 1.0),
        "metal": (0.88, 0.90, 0.94, 1.0),  # bright chrome
        "dash_z": 0.91, "cowl_y": 0.50, "visor_w": 0.18, "wrap_driver": 0.008,
        "has_roof": True, "has_cage": False, "roadster": False, "mid_bulkhead": False,
        "trim_inlay": "chrome",
    },
    "rally_wrc": {
        "dash": (0.075, 0.08, 0.09, 1.0),  # flocked matte black
        "trim": (0.15, 0.16, 0.19, 1.0),
        "fabric": (0.11, 0.12, 0.14, 1.0),
        "stitch": (0.95, 0.78, 0.08, 1.0),  # WRC yellow
        "metal": (0.84, 0.86, 0.90, 1.0),   # white/silver cage
        "dash_z": 0.89, "cowl_y": 0.49, "visor_w": 0.16, "wrap_driver": 0.020,
        "has_roof": True, "has_cage": True, "roadster": False, "mid_bulkhead": False,
        "trim_inlay": "rally",
    },
    "race_lm": {
        "dash": (0.07, 0.075, 0.09, 1.0),  # dry carbon
        "trim": (0.12, 0.13, 0.16, 1.0),
        "fabric": (0.085, 0.09, 0.105, 1.0),
        "stitch": (0.18, 0.60, 0.96, 1.0),
        "metal": (0.82, 0.20, 0.20, 1.0),   # red FIA cage
        "dash_z": 0.87, "cowl_y": 0.48, "visor_w": 0.15, "wrap_driver": 0.030,
        "has_roof": True, "has_cage": True, "roadster": False, "mid_bulkhead": False,
        "trim_inlay": "race",
    },
    "italian_mid": {
        "dash": (0.11, 0.10, 0.10, 1.0),
        "trim": (0.18, 0.17, 0.18, 1.0),
        "fabric": (0.26, 0.12, 0.10, 1.0),  # Rosso/cuoio leather
        "stitch": (0.92, 0.78, 0.22, 1.0),
        "metal": (0.82, 0.84, 0.88, 1.0),
        "dash_z": 0.87, "cowl_y": 0.50, "visor_w": 0.16, "wrap_driver": 0.032,
        "has_roof": True, "has_cage": False, "roadster": False, "mid_bulkhead": True,
        "trim_inlay": "exotic",
    },
    "open_roadster": {
        "dash": (0.10, 0.10, 0.11, 1.0),
        "trim": (0.19, 0.20, 0.22, 1.0),
        "fabric": (0.22, 0.15, 0.11, 1.0),
        "stitch": (0.88, 0.20, 0.18, 1.0),
        "metal": (0.84, 0.86, 0.90, 1.0),
        "dash_z": 0.88, "cowl_y": 0.49, "visor_w": 0.16, "wrap_driver": 0.018,
        "has_roof": False, "has_cage": False, "roadster": True, "mid_bulkhead": True,
        "trim_inlay": "chrome",
    },
}


def add_air_vent(bm, center, radius=0.026, col_ring=(0.75, 0.78, 0.82, 1.0),
                 col_vane=(0.06, 0.06, 0.07, 1.0), rot_euler=(0, 0, 0)):
    m = Matrix.Translation(Vector(center)) @ Euler(rot_euler, 'XYZ').to_matrix().to_4x4()
    # Outer bezel ring facing -Y (driver)
    p0 = m @ Vector((0, -0.008, 0))
    p1 = m @ Vector((0, 0.006, 0))
    add_cylinder_segment(bm, p0, p1, radius, radius * 1.05, segs=16, col=col_ring, zone_u=ZONE_METAL)
    add_cylinder_segment(bm, m @ Vector((0, -0.009, 0)), m @ Vector((0, 0.002, 0)),
                         radius * 0.78, radius * 0.78, segs=14, col=col_vane, zone_u=ZONE_TRIM)
    # 3 horizontal slats
    for sz in (-radius * 0.38, 0.0, radius * 0.38):
        add_beveled_panel(bm, m @ Vector((0, -0.006, sz)), (radius * 1.45, 0.006, 0.003),
                          rot_euler=rot_euler, col=col_ring, zone_u=ZONE_METAL, bevel_amt=0.0006)


def add_sculpted_dashboard(bm, cfg):
    dash_col = cfg["dash"]
    trim_col = cfg["trim"]
    stitch_col = cfg["stitch"]
    metal_col = cfg["metal"]
    dz = cfg["dash_z"]
    cy = cfg["cowl_y"]
    wrap = cfg["wrap_driver"]

    # 1. Full-width curved dashboard loft across X in [-0.71, +0.71]
    xs = [-0.71, -0.60, -0.49, -0.33, -0.17, -0.04, 0.14, 0.36, 0.56, 0.71]
    dash_rings = []
    for x in xs:
        # Subtle cockpit wrap-around toward driver at -X and curved door-edge tuck
        edge_tuck = -0.04 * (abs(x) / 0.71) ** 2.2
        driver_wrap = -wrap * max(0.0, 1.0 - abs(x + 0.05) / 0.55)
        y_back = 0.31 + driver_wrap + edge_tuck * 0.5
        y_front = cy + edge_tuck * 0.4
        # Visor hood arch over driver side X in [-0.48, -0.18], leaving recessed opening at (-0.33, 0.42, 0.89)
        hood_rise = 0.0
        if -0.50 <= x <= -0.16:
            u = (x + 0.50) / 0.34
            hood_rise = 0.075 * math.sin(u * math.pi)
        elif cfg["trim_inlay"] == "chrome" and 0.18 <= x <= 0.52:
            # Classic muscle twin-cowl passenger brow
            u = (x - 0.18) / 0.34
            hood_rise = 0.040 * math.sin(u * math.pi)

        z_top = dz + 0.03 + hood_rise
        z_mid = dz - 0.04
        z_low = dz - 0.16

        # If in gauge opening X in [-0.44, -0.22], recess y_back forward to Y=0.45 so clusterScreen at Y=0.42 sits cleanly inside!
        y_face = 0.445 if (-0.45 <= x <= -0.21) else y_back

        ring = [
            (x, y_front, z_low + 0.02),
            (x, y_front, z_top - 0.02),
            (x, (y_front + y_face) * 0.5, z_top + 0.015),
            (x, y_face - 0.02, z_top - 0.005),
            (x, y_face, z_mid),
            (x, y_face + 0.03, z_low),
        ]
        dash_rings.append(ring)

    add_lofted_sweep(bm, dash_rings, closed_ring=True, cap_start=True, cap_end=True,
                     col=dash_col, zone_u=ZONE_DASH)

    # 2. Driver Gauge Visor Hood Arch (explicit sculpted brow around X=-0.33, Y=0.33..0.46, Z=0.88..0.99)
    hood_rings = []
    for s in range(21):
        u = s / 20.0
        ang = math.pi * (1.0 - u)
        hx = -0.33 + 0.165 * math.cos(ang)
        hz = 0.855 + 0.135 * math.sin(ang)
        nx, nz = math.cos(ang), math.sin(ang)
        ring = [
            (hx + nx * 0.020, 0.325, hz + nz * 0.020),
            (hx + nx * 0.020, 0.455, hz + nz * 0.020),
            (hx - nx * 0.005, 0.455, hz - nz * 0.005),
            (hx - nx * 0.005, 0.335, hz - nz * 0.005),
        ]
        hood_rings.append(ring)
    add_lofted_sweep(bm, hood_rings, closed_ring=True, cap_start=True, cap_end=True,
                     col=dash_col, zone_u=ZONE_DASH)

    # Dark recessed backing behind clusterScreen (Y=0.456) + beveled bezel & recessed divider shroud
    add_beveled_panel(bm, (-0.33, 0.458, 0.89), (0.27, 0.015, 0.125),
                      col=(0.03, 0.032, 0.04, 1.0), zone_u=ZONE_TRIM, bevel_amt=0.002)
    # Beveled cluster bezel frame (tucked inside curved hood arch, framing X=-0.33+/-0.125, Z=0.89+/-0.058)
    for sz in (-0.058, 0.058):
        add_beveled_panel(bm, (-0.33, 0.418, 0.89 + sz), (0.25, 0.038, 0.010),
                          col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.0025)
    for sx in (-0.126, 0.126):
        add_beveled_panel(bm, (-0.33 + sx, 0.420, 0.89), (0.012, 0.040, 0.122),
                          col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.0025)
    # Subtle recessed divider shroud fins inside cluster recess (behind Y=0.425 so zero z-fighting with live quad)
    for sx in (-0.055, 0.055):
        add_beveled_panel(bm, (-0.33 + sx, 0.440, 0.89), (0.006, 0.022, 0.120),
                          col=dash_col, zone_u=ZONE_TRIM, bevel_amt=0.0015)

    # Dashboard Defrost Vents along top cowl (Y=0.425 < 0.45 so forward windshield remains 100% open)
    for vx in (-0.33, 0.33):
        add_beveled_panel(bm, (vx, 0.425, dz + 0.034), (0.24, 0.028, 0.007),
                          col=(0.035, 0.038, 0.045, 1.0), zone_u=ZONE_TRIM, bevel_amt=0.0015)
        for slat in (-0.08, -0.04, 0.0, 0.04, 0.08):
            add_beveled_panel(bm, (vx + slat, 0.425, dz + 0.036), (0.016, 0.022, 0.004),
                              col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.0005)

    # Archetype-specific Dashboard Details
    if cfg["trim_inlay"] == "wood":
        # Euro GT analog dash clock bezel at center-top dash
        add_cylinder_segment(bm, (0.0, 0.270, dz + 0.008), (0.0, 0.288, dz + 0.008),
                             0.025, 0.027, segs=20, col=metal_col, zone_u=ZONE_METAL)
        add_cylinder_segment(bm, (0.0, 0.268, dz + 0.008), (0.0, 0.272, dz + 0.008),
                             0.020, 0.020, segs=18, col=(0.04, 0.042, 0.05, 1.0), zone_u=ZONE_TRIM)
        add_beveled_panel(bm, (0.0, 0.267, dz + 0.013), (0.003, 0.002, 0.012),
                          col=stitch_col, zone_u=ZONE_STITCH, bevel_amt=0.0004)
    elif cfg["trim_inlay"] == "chrome":
        # Muscle Classic twin-cowl chrome bezels (driver + passenger brow arches)
        for cx in (-0.33, 0.35):
            arch_pts = []
            for s in range(9):
                ang = math.pi * (1.0 - s / 8.0)
                arch_pts.append((cx + 0.155 * math.cos(ang), 0.320, 0.875 + 0.115 * math.sin(ang)))
            add_smooth_tube(bm, arch_pts, radius=0.0065, fillet_r=0.02, segs=8, col=metal_col, zone_u=ZONE_METAL)
    elif cfg["trim_inlay"] == "race":
        # Race LM compact carbon/metal telemetry data-logger box on passenger dash
        add_beveled_panel(bm, (0.22, 0.285, dz - 0.035), (0.12, 0.048, 0.068),
                          rot_euler=(0.15, 0.0, -0.08), col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.004)
        for lx in (0.185, 0.205, 0.225):
            add_beveled_panel(bm, (lx, 0.258, dz - 0.020), (0.008, 0.004, 0.008),
                              col=stitch_col, zone_u=ZONE_STITCH, bevel_amt=0.0008)

    # 3. Sculpted Trim Inlay Strip across passenger/center dash (proud of dash face so clearly visible)
    add_beveled_panel(bm, (0.34, 0.292, dz - 0.025), (0.56, 0.024, 0.042),
                      col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.006)
    if cfg["trim_inlay"] == "chrome":
        # Muscle car passenger grab bar
        add_smooth_tube(bm, [(0.16, 0.30, dz - 0.04), (0.18, 0.23, dz - 0.04),
                             (0.54, 0.23, dz - 0.04), (0.56, 0.30, dz - 0.04)],
                        radius=0.011, fillet_r=0.035, col=metal_col, zone_u=ZONE_METAL)

    # 4. Circular / Slatted Air Vents (outer driver, dual center, outer passenger)
    add_air_vent(bm, (-0.59, 0.298, dz - 0.01), radius=0.027, col_ring=metal_col, rot_euler=(0, 0, -0.15))
    add_air_vent(bm, (-0.06, 0.285, dz - 0.01), radius=0.024, col_ring=metal_col, rot_euler=(0, 0, 0.08))
    add_air_vent(bm, (0.04, 0.285, dz - 0.01), radius=0.024, col_ring=metal_col, rot_euler=(0, 0, -0.05))
    add_air_vent(bm, (0.59, 0.298, dz - 0.01), radius=0.027, col_ring=metal_col, rot_euler=(0, 0, 0.15))

    # 5. Steering Column Shroud & Dual Stalks (angled downward ~19 deg behind hub to tuck below gauge cluster)
    add_cylinder_segment(bm, (-0.33, 0.232, 0.822), (-0.33, 0.425, 0.755), 0.038, 0.046,
                         segs=20, col=trim_col, zone_u=ZONE_TRIM)
    # Turn signal (left) & wiper (right) stalks
    for sx in (-1.0, 1.0):
        add_smooth_tube(bm, [(-0.33 + sx * 0.034, 0.252, 0.818),
                             (-0.33 + sx * 0.095, 0.246, 0.835),
                             (-0.33 + sx * 0.125, 0.242, 0.842)],
                        radius=0.0055, fillet_r=0.02, segs=8, col=dash_col, zone_u=ZONE_TRIM)


def add_sculpted_console(bm, cfg):
    dash_col = cfg["dash"]
    trim_col = cfg["trim"]
    stitch_col = cfg["stitch"]
    metal_col = cfg["metal"]

    # Sweeping waterfall center console from dash (Y=0.33, Z=0.84) down to tunnel (Y=0.18, Z=0.55) and back to Y=-0.75
    spine_pts = [
        (0.0, 0.36, 0.85),
        (0.0, 0.29, 0.72),
        (0.0, 0.22, 0.56),
        (0.0, 0.02, 0.54),
        (0.0, -0.35, 0.53),
        (0.0, -0.78, 0.55),
    ]
    smooth_spine = catmull_rom_chain(spine_pts, subdiv=3)
    console_rings = []
    for idx, p in enumerate(smooth_spine):
        t = idx / float(len(smooth_spine) - 1)
        w_top = 0.115 - 0.020 * t
        w_bot = 0.145 - 0.015 * t
        z_bot = 0.24
        ring = [
            (w_bot, p.y, z_bot),
            (w_top, p.y, p.z - 0.02),
            (w_top * 0.78, p.y, p.z),
            (-w_top * 0.78, p.y, p.z),
            (-w_top, p.y, p.z - 0.02),
            (-w_bot, p.y, z_bot),
        ]
        console_rings.append(ring)
    add_lofted_sweep(bm, console_rings, closed_ring=True, cap_start=True, cap_end=True,
                     col=dash_col, zone_u=ZONE_DASH)

    # Refined Center Console Trim Rails (twin longitudinal rails along waterfall edges)
    for sx in (-1.0, 1.0):
        rail_pts = [(sx * (0.092 - 0.015 * (i / 5.0)), p[1], p[2] + 0.004)
                    for i, p in enumerate(spine_pts[:5])]
        add_smooth_tube(bm, rail_pts, radius=0.0085, fillet_r=0.04, segs=8,
                        col=trim_col, zone_u=ZONE_TRIM)

    # Center Stack Details: Stereo / Telemetry Screen / Climate Dials / Toggle Switches
    if cfg["trim_inlay"] in ("rally", "race"):
        # Carbon switch panel + toggle switches + red kill switch
        add_beveled_panel(bm, (0.0, 0.275, 0.72), (0.16, 0.025, 0.14),
                          rot_euler=(0.35, 0.0, 0.0), col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.004)
        for tx in (-0.045, -0.015, 0.015, 0.045):
            add_cylinder_segment(bm, (tx, 0.258, 0.74), (tx, 0.242, 0.748), 0.004, 0.003,
                                 segs=8, col=metal_col, zone_u=ZONE_METAL)
        add_cylinder_segment(bm, (0.048, 0.265, 0.68), (0.048, 0.248, 0.686), 0.010, 0.009,
                             segs=12, col=stitch_col, zone_u=ZONE_STITCH)
    else:
        # Double-DIN / Infotainment head unit + 3 rotary HVAC dials
        add_beveled_panel(bm, (0.0, 0.278, 0.73), (0.17, 0.022, 0.105),
                          rot_euler=(0.32, 0.0, 0.0), col=(0.05, 0.055, 0.065, 1.0), zone_u=ZONE_TRIM, bevel_amt=0.003)
        for dx in (-0.048, 0.0, 0.048):
            add_cylinder_segment(bm, (dx, 0.260, 0.64), (dx, 0.245, 0.645), 0.014, 0.013,
                                 segs=14, col=metal_col, zone_u=ZONE_METAL)

    # Padded center armrest lid behind shifter
    add_beveled_panel(bm, (0.0, -0.34, 0.565), (0.15, 0.34, 0.048),
                      col=cfg["fabric"], zone_u=ZONE_FABRIC, bevel_amt=0.014)


def add_door_cards_and_floor(bm, cfg):
    dash_col = cfg["dash"]
    trim_col = cfg["trim"]
    fabric_col = cfg["fabric"]
    metal_col = cfg["metal"]

    # Sculpted Floor Pan & Side Sills (floor Y=0.24 in OpenXR -> Z=0.24 in Blender)
    add_beveled_panel(bm, (0.0, -0.22, 0.235), (1.46, 1.44, 0.03),
                      col=(0.055, 0.058, 0.068, 1.0), zone_u=ZONE_DASH, bevel_amt=0.005)

    for sx in (-1.0, 1.0):
        # Contoured Door Card Loft from Y=-0.75 (rear) to Y=+0.44 (front)
        door_rings = []
        for s in range(7):
            t = s / 6.0
            y = -0.72 + 1.16 * t
            z_top = 0.85 + 0.03 * math.sin(t * math.pi)
            x_out = sx * 0.74
            x_in = sx * (0.695 - 0.015 * math.sin(t * math.pi))
            ring = [
                (x_out, y, 0.24),
                (x_out, y, z_top),
                (x_in, y, z_top),
                (x_in - sx * 0.015, y, 0.68),
                (x_in, y, 0.44),
                (x_in, y, 0.25),
            ]
            if sx < 0:
                ring = list(reversed(ring))
            door_rings.append(ring)
        add_lofted_sweep(bm, door_rings, closed_ring=True, cap_start=True, cap_end=True,
                         col=dash_col, zone_u=ZONE_DASH)

        # Fabric Door Insert Panel + Sculpted Armrest + Armrest Stitching + Pull Handle + Speaker Grille
        add_beveled_panel(bm, (sx * 0.688, -0.10, 0.62), (0.022, 0.78, 0.24),
                          col=fabric_col, zone_u=ZONE_FABRIC, bevel_amt=0.008)
        add_beveled_panel(bm, (sx * 0.665, -0.12, 0.56), (0.055, 0.46, 0.048),
                          col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.012)
        add_beveled_panel(bm, (sx * 0.640, -0.12, 0.585), (0.007, 0.43, 0.006),
                          col=cfg["stitch"], zone_u=ZONE_STITCH, bevel_amt=0.0015)
        add_beveled_panel(bm, (sx * 0.668, 0.04, 0.73), (0.025, 0.11, 0.028),
                          col=metal_col, zone_u=ZONE_METAL, bevel_amt=0.004)
        if cfg["trim_inlay"] == "rally":
            # Rally WRC fabric door pull strap
            add_beveled_panel(bm, (sx * 0.654, 0.04, 0.69), (0.010, 0.095, 0.018),
                              col=cfg["stitch"], zone_u=ZONE_STITCH, bevel_amt=0.002)
        add_cylinder_segment(bm, (sx * 0.692, 0.22, 0.42), (sx * 0.678, 0.22, 0.42),
                             0.072, 0.068, segs=18, col=trim_col, zone_u=ZONE_TRIM)

    # Footwell Heel Plate & Driver Dead-Pedal
    add_beveled_panel(bm, (-0.33, 0.30, 0.252), (0.26, 0.18, 0.008),
                      col=metal_col, zone_u=ZONE_METAL, bevel_amt=0.002)
    add_beveled_panel(bm, (-0.56, 0.37, 0.31), (0.075, 0.13, 0.014),
                      rot_euler=(0.55, 0.0, 0.0), col=metal_col, zone_u=ZONE_METAL, bevel_amt=0.003)
    if cfg["trim_inlay"] == "rally":
        # Rally WRC Co-Driver Aluminum Footrest
        add_beveled_panel(bm, (0.33, 0.36, 0.31), (0.24, 0.16, 0.016),
                          rot_euler=(0.55, 0.0, 0.0), col=metal_col, zone_u=ZONE_METAL, bevel_amt=0.004)


def add_pillars_roof_and_mirror(bm, cfg):
    dash_col = cfg["dash"]
    trim_col = cfg["trim"]
    metal_col = cfg["metal"]

    # Smooth Curved A-Pillars (kept outside |X| >= 0.62 so forward windshield Y>0.45, Z>0.88 is 100% open!)
    for sx in (-1.0, 1.0):
        a_pts = [
            (sx * 0.70, 0.44, 0.86),
            (sx * 0.67, 0.30, 1.03),
            (sx * 0.63, 0.14, 1.18),
        ]
        add_smooth_tube(bm, a_pts, radius=0.028, fillet_r=0.08, segs=12, col=trim_col, zone_u=ZONE_TRIM)

    # Top Windshield Header Bar (at Z=1.205, Y=0.14)
    add_smooth_tube(bm, [(-0.63, 0.14, 1.205), (0.0, 0.16, 1.215), (0.63, 0.14, 1.205)],
                    radius=0.026, fillet_r=0.12, segs=12, col=trim_col, zone_u=ZONE_TRIM)

    if cfg["has_roof"]:
        # B-Pillars & C-Pillars + Arched Roof Headliner
        for sx in (-1.0, 1.0):
            add_smooth_tube(bm, [(sx * 0.71, -0.45, 0.84), (sx * 0.67, -0.45, 1.05), (sx * 0.62, -0.43, 1.20)],
                            radius=0.032, fillet_r=0.08, segs=12, col=trim_col, zone_u=ZONE_TRIM)
            add_smooth_tube(bm, [(sx * 0.71, -0.92, 0.84), (sx * 0.65, -0.84, 1.04), (sx * 0.60, -0.76, 1.18)],
                            radius=0.034, fillet_r=0.08, segs=12, col=trim_col, zone_u=ZONE_TRIM)

        # Arched Roof Headliner Shell (Z ~ 1.21..1.24, Y in [-0.78, +0.14])
        roof_rings = []
        for s in range(6):
            t = s / 5.0
            y = 0.14 - 0.92 * t
            ring = []
            for rx_s in range(7):
                u = rx_s / 6.0
                x = -0.63 + 1.26 * u
                arch = 0.030 * math.sin(u * math.pi)
                ring.append((x, y, 1.205 + arch))
            roof_rings.append(ring)
        add_lofted_sweep(bm, roof_rings, closed_ring=False, cap_start=False, cap_end=False,
                         col=trim_col, zone_u=ZONE_TRIM)

        if cfg["mid_bulkhead"]:
            # Mid-engine rear firewall / bulkhead behind seats
            add_beveled_panel(bm, (0.0, -0.74, 0.62), (1.34, 0.05, 0.72),
                              col=dash_col, zone_u=ZONE_DASH, bevel_amt=0.01)

        # Subtle Overhead Sun-Visor Housings (Z_bl >= 1.19 so never blocks view)
        for sx in (-1.0, 1.0):
            add_beveled_panel(bm, (sx * 0.34, 0.14, 1.198), (0.34, 0.10, 0.016),
                              col=cfg["fabric"], zone_u=ZONE_FABRIC, bevel_amt=0.004)
            add_cylinder_segment(bm, (sx * 0.48, 0.16, 1.202), (sx * 0.48, 0.16, 1.218),
                                 0.006, 0.006, segs=8, col=metal_col, zone_u=ZONE_METAL)

        # Rearview Mirror Housing mounted to windshield header (OpenXR 0, 1.24, -0.35 -> Blender 0, 0.35, 1.24)
        # Keep mirror housing Y >= 0.347 so mirror quad at y - 0.018 (0.340) is 100% clear toward driver!
        add_cylinder_segment(bm, (0.0, 0.17, 1.20), (0.0, 0.335, 1.21), 0.008, 0.008,
                             segs=10, col=dash_col, zone_u=ZONE_TRIM)
        add_beveled_panel(bm, (0.0, 0.358, 1.205), (0.21, 0.022, 0.056),
                          rot_euler=(0.05, 0.0, -0.06), col=dash_col, zone_u=ZONE_TRIM, bevel_amt=0.006)

    if cfg["trim_inlay"] == "race":
        # Race LM Driver Window-Net Top Rail & Webbing Header
        add_smooth_tube(bm, [(-0.66, -0.10, 1.14), (-0.66, 0.22, 1.12)],
                        radius=0.008, fillet_r=0.02, segs=8, col=metal_col, zone_u=ZONE_METAL)
        add_beveled_panel(bm, (-0.66, 0.06, 1.115), (0.008, 0.30, 0.024),
                          col=cfg["stitch"], zone_u=ZONE_STITCH, bevel_amt=0.002)

    if cfg["roadster"]:
        # Twin Sculpted Roadster Roll Hoops + Wind Blocker + Dash-Mounted Rearview Mirror
        for sx in (-0.33, 0.33):
            hoop_pts = [
                (sx - 0.16, -0.52, 0.78),
                (sx - 0.14, -0.53, 1.04),
                (sx,        -0.54, 1.12),
                (sx + 0.14, -0.53, 1.04),
                (sx + 0.16, -0.52, 0.78),
            ]
            add_smooth_tube(bm, hoop_pts, radius=0.024, fillet_r=0.07, segs=14, col=metal_col, zone_u=ZONE_METAL)
            for bx in (sx - 0.16, sx + 0.16):
                add_cylinder_segment(bm, (bx, -0.52, 0.77), (bx, -0.52, 0.81),
                                     0.030, 0.030, segs=14, col=metal_col, zone_u=ZONE_METAL)
        # Wind-blocker frame between roll hoops
        add_beveled_panel(bm, (0.0, -0.53, 0.94), (0.34, 0.012, 0.18),
                          col=trim_col, zone_u=ZONE_TRIM, bevel_amt=0.004)
        # Rear deck / tonneau bulkhead
        add_beveled_panel(bm, (0.0, -0.68, 0.68), (1.38, 0.34, 0.24),
                          col=dash_col, zone_u=ZONE_DASH, bevel_amt=0.015)
        # Roadster dash-stalk rearview mirror at glTF (0.0, 1.08, -0.35) -> Blender (0.0, 0.35, 1.08)
        add_cylinder_segment(bm, (0.0, 0.34, 0.91), (0.0, 0.355, 1.06), 0.007, 0.007,
                             segs=10, col=metal_col, zone_u=ZONE_METAL)
        add_beveled_panel(bm, (0.0, 0.355, 1.08), (0.20, 0.022, 0.054),
                          rot_euler=(0.04, 0.0, -0.06), col=metal_col, zone_u=ZONE_METAL, bevel_amt=0.006)

    if cfg["has_cage"]:
        # Full FIA / WRC Smooth-Bent Tubular Roll Cage
        cage_col = metal_col
        for sx in (-1.0, 1.0):
            # A-pillar + roof rail + rear down-bar
            add_smooth_tube(bm, [
                (sx * 0.66, 0.40, 0.30),
                (sx * 0.65, 0.40, 0.85),
                (sx * 0.59, 0.12, 1.16),
                (sx * 0.59, -0.45, 1.17),
                (sx * 0.64, -0.88, 0.32),
            ], radius=0.020, fillet_r=0.08, segs=12, col=cage_col, zone_u=ZONE_METAL)
            # Side-impact door bar (angled low so ingress/view is clean)
            add_smooth_tube(bm, [
                (sx * 0.65, 0.38, 0.42),
                (sx * 0.65, -0.44, 0.62),
            ], radius=0.018, fillet_r=0.04, segs=12, col=cage_col, zone_u=ZONE_METAL)
        # Main Hoop + Diagonal Cross Brace behind seats
        add_smooth_tube(bm, [
            (-0.62, -0.45, 0.28),
            (-0.60, -0.45, 1.17),
            (0.60, -0.45, 1.17),
            (0.62, -0.45, 0.28),
        ], radius=0.021, fillet_r=0.09, segs=12, col=cage_col, zone_u=ZONE_METAL)
        add_smooth_tube(bm, [(-0.58, -0.45, 1.15), (0.60, -0.45, 0.32)],
                        radius=0.017, fillet_r=0.04, segs=10, col=cage_col, zone_u=ZONE_METAL)
        # Roof front cross-bar (high up at Z=1.18 so windshield is clear)
        add_smooth_tube(bm, [(-0.59, 0.11, 1.17), (0.59, 0.11, 1.17)],
                        radius=0.018, fillet_r=0.04, segs=10, col=cage_col, zone_u=ZONE_METAL)


def build_cockpit_interior(arch_name):
    cfg = COCKPIT_PRESETS[arch_name]
    bm = bmesh.new()
    add_sculpted_dashboard(bm, cfg)
    add_sculpted_console(bm, cfg)
    add_door_cards_and_floor(bm, cfg)
    add_pillars_roof_and_mirror(bm, cfg)
    return bm


# ==============================================================================
# 4. QA STUDIO RENDERING
# ==============================================================================
def setup_qa_studio(scene):
    world = bpy.data.worlds.new("QAStudio")
    scene.world = world
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.14, 0.17, 0.22, 1.0)
        bg.inputs["Strength"].default_value = 1.1

    key = bpy.data.lights.new(name="Key", type='AREA')
    key.energy = 140.0
    key.size = 2.5
    k_obj = bpy.data.objects.new("Key", key)
    scene.collection.objects.link(k_obj)
    k_obj.location = (0.8, -1.2, 1.6)
    k_obj.rotation_euler = (Vector((0, 0.1, 0.7)) - k_obj.location).to_track_quat('-Z', 'Y').to_euler()

    fill = bpy.data.lights.new(name="Fill", type='AREA')
    fill.energy = 75.0
    fill.size = 2.2
    f_obj = bpy.data.objects.new("Fill", fill)
    scene.collection.objects.link(f_obj)
    f_obj.location = (-1.1, 0.4, 1.3)
    f_obj.rotation_euler = (Vector((0, 0.2, 0.7)) - f_obj.location).to_track_quat('-Z', 'Y').to_euler()

    cam_d = bpy.data.cameras.new("QACam")
    cam_d.lens = 28.0
    cam = bpy.data.objects.new("QACam", cam_d)
    scene.collection.objects.link(cam)
    scene.camera = cam
    return cam


def point_cam(cam, loc, target, lens=28.0):
    cam.data.lens = lens
    cam.location = Vector(loc)
    cam.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat('-Z', 'Y').to_euler()


def main():
    ensure_dirs()
    scene = reset_scene()
    mat_std = make_vertex_color_material("GT2_VCol_Std", roughness=0.45, metallic=0.12)

    all_objs = []

    # 1. Export 6 Steering Wheels
    wheel_styles = [
        ("jdm_sport", "wheel_jdm_sport.glb"),
        ("euro_gt", "wheel_euro_gt.glb"),
        ("muscle_classic", "wheel_muscle_classic.glb"),
        ("rally_wrc", "wheel_rally_wrc.glb"),
        ("race_lm", "wheel_race_lm.glb"),
        ("gt2_yoke", "wheel_gt2_yoke.glb"),
    ]
    wheel_objs = {}
    for style, fname in wheel_styles:
        obj = create_mesh_object(f"wheel_{style}", build_steering_wheel(style), mat_std)
        export_glb(obj, fname)
        wheel_objs[style] = obj
        all_objs.append(obj)

    # 2. Export 3 Seats & 3 Shifters
    seat_bucket = create_mesh_object("seat_bucket", build_seat("bucket"), mat_std)
    sub_b = seat_bucket.modifiers.new(name="Subsurf", type='SUBSURF')
    sub_b.levels = 1
    sub_b.render_levels = 1
    export_glb(seat_bucket, "seat_bucket.glb")

    seat_gt = create_mesh_object("seat_gt_leather", build_seat("gt_leather"), mat_std)
    sub_g = seat_gt.modifiers.new(name="Subsurf", type='SUBSURF')
    sub_g.levels = 1
    sub_g.render_levels = 1
    export_glb(seat_gt, "seat_gt_leather.glb")

    seat_classic = create_mesh_object("seat_classic_touring", build_seat("classic_touring"), mat_std)
    sub_c = seat_classic.modifiers.new(name="Subsurf", type='SUBSURF')
    sub_c.levels = 1
    sub_c.render_levels = 1
    export_glb(seat_classic, "seat_classic_touring.glb")

    shifter_sport = create_mesh_object("shifter_sport", build_sport_shifter(), mat_std)
    export_glb(shifter_sport, "shifter_sport.glb")
    shifter_gated = create_mesh_object("shifter_gated", build_gated_shifter(), mat_std)
    export_glb(shifter_gated, "shifter_gated.glb")
    shifter_rally = create_mesh_object("shifter_rally_seq", build_rally_seq_shifter(), mat_std)
    export_glb(shifter_rally, "shifter_rally_seq.glb")
    all_objs.extend([seat_bucket, seat_gt, seat_classic, shifter_sport, shifter_gated, shifter_rally])

    # 3. Export 8 Cockpits
    cockpit_objs = {}
    for arch in COCKPIT_PRESETS.keys():
        obj = create_mesh_object(f"cockpit_{arch}", build_cockpit_interior(arch), mat_std)
        export_glb(obj, f"cockpit_{arch}.glb")
        cockpit_objs[arch] = obj
        all_objs.append(obj)

    # 4. Render Required QA Shots into <appData>/brain/<conversation-id>/
    cam = setup_qa_studio(scene)

    def hide_all():
        for o in all_objs:
            o.hide_render = True

    # QA 1: wheels_v2_qa.png (6 wheels + 3 seats rotated to show sculpted front + 3 shifters)
    hide_all()
    for idx, style in enumerate(["jdm_sport", "euro_gt", "muscle_classic", "rally_wrc", "race_lm", "gt2_yoke"]):
        o = wheel_objs[style]
        o.hide_render = False
        o.location = ((idx - 2.5) * 0.37, 0.0, 0.38)
    seat_bucket.hide_render = False
    seat_bucket.location = (-0.68, 0.0, -0.58)
    seat_bucket.rotation_euler = (0.0, 0.0, math.radians(145.0))
    seat_gt.hide_render = False
    seat_gt.location = (-0.22, 0.0, -0.58)
    seat_gt.rotation_euler = (0.0, 0.0, math.radians(145.0))
    seat_classic.hide_render = False
    seat_classic.location = (0.24, 0.0, -0.58)
    seat_classic.rotation_euler = (0.0, 0.0, math.radians(145.0))
    shifter_sport.hide_render = False
    shifter_sport.location = (0.58, 0.0, -0.35)
    shifter_gated.hide_render = False
    shifter_gated.location = (0.76, 0.0, -0.35)
    shifter_rally.hide_render = False
    shifter_rally.location = (0.94, 0.0, -0.35)
    point_cam(cam, (0.05, -2.55, 0.15), (0.05, 0.0, 0.02), lens=38.0)
    scene.render.filepath = os.path.join(OUT_QA_DIR, "wheels_v2_qa.png")
    bpy.ops.render.render(write_still=True)

    # QA 2: gt2_cockpits_qa.png (Driver-POV showcase of refined race_lm + gt2_yoke + seat_bucket + shifter_rally)
    hide_all()
    cockpit_objs["race_lm"].hide_render = False
    cockpit_objs["race_lm"].location = (0, 0, 0)
    w_yoke = wheel_objs["gt2_yoke"]
    w_yoke.hide_render = False
    w_yoke.location = (-0.33, 0.20, 0.83)
    w_yoke.rotation_euler = (math.radians(-19.0), 0.0, 0.0)
    seat_bucket.hide_render = False
    seat_bucket.location = (-0.33, -0.28, 0.25)
    seat_bucket.rotation_euler = (0.0, 0.0, 0.0)
    shifter_rally.hide_render = False
    shifter_rally.location = (0.0, 0.20, 0.56)
    point_cam(cam, (-0.33, -0.15, 1.06), (-0.08, 0.48, 0.85), lens=18.0)
    scene.render.filepath = os.path.join(OUT_QA_DIR, "gt2_cockpits_qa.png")
    bpy.ops.render.render(write_still=True)

    # QA 2..4: Driver-POV renders of jdm_90s, race_lm, euro_gt with wheel + seat + shifter mounted
    qa_cockpits = [
        ("jdm_90s", "jdm_sport", seat_bucket, shifter_sport, "cockpit_jdm_90s_qa.png"),
        ("race_lm", "race_lm", seat_bucket, shifter_rally, "cockpit_race_lm_qa.png"),
        ("euro_gt", "euro_gt", seat_gt, shifter_gated, "cockpit_euro_gt_qa.png"),
    ]
    for arch, w_style, s_obj, sh_obj, qa_file in qa_cockpits:
        hide_all()
        cockpit_objs[arch].hide_render = False
        cockpit_objs[arch].location = (0, 0, 0)
        w = wheel_objs[w_style]
        w.hide_render = False
        w.location = (-0.33, 0.20, 0.83)
        w.rotation_euler = (math.radians(-19.0), 0.0, 0.0)
        s_obj.hide_render = False
        s_obj.location = (-0.33, -0.28, 0.25)
        s_obj.rotation_euler = (0.0, 0.0, 0.0)
        sh_obj.hide_render = False
        sh_obj.location = (0.0, 0.20, 0.56)
        # Driver POV at exact cockpitEyeLocal (-0.33, -0.15, 1.06) looking forward toward gauge hood, center stack & windshield
        point_cam(cam, (-0.33, -0.15, 1.06), (-0.08, 0.48, 0.85), lens=18.0)
        scene.render.filepath = os.path.join(OUT_QA_DIR, qa_file)
        bpy.ops.render.render(write_still=True)


if __name__ == "__main__":
    main()
