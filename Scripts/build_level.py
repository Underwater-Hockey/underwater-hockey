"""
Underwater Hockey level builder.  Run INSIDE the Unreal Editor (Python Editor Script Plugin):

    py "<project>/Scripts/build_level.py"

or from a shell (drop the .exe on Linux/macOS):

    UnrealEditor-Cmd.exe PoolSnorkeler.uproject -run=pythonscript -script="Scripts/build_level.py"

What it does (each stage is independent and logged; failures fall back rather than abort):
  1. imports RawAssets/*.png and *.wav into /Game/Pool/Textures and /Game/Pool/Audio
  2. builds materials: M_PoolTile (world-aligned triplanar, tint param), M_Deck, M_Plastic, M_Metal,
     M_Grate, M_Grass and PP_Underwater (per-channel absorption over the in-water path, directional
     in-scatter, animated caustics, light shafts)
  3. creates /Game/Pool/Maps/PoolLevel with sun, sky, fog, clouds, exposure, ground, the OlympicPoolActor,
     a Water-plugin lake sized to the basin (fallback: translucent plane), the UWH court with its two
     goal triggers, and a PlayerStart in the water against the west (team White) end wall
  4. saves everything
Re-running is safe: assets are replaced, the level is rebuilt from scratch.
"""
import math
import os
import unreal

# --------------------------------------------------------------------------- config
PROJECT_DIR = unreal.Paths.project_dir()
RAW_DIR = os.path.normpath(os.path.join(PROJECT_DIR, "RawAssets"))
TEX_PATH = "/Game/Pool/Textures"
MAT_PATH = "/Game/Pool/Materials"
AUD_PATH = "/Game/Pool/Audio"
MAP_PATH = "/Game/Pool/Maps"
MESH_PATH = "/Game/Pool/Meshes"
MAP_NAME = "PoolLevel"

# --- low-poly stand-ins for the engine primitives (docs/ios_rendering.md) -----------------
# /Engine/BasicShapes/Sphere is a 32x32 UV sphere (~960 tris) and every procedural pawn carries
# twelve of them - 71% of its triangle count. These are generated at exactly the SAME 100 cm size
# as the engine shapes (sphere: radius 50 centred on the origin; cylinder: 100 cm tall, 100 cm
# across, centred on the origin), so every scale value already in the C++ stays valid.
SPHERE_LOW_THETA = 12      # longitude segments
SPHERE_LOW_PHI = 8         # latitude segments  -> 168 tris
CYLINDER_LOW_SEGMENTS = 16 # -> 60 tris
# MeshDescription wants triangles wound CLOCKWISE as seen from the front face (the same convention
# UProceduralMeshComponent documents); OBJ is the opposite, and its importer flips for us. If a
# generated shape ever renders inside-out, flip this and re-run.
LOWPOLY_MESH_DESC_CLOCKWISE = True

POOL_L, POOL_W = 5000.0, 2500.0     # cm; must match the OlympicPoolActor defaults
# UWH court footprint along X, used both by build_uwh_court and by the lane-rope gap on the pool.
COURT_X0, COURT_X1 = 1250.0, 3750.0
WATER_Z = -10.0                     # water surface (deck top = 0)
FLOOR_Z = -300.0                    # pool floor
USE_WATER_PLUGIN = False   # the Water plugin lake needs a landscape; the plane + M_Water is deterministic

EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
log = unreal.log
warn = unreal.log_warning


def stage(name):
    log("=" * 12 + " " + name + " " + "=" * 12)


# --------------------------------------------------------------------------- 1. imports
def import_file(filename, dest, is_normal=False, srgb=None):
    src = os.path.join(RAW_DIR, filename)
    if not os.path.exists(src):
        warn("missing raw asset: " + src)
        return None
    task = unreal.AssetImportTask()
    task.filename = src
    task.destination_path = dest
    task.automated = True
    task.replace_existing = True
    task.save = True
    AT.import_asset_tasks([task])
    paths = list(task.imported_object_paths)
    if not paths:
        warn("import produced nothing for " + filename)
        return None
    asset = unreal.load_asset(paths[0])
    if isinstance(asset, unreal.Texture2D):
        if is_normal:
            asset.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            asset.set_editor_property("srgb", False)
            asset.set_editor_property("flip_green_channel", False)
        elif srgb is not None:
            asset.set_editor_property("srgb", srgb)
        asset.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
        asset.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
    if isinstance(asset, unreal.SoundWave):
        asset.set_editor_property("looping", True)
    EAL.save_loaded_asset(asset)
    log("imported " + paths[0])
    return asset


def import_all():
    stage("import raw assets")
    tex = {}
    tex["tile_d"] = import_file("T_PoolTile_D.png", TEX_PATH)
    tex["tile_n"] = import_file("T_PoolTile_N.png", TEX_PATH, is_normal=True)
    tex["deck_d"] = import_file("T_Deck_D.png", TEX_PATH)
    tex["deck_n"] = import_file("T_Deck_N.png", TEX_PATH, is_normal=True)
    tex["caustics"] = import_file("T_Caustics.png", TEX_PATH, srgb=False)
    tex["grass_d"] = import_file("T_Grass_D.png", TEX_PATH)
    tex["water_n"] = import_file("T_Water_N.png", TEX_PATH, is_normal=True)
    import_file("S_AmbientSurface.wav", AUD_PATH)
    import_file("S_AmbientUnderwater.wav", AUD_PATH)
    return tex


# ------------------------------------------------------- 1b. low-poly primitive meshes
# Three ways to get the same two meshes into /Game/Pool/Meshes, tried in order; the first that
# works wins and the rest are skipped. If ALL of them fail the stage logs a warning and does
# nothing else - ASnorkelerCharacter::ResolveBodyShapes falls straight back to the engine shapes,
# so a failure here costs triangles and nothing else.
#   1. GeometryScript   (unreal.GeometryScript_Primitives + GeometryScript_AssetUtils) - needs the
#      GeometryScripting plugin; it owns the winding and the tangents, so it is the preferred path.
#   2. MeshDescription  (unreal.StaticMesh.create_static_mesh_description + build_from_...) - plain
#      Python, no plugin, but we own the winding (see LOWPOLY_MESH_DESC_CLOCKWISE).
#   3. OBJ              - write RawAssets/SM_*.obj from the same arrays and import it. OBJ goes in
#      through the mesh importer, which does the handedness flip itself.


def _sphere_low_arrays(radius=50.0, n_theta=SPHERE_LOW_THETA, n_phi=SPHERE_LOW_PHI):
    """UV sphere centred on the origin, the engine Sphere's own size and pivot (radius 50).

    Returns (positions, normals, uvs, quads, tris); a quad is four vertex indices wound
    counter-clockwise as seen from OUTSIDE the surface, a tri is three. The two pole rows are
    emitted as triangles, not quads, because the quad's fourth corner sits on top of its first and
    a degenerate triangle in a MeshDescription is a build warning at best.
    With the defaults: 117 vertices, 168 triangles (the engine sphere is ~960).
    """
    pos, nrm, uvs = [], [], []
    for i in range(n_phi + 1):                       # 0 = +Z pole, n_phi = -Z pole
        phi = math.pi * i / n_phi
        z, rr = math.cos(phi), math.sin(phi)
        for j in range(n_theta + 1):                 # the seam column is duplicated for clean UVs
            th = 2.0 * math.pi * j / n_theta
            n = (rr * math.cos(th), rr * math.sin(th), z)
            pos.append((n[0] * radius, n[1] * radius, n[2] * radius))
            nrm.append(n)
            uvs.append((float(j) / n_theta, float(i) / n_phi))
    idx = lambda i, j: i * (n_theta + 1) + j
    quads, tris = [], []
    for i in range(n_phi):
        for j in range(n_theta):
            # (i,j) -> (i+1,j) -> (i+1,j+1) -> (i,j+1) is CCW seen from outside: at theta 0 the
            # "down" and "round" edges cross to +X, which is the outward direction there.
            a, b, c, d = idx(i, j), idx(i + 1, j), idx(i + 1, j + 1), idx(i, j + 1)
            if i == 0:                 # a and d are both the +Z pole
                tris.append((a, b, c))
            elif i == n_phi - 1:       # b and c are both the -Z pole
                tris.append((a, c, d))
            else:
                quads.append((a, b, c, d))
    return pos, nrm, uvs, quads, tris


def _cylinder_low_arrays(radius=50.0, half_height=50.0, n=CYLINDER_LOW_SEGMENTS):
    """Capped cylinder centred on the origin, 100 cm tall by default - the engine Cylinder's own
    size and pivot, so existing scale values (diameter/100, length/100) are unchanged."""
    pos, nrm, uvs, quads, tris = [], [], [], [], []

    def add(p, n, uv):
        pos.append(p)
        nrm.append(n)
        uvs.append(uv)
        return len(pos) - 1

    # side: two rings with a duplicated seam column so the wrap-around UV is clean
    bot, top = [], []
    for j in range(n + 1):
        th = 2.0 * math.pi * j / n
        c, s = math.cos(th), math.sin(th)
        u = float(j) / n
        bot.append(add((c * radius, s * radius, -half_height), (c, s, 0.0), (u, 1.0)))
        top.append(add((c * radius, s * radius, half_height), (c, s, 0.0), (u, 0.0)))
    for j in range(n):
        # bottom(j) -> bottom(j+1) -> top(j+1) -> top(j): CCW seen from outside.
        quads.append((bot[j], bot[j + 1], top[j + 1], top[j]))

    # caps: their own vertices, because they need a +/-Z normal rather than the radial one
    cap_t, cap_b = [], []
    for j in range(n):
        th = 2.0 * math.pi * j / n
        c, s = math.cos(th), math.sin(th)
        uv = (0.5 + 0.5 * c, 0.5 - 0.5 * s)
        cap_t.append(add((c * radius, s * radius, half_height), (0.0, 0.0, 1.0), uv))
        cap_b.append(add((c * radius, s * radius, -half_height), (0.0, 0.0, -1.0), uv))
    for j in range(1, n - 1):
        tris.append((cap_t[0], cap_t[j], cap_t[j + 1]))       # CCW seen from +Z
        tris.append((cap_b[0], cap_b[j + 1], cap_b[j]))       # CCW seen from -Z
    return pos, nrm, uvs, quads, tris


def _ccw_triangles(quads, tris):
    """Flatten quads + loose triangles to a triangle list, still CCW-as-seen-from-outside."""
    out = list(tris)
    for a, b, c, d in quads:
        out.append((a, b, c))
        out.append((a, c, d))
    return out


def _new_static_mesh(name):
    path = MESH_PATH + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    # StaticMesh is one of the classes AssetTools will create with no factory (Epic's own
    # procedural-mesh Python snippet does exactly this).
    return AT.create_asset(name, MESH_PATH, unreal.StaticMesh, None)


def _default_shape_material():
    for p in (MAT_PATH + "/M_Plastic", "/Engine/BasicShapes/BasicShapeMaterial"):
        m = unreal.load_asset(p)
        if m:
            return m
    return None


def _lowpoly_via_geometry_script(name, kind):
    """Preferred path: let GeometryScript build and bake the primitive. Raises if the plugin (or
    any of the names below) is missing, and the caller moves on to the next method."""
    prims = unreal.GeometryScript_Primitives
    assets = unreal.GeometryScript_AssetUtils
    dyn = unreal.new_object(unreal.DynamicMesh)
    opts = unreal.GeometryScriptPrimitiveOptions()
    xform = unreal.Transform()
    if kind == "sphere":
        prims.append_sphere_lat_long(dyn, opts, xform, radius=50.0,
                                     steps_phi=SPHERE_LOW_PHI, steps_theta=SPHERE_LOW_THETA,
                                     origin=unreal.GeometryScriptPrimitiveOriginMode.CENTER)
    else:
        prims.append_cylinder(dyn, opts, xform, radius=50.0, height=100.0,
                              radial_steps=CYLINDER_LOW_SEGMENTS, height_steps=0, capped=True,
                              origin=unreal.GeometryScriptPrimitiveOriginMode.CENTER)
    mesh = _new_static_mesh(name)
    mat = _default_shape_material()
    if mat:
        mesh.add_material(mat)
    assets.copy_mesh_to_static_mesh(dyn, mesh, unreal.GeometryScriptCopyMeshToAssetOptions(),
                                    unreal.GeometryScriptMeshWriteLOD())
    return mesh


def _lowpoly_via_mesh_description(name, pos, nrm, uvs, triangles):
    """No-plugin path: build a MeshDescription vertex by vertex. We own the winding here - the
    arrays are CCW-from-outside and MeshDescription wants clockwise-from-the-front, so the index
    order is reversed unless LOWPOLY_MESH_DESC_CLOCKWISE is turned off."""
    mesh = _new_static_mesh(name)
    desc = unreal.StaticMesh.create_static_mesh_description()
    group = desc.create_polygon_group()
    verts = []
    for p in pos:
        v = desc.create_vertex()
        desc.set_vertex_position(v, unreal.Vector(p[0], p[1], p[2]))
        verts.append(v)
    for tri in triangles:
        order = (tri[0], tri[2], tri[1]) if LOWPOLY_MESH_DESC_CLOCKWISE else tri
        insts = []
        for vi in order:
            inst = desc.create_vertex_instance(verts[vi])
            try:
                desc.set_vertex_instance_normal(inst, unreal.Vector(*nrm[vi]))
            except Exception:
                pass   # normals are recomputed at build time if the setter is not exposed
            try:
                desc.set_vertex_instance_uv(inst, unreal.Vector2D(*uvs[vi]), 0)
            except Exception:
                pass
            insts.append(inst)
        desc.create_triangle(group, insts)
    mat = _default_shape_material()
    if mat:
        mesh.add_material(mat)
    mesh.build_from_static_mesh_descriptions([desc], False, True)
    return mesh


def _lowpoly_via_obj(name, pos, nrm, uvs, triangles):
    """Last resort: write an OBJ into RawAssets/ and import it. OBJ is right-handed and
    counter-clockwise, which is exactly what the arrays already are, and the importer does the
    handedness flip - so no winding decision of ours is involved."""
    if not os.path.isdir(RAW_DIR):
        os.makedirs(RAW_DIR)
    obj_path = os.path.join(RAW_DIR, name + ".obj")
    with open(obj_path, "w") as f:
        f.write("# generated by Scripts/build_level.py - low-poly stand-in for an engine primitive\n")
        f.write("o %s\n" % name)
        for p in pos:
            f.write("v %.6f %.6f %.6f\n" % p)
        for t in uvs:
            f.write("vt %.6f %.6f\n" % t)
        for n in nrm:
            f.write("vn %.6f %.6f %.6f\n" % n)
        f.write("s 1\n")
        for tri in triangles:
            f.write("f %s\n" % " ".join("%d/%d/%d" % (i + 1, i + 1, i + 1) for i in tri))
    path = MESH_PATH + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    task = unreal.AssetImportTask()
    task.filename = obj_path
    task.destination_path = MESH_PATH
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = True
    try:
        ui = unreal.FbxImportUI()
        ui.set_editor_property("import_mesh", True)
        ui.set_editor_property("import_as_skeletal", False)
        ui.set_editor_property("import_materials", False)
        ui.set_editor_property("import_textures", False)
        ui.set_editor_property("automated_import_should_detect_type", False)
        ui.static_mesh_import_data.set_editor_property("combine_meshes", True)
        ui.static_mesh_import_data.set_editor_property("generate_lightmap_u_vs", False)
        task.options = ui
    except Exception as e:
        warn("OBJ import options unavailable (%r); importing with defaults" % e)
    AT.import_asset_tasks([task])
    asset = unreal.load_asset(path)
    if not asset:
        raise RuntimeError("OBJ import produced no asset at " + path)
    return asset


def _build_low_poly_shape(name, kind):
    if kind == "sphere":
        pos, nrm, uvs, quads, loose = _sphere_low_arrays()
    else:
        pos, nrm, uvs, quads, loose = _cylinder_low_arrays()
    tris = _ccw_triangles(quads, loose)
    attempts = (
        ("GeometryScript", lambda: _lowpoly_via_geometry_script(name, kind)),
        ("MeshDescription", lambda: _lowpoly_via_mesh_description(name, pos, nrm, uvs, tris)),
        ("OBJ import", lambda: _lowpoly_via_obj(name, pos, nrm, uvs, tris)),
    )
    for how, fn in attempts:
        try:
            mesh = fn()
            if not mesh:
                raise RuntimeError("no asset returned")
            EAL.save_loaded_asset(mesh)
            log("%s built via %s (%d triangles)" % (name, how, len(tris)))
            return mesh
        except Exception as e:                                    # noqa: BLE001
            warn("%s via %s failed: %r" % (name, how, e))
    warn("%s could not be generated by any method; the C++ falls back to the engine primitive "
         "and the pawn keeps its ~960-triangle spheres." % name)
    return None


def build_low_poly_shapes():
    stage("low-poly primitives")
    out = {}
    for name, kind in (("SM_SphereLow", "sphere"), ("SM_CylinderLow", "cylinder")):
        try:
            out[name] = _build_low_poly_shape(name, kind)
        except Exception as e:                                    # noqa: BLE001
            warn("low-poly stage '%s' failed outright: %r" % (name, e))
            out[name] = None
    return out


# --------------------------------------------------------------------------- 2. materials
def new_material(name):
    path = MAT_PATH + "/" + name
    if EAL.does_asset_exist(path):
        EAL.delete_asset(path)
    mat = AT.create_asset(name, MAT_PATH, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None and EAL.does_asset_exist(path):
        # The delete failed because something still references the material (typically the open
        # PoolLevel's instanced meshes). Rebuild the existing asset in place instead of failing.
        mat = unreal.load_asset(path)
        if mat is not None:
            MEL.delete_all_material_expressions(mat)
            warn("%s is still referenced; rebuilt it in place" % name)
    return mat


def node(mat, cls, x, y, **props):
    n = MEL.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        n.set_editor_property(k, v)
    return n


def connect(a, a_out, b, b_in):
    """connect with fallbacks for pin naming differences across engine versions"""
    candidates = [b_in] if b_in else [""]
    if b_in == "UVs":
        candidates += ["Coordinates", "UV"]
    if b_in == "Input":
        candidates += [""]
    if b_in == "":
        candidates += ["Input", "A", "Coordinate"]
    for c in candidates:
        try:
            if MEL.connect_material_expressions(a, a_out, b, c):
                return True
        except Exception as e:  # noqa
            pass
    warn("could not connect %s.%s -> %s.%s" % (a.get_name(), a_out, b.get_name(), b_in))
    return False


def connect_prop(a, a_out, prop):
    if not MEL.connect_material_property(a, a_out, prop):
        warn("could not connect %s -> %s" % (a.get_name(), prop))


def set_props(mat, props, label=""):
    """set_editor_property for each (name, value), probing rather than assuming: engine versions
    move and rename material flags, and a missing one must not abort the build."""
    for k, v in props:
        try:
            mat.set_editor_property(k, v)
        except Exception as e:  # noqa: BLE001
            warn("%s: no property '%s' (%r)" % (label or mat.get_name(), k, e))


def mobile_switch(mat, x, y, desktop_expr, mobile_expr, what):
    """A node whose ES3.1 (mobile) branch is `mobile_expr` and whose every other branch is
    `desktop_expr`, so the desktop graph is bit-identical to what it was.

    FeatureLevelSwitch is the right node; its input pins are an array indexed by feature level and
    the Python connector addresses them by name, which has moved between versions - so probe.
    QualitySwitch is the fallback (mobile runs the Low / Medium buckets). If neither can be wired
    the desktop expression is returned unchanged and the warning tells you which two connections to
    make by hand in the material editor; nothing is silently half-built.
    """
    def try_wire(cls_name, desktop_pins, mobile_pins):
        cls = getattr(unreal, cls_name, None)
        if cls is None:
            return None
        try:
            n = node(mat, cls, x, y)
        except Exception as e:  # noqa: BLE001
            warn("%s: could not create %s (%r)" % (what, cls_name, e))
            return None

        def wire(src, pins):
            for p in pins:
                try:
                    if MEL.connect_material_expressions(src, "", n, p):
                        return True
                except Exception:  # noqa: BLE001
                    pass
            return False
        # The desktop pin has to take first, otherwise a half-wired switch would black out the
        # branch it could not reach.
        if wire(desktop_expr, desktop_pins) and wire(mobile_expr, mobile_pins):
            log("%s: %s wired (mobile branch is the cheap one)" % (what, cls_name))
            return n
        return None

    n = try_wire("MaterialExpressionFeatureLevelSwitch", ["Default", ""], ["ES3_1", "ES31", "ES3.1", "Inputs"])
    if n:
        return n
    n = try_wire("MaterialExpressionQualitySwitch", ["Default", ""], ["Low"])
    if n:
        # Medium is a bonus: mobile scalability usually sits on Low, but a Medium bucket that still
        # took the desktop branch would be the expensive one on a mid device.
        try:
            MEL.connect_material_expressions(mobile_expr, "", n, "Medium")
        except Exception:  # noqa: BLE001
            pass
        return n
    warn("%s: neither FeatureLevelSwitch nor QualitySwitch could be wired from Python. "
         "The DESKTOP graph is intact; to get the mobile saving, open the material and insert a "
         "FeatureLevelSwitch whose Default is '%s' and whose ES3_1 is '%s'."
         % (what, desktop_expr.get_name(), mobile_expr.get_name()))
    return desktop_expr


def use_full_precision(mat, label):
    """Mobile compiles material maths in half precision by default (r.Mobile.FloatPrecisionMode=0),
    and on a GPU that runs half as real fp16 (Android Vulkan with shaderFloat16) that tops out at
    65504. These materials work in world-space centimetres: length() of a 3 m view ray squares
    ~300^2 per axis, and anything past ~2.5 m overflows to inf. In PP_Underwater that makes the
    path infinite and the whole view one flat fog colour. Full precision costs a little ALU on a
    post-process pass and one translucent plane; it is not optional for maths in centimetres."""
    try:
        mat.set_editor_property("float_precision_mode", unreal.MaterialFloatPrecisionMode.MFPM_FULL)
    except Exception as e:
        warn("%s float_precision_mode: %r" % (label, e))


def finish(mat, instanced=True):
    """instanced: mark the material usable on InstancedStaticMeshComponents. Everything the pool
    draws goes through the OlympicPoolActor's 25 ISMs, and a mobile build renders an un-flagged
    material as the default checker, so this is on by default; the post-process material and the
    water plane pass False (neither is ever instanced, and each flag is another permutation to
    compile and ship)."""
    if instanced:
        set_props(mat, [("used_with_instanced_static_meshes", True)])
    MEL.recompile_material(mat)
    EAL.save_loaded_asset(mat)
    log("material built: " + mat.get_path_name())


def triplanar_sample(mat, texture, world_size_cm, x, y, is_normal=False):
    """Returns a node whose output '' is the texture sampled with world-aligned UVs on the dominant axis."""
    wp = node(mat, unreal.MaterialExpressionWorldPosition, x - 900, y)
    scale = 1.0 / float(world_size_cm)
    samples = []
    for i, (r, g, b) in enumerate([(True, True, False), (True, False, True), (False, True, True)]):  # XY, XZ, YZ
        mask = node(mat, unreal.MaterialExpressionComponentMask, x - 700, y + i * 220, r=r, g=g, b=b, a=False)
        connect(wp, "", mask, "Input")
        mul = node(mat, unreal.MaterialExpressionMultiply, x - 550, y + i * 220, const_b=scale)
        connect(mask, "", mul, "A")
        ts = node(mat, unreal.MaterialExpressionTextureSample, x - 400, y + i * 220, texture=texture)
        if is_normal:
            ts.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        connect(mul, "", ts, "UVs")
        samples.append(ts)
    vn = node(mat, unreal.MaterialExpressionVertexNormalWS, x - 700, y + 700)
    absn = node(mat, unreal.MaterialExpressionAbs, x - 550, y + 700)
    connect(vn, "", absn, "Input")
    mz = node(mat, unreal.MaterialExpressionComponentMask, x - 400, y + 700, r=False, g=False, b=True, a=False)
    my = node(mat, unreal.MaterialExpressionComponentMask, x - 400, y + 800, r=False, g=True, b=False, a=False)
    connect(absn, "", mz, "Input")
    connect(absn, "", my, "Input")
    # lerp(YZ, XZ, |ny|) then lerp(that, XY, |nz|)
    l1 = node(mat, unreal.MaterialExpressionLinearInterpolate, x - 200, y + 300)
    connect(samples[2], "RGB", l1, "A")
    connect(samples[1], "RGB", l1, "B")
    connect(my, "", l1, "Alpha")
    l2 = node(mat, unreal.MaterialExpressionLinearInterpolate, x - 50, y + 150)
    connect(l1, "", l2, "A")
    connect(samples[0], "RGB", l2, "B")
    connect(mz, "", l2, "Alpha")
    return l2


_TILE_ROUGH_HLSL = r"""
// Glossy glazed ceramic mosaic face (Roughness ~0.13) vs matte recessed cement grout (Roughness ~0.80).
float lum = dot(TileRGB, float3(0.333, 0.333, 0.334));
float isTile = smoothstep(0.66, 0.80, lum);
return lerp(0.80, BaseRough, isTile);
"""

_DECK_WETNESS_HLSL = r"""
// Organic wet splash patches & damp concrete sheen within ~5.2 m of the active pool perimeter.
float dx = max(max(PoolBounds.x - WPos.x, WPos.x - PoolBounds.z), 0.0);
float dy = max(max(PoolBounds.y - WPos.y, WPos.y - PoolBounds.w), 0.0);
float edgeDist = length(float2(dx, dy));
float zone = 1.0 - smoothstep(70.0, 520.0, edgeDist);
float2 p = WPos.xy * 0.0085;
float n1 = 0.5 + 0.5 * sin(p.x * 1.7 + sin(p.y * 1.4)) * cos(p.y * 1.9 - cos(p.x * 1.2));
float n2 = 0.5 + 0.5 * sin(p.x * 4.1 - p.y * 3.5 + 1.1) * cos(p.x * 2.9 + p.y * 4.7);
float puddle = smoothstep(0.24, 0.58, zone * (0.60 + 0.65 * n1 + 0.30 * n2));
float damp = zone * 0.42;
return saturate(max(puddle, damp));
"""

_GOAL_STEEL_HLSL = r"""
// Fine satin-brushed marine-grade 316L stainless steel roughness variation.
float g1 = sin(WPos.y * 0.22 + WPos.x * 0.17) * 0.5 + 0.5;
float g2 = sin(WPos.y * 0.71 - WPos.z * 0.43 + 1.4) * 0.5 + 0.5;
return lerp(0.19, 0.31, g1 * 0.65 + g2 * 0.35);
"""


def build_tile_material(tex):
    mat = new_material("M_PoolTile")
    base = triplanar_sample(mat, tex["tile_d"], 100.0, -200, 0)
    tint = node(mat, unreal.MaterialExpressionVectorParameter, -400, -300, parameter_name="Tint",
                default_value=unreal.LinearColor(0.62, 0.86, 0.95, 1.0))
    mul = node(mat, unreal.MaterialExpressionMultiply, -100, -150)
    connect(base, "", mul, "A")
    connect(tint, "", mul, "B")
    connect_prop(mul, "", unreal.MaterialProperty.MP_BASE_COLOR)
    if tex.get("tile_n"):
        nrm = triplanar_sample(mat, tex["tile_n"], 100.0, -200, 1200, is_normal=True)
        connect_prop(nrm, "", unreal.MaterialProperty.MP_NORMAL)
    rbase = node(mat, unreal.MaterialExpressionScalarParameter, -400, 400, parameter_name="Roughness", default_value=0.14)
    rough = custom_node(mat, -150, 380, _TILE_ROUGH_HLSL, ["TileRGB", "BaseRough"], "CMOT_FLOAT1", "TileGroutRoughness")
    connect(base, "", rough, "TileRGB")
    connect(rbase, "", rough, "BaseRough")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec = node(mat, unreal.MaterialExpressionConstant, -400, 500, r=0.72)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


def build_deck_material(tex, pool_bounds_mpc=None):
    mat = new_material("M_Deck")
    base = triplanar_sample(mat, tex["deck_d"], 200.0, -200, 0)
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -650, 300)
    pbounds = mpc_vec_param(mat, pool_bounds_mpc, "PoolBounds", -650, 420, (0.0, 0.0, POOL_L, POOL_W))
    wet = custom_node(mat, -420, 300, _DECK_WETNESS_HLSL, ["WPos", "PoolBounds"], "CMOT_FLOAT1", "DeckWetness")
    connect(wpos, "", wet, "WPos")
    connect(pbounds, "", wet, "PoolBounds")
    # Wet concrete darkens noticeably and turns glossy (low roughness catching sky reflections)
    darken = node(mat, unreal.MaterialExpressionLinearInterpolate, -220, 160, const_a=1.0, const_b=0.48)
    connect(wet, "", darken, "Alpha")
    base_wet = node(mat, unreal.MaterialExpressionMultiply, -40, 40)
    connect(base, "", base_wet, "A")
    connect(darken, "", base_wet, "B")
    connect_prop(base_wet, "", unreal.MaterialProperty.MP_BASE_COLOR)
    if tex.get("deck_n"):
        nrm = triplanar_sample(mat, tex["deck_n"], 200.0, -200, 1200, is_normal=True)
        connect_prop(nrm, "", unreal.MaterialProperty.MP_NORMAL)
    rough = node(mat, unreal.MaterialExpressionLinearInterpolate, -220, 380, const_a=0.85, const_b=0.06)
    connect(wet, "", rough, "Alpha")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec = node(mat, unreal.MaterialExpressionLinearInterpolate, -220, 500, const_a=0.45, const_b=0.85)
    connect(wet, "", spec, "Alpha")
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


_PUCK_PVC_HLSL = r"""
float3 N = normalize(Parameters.WorldNormal);
float3 V = normalize(Parameters.CameraVector);
float rim = pow(1.0 - saturate(abs(dot(N, V))), 3.0);
float scuff = 0.5 + 0.5 * sin(WPos.x * 3.7 + sin(WPos.y * 2.9)) * cos(WPos.y * 4.3 - WPos.x * 2.1);
float r = lerp(0.18, 0.36, scuff) * (1.0 - 0.35 * rim);
return clamp(r, 0.12, 0.42);
"""

_PUCK_RIM_HLSL = r"""
float3 N = normalize(Parameters.WorldNormal);
float3 V = normalize(Parameters.CameraVector);
float rim = pow(1.0 - saturate(abs(dot(N, V))), 3.0);
return BaseCol + float3(0.08, 0.095, 0.115) * rim;
"""

_COURTLINE_HLSL = r"""
float w = 0.5 + 0.5 * sin(WPos.x * 0.19 + WPos.y * 0.13) * cos(WPos.x * 0.07 - WPos.y * 0.23);
return lerp(0.16, 0.34, w);
"""


def build_puck_material():
    mat = new_material("M_Puck")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -600, 0, parameter_name="Color",
               default_value=unreal.LinearColor(0.045, 0.050, 0.060, 1.0))
    col3 = node(mat, unreal.MaterialExpressionComponentMask, -430, 0, r=True, g=True, b=True, a=False)
    connect(col, "", col3, "Input")
    base = custom_node(mat, -240, 0, _PUCK_RIM_HLSL, ["BaseCol"], "CMOT_FLOAT3", "PuckRimSheen")
    connect(col3, "", base, "BaseCol")
    connect_prop(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -550, 180)
    rough = custom_node(mat, -240, 180, _PUCK_PVC_HLSL, ["WPos"], "CMOT_FLOAT1", "PuckScuffRough")
    connect(wpos, "", rough, "WPos")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    met = node(mat, unreal.MaterialExpressionConstant, -350, 300, r=0.10)
    connect_prop(met, "", unreal.MaterialProperty.MP_METALLIC)
    spec = node(mat, unreal.MaterialExpressionConstant, -350, 380, r=0.82)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


def build_courtline_material():
    mat = new_material("M_CourtLine")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -450, 0, parameter_name="Color",
               default_value=unreal.LinearColor(0.95, 0.84, 0.07, 1.0))
    connect_prop(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -550, 180)
    rough = custom_node(mat, -240, 180, _COURTLINE_HLSL, ["WPos"], "CMOT_FLOAT1", "VinylTapeRough")
    connect(wpos, "", rough, "WPos")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec = node(mat, unreal.MaterialExpressionConstant, -350, 300, r=0.68)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


def build_goal_material():
    """M_Goal: brushed marine-grade stainless steel for the CMAS underwater hockey goal troughs."""
    mat = new_material("M_Goal")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -450, 0, parameter_name="Color",
               default_value=unreal.LinearColor(0.72, 0.76, 0.80, 1.0))
    connect_prop(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -650, 180)
    rough = custom_node(mat, -400, 180, _GOAL_STEEL_HLSL, ["WPos"], "CMOT_FLOAT1", "BrushedSteelRough")
    connect(wpos, "", rough, "WPos")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    met = node(mat, unreal.MaterialExpressionConstant, -450, 300, r=0.92)
    connect_prop(met, "", unreal.MaterialProperty.MP_METALLIC)
    spec = node(mat, unreal.MaterialExpressionConstant, -450, 380, r=0.85)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


_GRASS_MACRO_HLSL = r"""
// Dual-scale rotated turf sampling + organic sunlit/shaded meadow patches so 200 m lawns never stripe.
float2 uv1 = WPos.xy / 370.0;
float c = 0.766044, s = 0.642788;
float2 uv2 = float2(WPos.x * c - WPos.y * s, WPos.x * s + WPos.y * c) / 1130.0;
float3 t1 = Texture2DSample(Tex, TexSampler, uv1).rgb;
float3 t2 = Texture2DSample(Tex, TexSampler, uv2).rgb;
float2 m = WPos.xy * 0.00065;
float patch1 = 0.5 + 0.5 * sin(m.x * 1.9 + sin(m.y * 1.3)) * cos(m.y * 1.7 - cos(m.x * 1.1));
float patch2 = 0.5 + 0.5 * sin(m.x * 4.7 - m.y * 3.9 + 1.4) * cos(m.x * 3.3 + m.y * 5.1);
float3 turf = lerp(t1, t2, 0.48);
float3 warm = float3(1.08, 1.04, 0.88);
float3 lush = float3(0.82, 0.94, 0.80);
float3 col = turf * lerp(lush, warm, patch1 * 0.70 + patch2 * 0.30);
return col * (0.88 + 0.24 * patch2);
"""


def build_grass_material(tex):
    mat = new_material("M_Grass")
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -650, 0)
    gtex = node(mat, unreal.MaterialExpressionTextureObject, -650, 140, texture=tex["grass_d"])
    grass = custom_node(mat, -350, 40, _GRASS_MACRO_HLSL, ["WPos", "Tex"], "CMOT_FLOAT3", "OrganicTurf")
    connect(wpos, "", grass, "WPos")
    connect(gtex, "", grass, "Tex")
    connect_prop(grass, "", unreal.MaterialProperty.MP_BASE_COLOR)
    rough = node(mat, unreal.MaterialExpressionConstant, -350, 260, r=0.92)
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec = node(mat, unreal.MaterialExpressionConstant, -350, 340, r=0.25)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


def build_simple(name, color, roughness, metallic=0.0, specular=0.5):
    """Four constants into Base Colour / Roughness / Metallic / Specular, default lit shading model.

    This is M_Plastic, the base under every one of the ~1,200 UMaterialInstanceDynamics the pawns
    make (and under most of the pool). It is already as cheap as a lit material gets - no textures,
    no sampler, no derived nodes - so there is nothing to strip for mobile; the only thing it needed
    was the instanced-static-mesh usage flag, which finish() sets. Leave the shading model on the
    default lit: unlit would flatten the whole cast, and none of the fancier models are wanted.
    """
    mat = new_material(name)
    col = node(mat, unreal.MaterialExpressionVectorParameter, -400, 0, parameter_name="Color",
               default_value=unreal.LinearColor(*color))
    connect_prop(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    r = node(mat, unreal.MaterialExpressionScalarParameter, -400, 200, parameter_name="Roughness", default_value=roughness)
    connect_prop(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
    m = node(mat, unreal.MaterialExpressionConstant, -400, 300, r=metallic)
    connect_prop(m, "", unreal.MaterialProperty.MP_METALLIC)
    s = node(mat, unreal.MaterialExpressionConstant, -400, 400, r=specular)
    connect_prop(s, "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)
    return mat


_SKIN_COLOR_HLSL = """
float3 C = Base * lerp(float3(1, 1, 1), float3(1.06, 0.70, 0.66), Paint.r);
C *= lerp(float3(0.62, 0.46, 0.42), float3(1, 1, 1), Paint.g);
C = lerp(C, Base * float3(0.50, 0.52, 0.58), Paint.b * Stubble);
C = lerp(C, HairColor * (0.35 + 0.65 * Paint.g), smoothstep(0.15, 0.85, Face.x));
if (Face.y > 0.5)
{
    // An eyeball: Face.y - 1 is the angle off the gaze axis over 90 degrees.
    float Off = (Face.y - 1.0) * 90.0;
    float3 Eye = EyeColor * lerp(0.45, 1.35, smoothstep(7.0, 19.0, Off));
    Eye *= smoothstep(8.0, 9.5, Off) * (1.0 - 0.7 * smoothstep(18.0, 22.0, Off));
    float3 White = lerp(float3(0.74, 0.71, 0.68), float3(0.66, 0.46, 0.42), smoothstep(35.0, 65.0, Off));
    C = lerp(Eye, White, smoothstep(20.5, 23.0, Off)) * Paint.g;
}
return C;
"""
_SKIN_ROUGHNESS_HLSL = """
// Soft skin by default (submerged or dry on deck); wet gloss only when Wetness > 0 (above water after swimming).
// Gloss/bead pattern uses body-anchored LocalPos so it stays locked to the swimmer as they move and turn.
float R = clamp(Rough + (0.5 - Parameters.VertexColor.a) * 0.35, 0.15, 1.0);
float bead = 0.5 + 0.5 * sin(LocalPos.x * 0.85 + LocalPos.y * 0.73) * cos(LocalPos.z * 0.91 - LocalPos.x * 0.47);
float wetR = lerp(0.13, 0.24, bead);
float finalR = lerp(R, min(R, wetR), saturate(Wetness));
return (Face.y > 0.5) ? 0.08 : finalR;
"""
_GLASS_FRESNEL_HLSL = """
// Water-to-air diving mask lens optics (n_water=1.333 -> n_air=1.0, TIR critical angle ~48.6 deg):
// Nearly clear face-on (0 deg, lens ~14 deg), partial readable reflection on the near lens at 45 deg
// (~30 deg off lens normal), strong gradient reflection on the far lens, near-mirror at 60..75+ deg.
float3 N = normalize(Parameters.WorldNormal);
float3 V = normalize(Parameters.CameraVector);
if (dot(N, V) < 0.0) N = -N;
float C = saturate(dot(N, V));
float t = 1.0 - smoothstep(0.28, 0.955, C);
return saturate(0.025 + 0.94 * pow(max(t, 0.0), 0.36));
"""

_GLASS_REFLECT_HLSL = """
// Head-local reflected pool water gradient (deep teal pool floor -> luminous turquoise mid-water ->
// bright sunlit Snell window overhead) + sun-side-only specular glint. No world-space crawling bands.
float3 N = normalize(Parameters.WorldNormal);
float3 V = normalize(Parameters.CameraVector);
if (dot(N, V) < 0.0) N = -N;
float3 R = reflect(-V, N);
float3 S = normalize(SunDirWater);
// LocalPos is in mask-lens local space (Z ~ -1.8 bottom to +4.5 top, Y ~ +/-1.0..6.5 across lens).
float lensV = saturate((LocalPos.z + 1.8) / 6.3);
float lensH = saturate((abs(LocalPos.y) - 0.8) / 5.8);
float vGrad = saturate(lensV * 0.62 + (R.z * 0.5 + 0.5) * 0.48 - lensH * 0.14);
float sunGrad = pow(saturate(dot(R, S) * 0.5 + 0.5), 2.2);
float3 deepWater = float3(0.04, 0.22, 0.36);
float3 midWater  = float3(0.18, 0.66, 0.82);
float3 skySnell  = float3(0.92, 0.99, 1.00);
float3 envCol = lerp(deepWater, midWater, smoothstep(0.08, 0.52, vGrad));
envCol = lerp(envCol, skySnell, smoothstep(0.42, 0.92, saturate(vGrad * 0.82 + sunGrad * 0.38)));
float sunSide = smoothstep(0.02, 0.18, dot(N, S));
float glint = sunSide * pow(saturate(dot(R, S)), 64.0) * 2.2;
return envCol * SheenColor * (Edge * 1.15) + float3(1.0, 0.98, 0.94) * glint;
"""


def build_skin_material():
    """M_Skin: the swimmers' skin (skinned body + head), subsurface-scattering instead of M_Plastic.

    Skin under a plain default-lit shader reads as painted vinyl: light stops dead at the surface, so
    the terminator is hard and the shadow side goes muddy grey. The Subsurface shading model lets
    light bleed a little way through and come back out warm (SubsurfaceTint x Color), which softens
    the terminator and keeps the shadow side alive - the single biggest cue that separates skin from
    plastic. Specular 0.4 is skin's ~2.8% F0 (M_Plastic uses the 4% default).

    Same `Color` / `Roughness` parameters as M_Plastic, so ASnorkelerCharacter::ApplyGearMaterials
    tints it per swimmer exactly as before (and falls back to M_Plastic if this asset is missing).
    Mobile renders the Subsurface model as default lit - the look degrades to exactly the old one.
    """
    mat = new_material("M_Skin")
    set_props(mat, [("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE)], "M_Skin")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -600, 0, parameter_name="Color",
               default_value=unreal.LinearColor(0.60, 0.37, 0.25, 1))
    r = node(mat, unreal.MaterialExpressionScalarParameter, -600, 200, parameter_name="Roughness", default_value=0.5)
    # What the mesh generator paints into the vertex colours (FSnkMeshSection::Colors in SnorkelerBodyMesh.h):
    # R flushed skin (lips, knuckles, knees), G openness (1 on open skin, less in folds), B where a beard
    # grows, A shine (0.5 neutral). A mesh without colours reads as all ones, i.e. flushed all over, so
    # M_Skin belongs on the swimmers' body and head only. The VertexColor node is wired in so the
    # translator interpolates the colours; the roughness reads A from Parameters itself, since that
    # node's first output is RGB only.
    vc = node(mat, unreal.MaterialExpressionVertexColor, -1200, 40)
    stubble = node(mat, unreal.MaterialExpressionScalarParameter, -1200, 260, parameter_name="Stubble", default_value=0.0)
    # FSnkMeshSection::Paint: X hair (brows, scalp, lashes), Y the angle across an eyeball. The body has no
    # UVs, which reads as zeros, i.e. plain skin.
    face = node(mat, unreal.MaterialExpressionTextureCoordinate, -1200, 360)
    hair = node(mat, unreal.MaterialExpressionVectorParameter, -1200, 480, parameter_name="HairColor",
                default_value=unreal.LinearColor(0.030, 0.018, 0.011, 1))
    eye = node(mat, unreal.MaterialExpressionVectorParameter, -1200, 680, parameter_name="EyeColor",
               default_value=unreal.LinearColor(0.10, 0.045, 0.018, 1))
    skin = custom_node(mat, -800, 0, _SKIN_COLOR_HLSL, ["Base", "Paint", "Stubble", "Face", "HairColor", "EyeColor"], desc="SkinColour")
    connect(face, "", skin, "Face")
    connect(hair, "", skin, "HairColor")
    connect(eye, "", skin, "EyeColor")
    connect(col, "", skin, "Base")
    connect(vc, "", skin, "Paint")
    connect(stubble, "", skin, "Stubble")
    connect_prop(skin, "", unreal.MaterialProperty.MP_BASE_COLOR)
    wpos_sk = node(mat, unreal.MaterialExpressionWorldPosition, -1400, 200)
    lpos_sk = node(mat, unreal.MaterialExpressionTransformPosition, -1180, 200)
    lpos_sk.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    lpos_sk.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    connect(wpos_sk, "", lpos_sk, "Input")
    wet_p = node(mat, unreal.MaterialExpressionScalarParameter, -1180, 300, parameter_name="Wetness", default_value=0.0)
    rough = custom_node(mat, -800, 200, _SKIN_ROUGHNESS_HLSL, ["Rough", "Paint", "Face", "LocalPos", "Wetness"], out_type="CMOT_FLOAT1", desc="SkinRoughness")
    connect(r, "", rough, "Rough")
    connect(vc, "", rough, "Paint")
    connect(face, "", rough, "Face")
    connect(lpos_sk, "", rough, "LocalPos")
    connect(wet_p, "", rough, "Wetness")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec_wet = node(mat, unreal.MaterialExpressionLinearInterpolate, -600, 300, const_a=0.40, const_b=0.78)
    connect(wet_p, "", spec_wet, "Alpha")
    connect_prop(spec_wet, "", unreal.MaterialProperty.MP_SPECULAR)
    tint = node(mat, unreal.MaterialExpressionVectorParameter, -600, 420, parameter_name="SubsurfaceTint",
                default_value=unreal.LinearColor(1.0, 0.36, 0.22, 1))
    sss = node(mat, unreal.MaterialExpressionMultiply, -400, 420)
    connect(skin, "", sss, "A")
    connect(tint, "", sss, "B")
    sss_gain = node(mat, unreal.MaterialExpressionMultiply, -250, 420, const_b=1.15)
    connect(sss, "", sss_gain, "A")
    connect_prop(sss_gain, "", unreal.MaterialProperty.MP_SUBSURFACE_COLOR)
    amount = node(mat, unreal.MaterialExpressionScalarParameter, -600, 560, parameter_name="Subsurface", default_value=0.42)
    connect_prop(amount, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat, instanced=False)
    return mat


def build_mask_glass_material():
    """M_MaskGlass: the diving mask's lenses. Nearly clear, so the eyes show, with a faint tint, the sun's
    highlight from the lit translucent shading, and a Fresnel sheen toward the edges. The sheen is an
    emissive colour because translucency gets no dependable reflections (see build_water_material).
    ASnorkelerCharacter::ApplyGearMaterials falls back to opaque dark glass when this asset is missing."""
    mat = new_material("M_MaskGlass")
    set_props(mat, [("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT),
                    ("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING),
                    ("used_with_static_lighting", False)], "M_MaskGlass")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -600, 0, parameter_name="Color",
               default_value=unreal.LinearColor(0.02, 0.05, 0.06, 1))
    connect_prop(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    rough = node(mat, unreal.MaterialExpressionScalarParameter, -600, 200, parameter_name="Roughness", default_value=0.05)
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    edge = custom_node(mat, -600, 320, _GLASS_FRESNEL_HLSL, [], out_type="CMOT_FLOAT1", desc="GlassFresnel")
    sheen = node(mat, unreal.MaterialExpressionVectorParameter, -600, 440, parameter_name="SheenColor",
                 default_value=unreal.LinearColor(1.0, 1.0, 1.0, 1))
    sheen3 = node(mat, unreal.MaterialExpressionComponentMask, -430, 440, r=True, g=True, b=True, a=False)
    connect(sheen, "", sheen3, "Input")
    sundir = node(mat, unreal.MaterialExpressionVectorParameter, -600, 560, parameter_name="SunDirWater",
                  default_value=unreal.LinearColor(-0.411, -0.288, 0.865, 1))
    sundir3 = node(mat, unreal.MaterialExpressionComponentMask, -430, 560, r=True, g=True, b=True, a=False)
    connect(sundir, "", sundir3, "Input")
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -780, 680)
    lpos = node(mat, unreal.MaterialExpressionTransformPosition, -560, 680)
    set_props(lpos, [("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD),
                     ("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)], "M_MaskGlass.LocalPos")
    connect(wpos, "", lpos, "Input")
    glow = custom_node(mat, -240, 380, _GLASS_REFLECT_HLSL, ["Edge", "SheenColor", "SunDirWater", "LocalPos"], "CMOT_FLOAT3", "GlassWaterReflect")
    connect(edge, "", glow, "Edge")
    connect(sheen3, "", glow, "SheenColor")
    connect(sundir3, "", glow, "SunDirWater")
    connect(lpos, "", glow, "LocalPos")
    connect_prop(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    clear = node(mat, unreal.MaterialExpressionScalarParameter, -600, 680, parameter_name="Opacity", default_value=0.06)
    dense = node(mat, unreal.MaterialExpressionScalarParameter, -600, 760, parameter_name="EdgeOpacity", default_value=0.86)
    opacity = node(mat, unreal.MaterialExpressionLinearInterpolate, -300, 640)
    connect(clear, "", opacity, "A")
    connect(dense, "", opacity, "B")
    connect(edge, "", opacity, "Alpha")
    connect_prop(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat, instanced=False)
    return mat


_BUBBLE_OPTICS_HLSL = r"""
// Air bubble in sunlit water: clear glassy core, bright silvery-cyan TIR Fresnel rim, sharp sun glint.
float3 N = normalize(Parameters.WorldNormal);
float3 V = normalize(Parameters.CameraVector);
float c = saturate(abs(dot(V, N)));
float fres = pow(1.0 - c, 2.2);
float3 R = reflect(-V, N);
float3 S = normalize(float3(-0.411, -0.288, 0.865));
float glint = pow(saturate(dot(R, S)), 72.0) * 2.8 + pow(saturate(R.z), 4.0) * 0.45;
float3 col = float3(0.86, 0.97, 1.0) * (0.38 + 1.95 * fres) + float3(1.0, 1.0, 0.98) * (glint * 1.4);
return float4(col, lerp(0.26, 0.95, fres));
"""

_SPLASH_RING_HLSL = r"""
// Expanding aerated foam ring on the pool surface; Age is 0..1 from PerInstanceCustomData[0].
float2 p = UV - 0.5;
float r = length(p) * 2.0;
float ang = atan2(p.y, p.x);
float wob = 0.045 * sin(ang * 7.0 + Age * 6.0) + 0.028 * cos(ang * 13.0 - Age * 4.5);
float outer = exp(-pow((r - (0.74 + wob)) / 0.15, 2.0));
float inner = 0.65 * exp(-pow((r - (0.44 - wob * 0.7)) / 0.13, 2.0));
float burst = (1.0 - smoothstep(0.0, 0.48, Age)) * exp(-pow(r / 0.52, 2.0)) * 1.0;
float edge = 1.0 - smoothstep(0.86, 1.0, r);
float life = smoothstep(0.0, 0.07, Age) * pow(saturate(1.0 - Age), 1.35);
return saturate((outer + inner + burst) * edge * life);
"""


def build_bubble_material():
    """M_Bubble: translucent Fresnel air bubble for ASnorkelerWaterVfx instanced spheres."""
    mat = new_material("M_Bubble")
    set_props(mat, [("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT),
                    ("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING),
                    ("used_with_static_lighting", False),
                    ("used_with_instanced_static_meshes", True)], "M_Bubble")
    base = node(mat, unreal.MaterialExpressionConstant3Vector, -600, 0,
                constant=unreal.LinearColor(0.82, 0.96, 1.0, 1))
    connect_prop(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    rough = node(mat, unreal.MaterialExpressionConstant, -600, 140, r=0.02)
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec = node(mat, unreal.MaterialExpressionConstant, -600, 220, r=1.0)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    opt = custom_node(mat, -500, 320, _BUBBLE_OPTICS_HLSL, [], out_type="CMOT_FLOAT4", desc="BubbleOptics")
    rgb = node(mat, unreal.MaterialExpressionComponentMask, -260, 300, r=True, g=True, b=True, a=False)
    alpha = node(mat, unreal.MaterialExpressionComponentMask, -260, 420, r=False, g=False, b=False, a=True)
    connect(opt, "", rgb, "Input")
    connect(opt, "", alpha, "Input")
    connect_prop(rgb, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    connect_prop(alpha, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat, instanced=False)
    return mat


def build_splash_ring_material():
    """M_SplashRing: additive expanding foam/ripple ring on the water surface.

    Additive (not translucent) so faint foam never darkens sunlit water from below or above in any venue."""
    mat = new_material("M_SplashRing")
    set_props(mat, [("blend_mode", unreal.BlendMode.BLEND_ADDITIVE),
                    ("shading_model", unreal.MaterialShadingModel.MSM_UNLIT),
                    ("two_sided", True),
                    ("used_with_static_lighting", False),
                    ("used_with_instanced_static_meshes", True)], "M_SplashRing")
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -700, 0)
    age = node(mat, unreal.MaterialExpressionPerInstanceCustomData, -700, 140, data_index=0, const_default_value=0.25)
    ring = custom_node(mat, -460, 60, _SPLASH_RING_HLSL, ["UV", "Age"], out_type="CMOT_FLOAT1", desc="SplashRing")
    connect(uv, "", ring, "UV")
    connect(age, "", ring, "Age")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -460, 220, parameter_name="FoamColor",
               default_value=unreal.LinearColor(0.92, 0.98, 1.0, 1))
    strength = node(mat, unreal.MaterialExpressionScalarParameter, -460, 360, parameter_name="FoamStrength",
                    default_value=1.0)
    ring_s = node(mat, unreal.MaterialExpressionMultiply, -260, 140)
    connect(ring, "", ring_s, "A")
    connect(strength, "", ring_s, "B")
    emis = node(mat, unreal.MaterialExpressionMultiply, -80, 140)
    connect(col, "", emis, "A")
    connect(ring_s, "", emis, "B")
    connect_prop(emis, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, instanced=False)
    return mat


_SOFT_GLOW_HLSL = """
float2 p = abs(UV * 2.0 - 1.0);
float r = saturate(length(p));
float radial = pow(smoothstep(1.0, 0.0, r), max(FalloffPower, 0.25));
float2 e = smoothstep(1.0, 0.84, p);
float rect = e.x * e.y;
return lerp(radial, rect, saturate(RectMode));
"""


def build_soft_glow_material():
    """M_SoftGlow: unlit additive soft radial (or soft-edged rectangular) glow for night lamps,
    deck light pools, clubhouse windows, and natatorium daylight glass. Zero texture samplers;
    works identically on PC and ES3.1 with InstancedStaticMeshComponent."""
    mat = new_material("M_SoftGlow")
    set_props(mat, [("blend_mode", unreal.BlendMode.BLEND_ADDITIVE),
                    ("shading_model", unreal.MaterialShadingModel.MSM_UNLIT),
                    ("two_sided", True),
                    ("used_with_static_lighting", False),
                    ("used_with_instanced_static_meshes", True)], "M_SoftGlow")
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -700, 0)
    falloff = node(mat, unreal.MaterialExpressionScalarParameter, -700, 120, parameter_name="FalloffPower",
                   default_value=2.4)
    rect_mode = node(mat, unreal.MaterialExpressionScalarParameter, -700, 220, parameter_name="RectMode",
                     default_value=0.0)
    mask = custom_node(mat, -440, 60, _SOFT_GLOW_HLSL, ["UV", "FalloffPower", "RectMode"],
                       out_type="CMOT_FLOAT1", desc="SoftGlow")
    connect(uv, "", mask, "UV")
    connect(falloff, "", mask, "FalloffPower")
    connect(rect_mode, "", mask, "RectMode")
    col = node(mat, unreal.MaterialExpressionVectorParameter, -440, 240, parameter_name="GlowColor",
               default_value=unreal.LinearColor(1.0, 0.85, 0.55, 1.0))
    strength = node(mat, unreal.MaterialExpressionScalarParameter, -440, 380, parameter_name="GlowStrength",
                    default_value=1.0)
    mask_s = node(mat, unreal.MaterialExpressionMultiply, -240, 140)
    connect(mask, "", mask_s, "A")
    connect(strength, "", mask_s, "B")
    emis = node(mat, unreal.MaterialExpressionMultiply, -80, 140)
    connect(col, "", emis, "A")
    connect(mask_s, "", emis, "B")
    connect_prop(emis, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, instanced=True)
    return mat


def build_grate_material():
    """dark grate with a fine world-space slot pattern faked through roughness/normal-free stripes"""
    mat = new_material("M_Grate")
    wp = node(mat, unreal.MaterialExpressionWorldPosition, -1100, 0)
    mask = node(mat, unreal.MaterialExpressionComponentMask, -900, 0, r=True, g=True, b=False, a=False)
    connect(wp, "", mask, "Input")
    mul = node(mat, unreal.MaterialExpressionMultiply, -750, 0, const_b=1.0 / 2.5)   # 2.5 cm slots
    connect(mask, "", mul, "A")
    frac = node(mat, unreal.MaterialExpressionFrac, -600, 0)
    connect(mul, "", frac, "Input")
    # slot = step-ish: (frac.x < 0.35 or frac.y < 0.35) -> dark
    mx = node(mat, unreal.MaterialExpressionComponentMask, -450, -60, r=True, g=False, b=False, a=False)
    my = node(mat, unreal.MaterialExpressionComponentMask, -450, 60, r=False, g=True, b=False, a=False)
    connect(frac, "", mx, "Input")
    connect(frac, "", my, "Input")
    mn = node(mat, unreal.MaterialExpressionMin, -300, 0)
    connect(mx, "", mn, "A")
    connect(my, "", mn, "B")
    pw = node(mat, unreal.MaterialExpressionPower, -150, 0, const_exponent=0.35)
    connect(mn, "", pw, "Base")
    tint = node(mat, unreal.MaterialExpressionConstant3Vector, -150, 150, constant=unreal.LinearColor(0.35, 0.36, 0.38, 1))
    out = node(mat, unreal.MaterialExpressionMultiply, 0, 0)
    connect(pw, "", out, "A")
    connect(tint, "", out, "B")
    connect_prop(out, "", unreal.MaterialProperty.MP_BASE_COLOR)
    r = node(mat, unreal.MaterialExpressionConstant, -150, 300, r=0.7)
    connect_prop(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
    finish(mat)
    return mat


def set_blendable_location(mat, want_after_tonemap=True):
    names = (["BL_SCENE_COLOR_AFTER_TONEMAPPING", "BL_AFTER_TONEMAPPING"] if want_after_tonemap
             else ["BL_SCENE_COLOR_BEFORE_BLOOM", "BL_BEFORE_TONEMAPPING"])
    for n in names:
        if hasattr(unreal.BlendableLocation, n):
            mat.set_editor_property("blendable_location", getattr(unreal.BlendableLocation, n))
            return
    warn("no known BlendableLocation enum value found; leaving default")


# Underwater water column (PP_Underwater). HLSL for the two Custom nodes; the inputs are wired in
# build_underwater_pp. Everything here runs after tonemapping, i.e. on display-referred colour.
#
# In-water path length. SceneDepth only sees OPAQUE geometry, so a ray that leaves the water through
# the translucent surface "hits" the sky kilometres away - and a depth fog then paints the whole upper
# half of an underwater view one flat colour: no Snell's window, no silvery surface, no sun. What
# absorbs light is the WATER the ray crosses, so the path is clipped at the surface plane: any pixel
# above WaterZ contributes only (WaterZ - CamZ) / D.z of water. (The general case also handles a
# camera above the plane, which the pawns never blend in, but a coach / rig camera might.)
_UW_PATH_HLSL = r"""
float dist = length(V);
float3 D = V / max(dist, 0.001);
float pz = CamZ + V.z;
float path = dist;
if (CamZ <= WaterZ) {
    if (pz > WaterZ && D.z > 0.0001) { path = min(dist, (WaterZ - CamZ) / D.z); }
} else {
    path = (pz < WaterZ && D.z < -0.0001) ? max(0.0, dist - (CamZ - WaterZ) / -D.z) : 0.0;
}
return max(path, 0.0);
"""

# Beer-Lambert per channel + single-scattering in-scatter. Pure water absorbs red roughly ten times
# faster than blue, so near things keep their colour (skin, an orange vest, the yellow court lines)
# and lose red first with distance, while the in-scattered light that replaces them is brighter
# looking up toward the surface than down into the deep, and brighter again looking toward the
# (refracted) sun - the forward-scattering lobe that makes open water glow up-sun.
_UW_FOG_HLSL = r"""
float dist = max(length(V), 0.001);
float3 D = V / dist;
float3 T = exp(-Path / max(AbsorbDistance, 1.0));
float up = saturate(D.z * 0.5 + 0.5);
float3 inscatter = lerp(FogDeep, FogUp, pow(up, GradientPower));
float sd = saturate(dot(D, normalize(SunDirWater)));
inscatter *= 1.0 + SunGlow * pow(sd, SunGlowPower);
float3 lit = Scene * Tint + Caustic * exp(-dist / CausticFade);
return lit * T + inscatter * (1.0 - T) + Shafts;
"""

# Light shafts. March the in-water part of the view ray; at each sample, follow the refracted sun ray
# back up to the surface and read the (blurred, animated) caustic pattern there. Every sample on a
# line parallel to the sun maps to the same surface point, so the pattern is smeared into shafts
# along the sun direction by construction - this is the standard single-scattering god-ray
# integral, with the surface's caustic focusing as the light cookie. A high mip keeps it soft, so a
# fixed (unjittered) sample pattern does not band; it fades with depth below the surface and with
# distance from the eye.
_UW_SHAFT_HLSL = r"""
int N = (int)round(ShaftSamples);
[branch] if (N <= 0)
{
    return float3(0.0, 0.0, 0.0);
}
N = clamp(N, 1, 16);
float dist = length(V);
float3 D = V / max(dist, 0.001);
float3 S = normalize(SunDirWater);
float L = min(Path, ShaftMaxDistance);
float acc = 0.0;
float invN = 1.0 / (float)N;
[loop] for (int i = 0; i < N; ++i)
{
    float s = ((float)i + 0.5) * invN * L;
    float3 P = float3(0, 0, CamZ) + D * s;          // XY relative to the camera
    float h = max(WaterZ - P.z, 0.0);               // depth of the sample below the surface
    float2 q = CamXY + P.xy + S.xy * (h / max(S.z, 0.25));
    float2 qr = float2(q.x * 0.7986 - q.y * 0.6018, q.x * 0.6018 + q.y * 0.7986);
    float c1 = Tex.SampleLevel(TexSampler, q * ShaftScale + Time * float2(0.021, 0.013), ShaftMip).r;
    float c2 = Tex.SampleLevel(TexSampler, qr * ShaftScale * 0.73 + Time * float2(-0.017, 0.019), ShaftMip).r;
    float c = saturate(0.45 * (c1 + c2) + 1.4 * c1 * c2 - 0.05);
    acc += c * exp(-h / ShaftDepthFade) * exp(-s / ShaftFade);
}
acc *= L * invN * 0.01;                             // per metre of water crossed
float phase = 0.35 + 0.65 * pow(saturate(dot(D, S)), 3.0);
return ShaftColor * (acc * phase * ShaftStrength);
"""


# M_Water front face (desktop). A translucent surface blends as out = Color * A + Behind * (1 - A), so
# to get   out = Sky * F + Glitter + Water * (1 - F) * (1 - T) + Behind * (1 - F) * T
# the opacity is A = 1 - (1 - F) * T and every colour term is divided by A. F is the Schlick fresnel
# of the rippled facet, T the transmittance of the water behind the plane (scene depth - pixel depth,
# i.e. how much water the view ray crosses before it hits the floor or a wall).
_WATER_FRESNEL_HLSL = "return F0 + (1.0 - F0) * pow(1.0 - saturate(C), 5.0);"
_WATER_OPACITY_HLSL = "return clamp(1.0 - (1.0 - F) * T, 0.02, 1.0);"
_WATER_EMISSIVE_HLSL = "return (Sky.rgb * F + Glitter.rgb) / A;"
_WATER_BASE_HLSL = "return Water.rgb * ((1.0 - F) * (1.0 - T) / A);"
_WATER_ROT_UV_HLSL = r"""
float2 p = WXY / Scale;
float c = cos(Angle);
float s = sin(Angle);
float2 r = float2(p.x * c - p.y * s, p.x * s + p.y * c);
return r + float2(SpeedX, SpeedY) * T;
"""

# ES3.1 front-face analytic transmittance (no SceneDepth resolve, 0 extra texture reads). Replaces the
# old ViewFalloff opacity curve that turned the pool into a pale milky sheet at 15-40 deg on phones.
_WATER_MOBILE_TRANSMIT_HLSL = """
float path = Depth / max(C, 0.15);
return exp(-path / max(Clarity, 1.0));
"""

# Uniform runtime quality branch for desktop front-face transmittance (MPC_Quality.WaterQuality):
# Full (>= 0.5) reads SceneDepth; Simple (< 0.5) uses the analytic phone depth path (no pale sheet).
_WATER_DESKTOP_TRANSMIT_HLSL = """
[branch] if (WaterQuality < 0.5)
{
    float path = Depth / max(C, 0.15);
    return exp(-path / max(Clarity, 1.0));
}
return exp(-max(SceneZ - PixelZ, 0.0) / max(Clarity, 1.0));
"""

# Uniform runtime quality branch for desktop front-face sun glitter (MPC_Quality.WaterQuality):
# Full (>= 0.5) evaluates the specular sparkle lobe; Simple (< 0.5) skips it completely.
_WATER_GLITTER_HLSL = """
[branch] if (WaterQuality < 0.5)
{
    return float3(0.0, 0.0, 0.0);
}
float3 sunN = normalize(SunDir);
float s = pow(saturate(dot(Refl, sunN)), GlitterSharpness);
float vis = lerp(0.15, 1.0, Graze);
return SunColor * (s * GlitterStrength * vis);
"""

# ES3.1 front-face sun glitter: kept active in both Full and Simple so the default phone preset
# (Medium / Simple) keeps the same look as main today with zero runtime branch overhead on mobile.
_WATER_GLITTER_MOBILE_HLSL = """
float3 sunN = normalize(SunDir);
float s = pow(saturate(dot(Refl, sunN)), GlitterSharpness);
float vis = lerp(0.15, 1.0, Graze);
return SunColor * (s * GlitterStrength * vis);
"""

# Back-face total-internal-reflection (TIR) mirror of the pool floor and lane lines (0 extra texture
# reads, works on both desktop and ES3.1). Reflects the view ray off the rippled surface normal back
# down to FloorZ and evaluates the 10 dark-blue lane lines + court boundary analytically, fading with
# path length into deep pool turquoise so Snell's window stays the brightest region overhead.
_WATER_TIR_MIRROR_HLSL = r"""
float3 D = -normalize(CamV);
// Use only the gentle large-swell normal scaled by TirRippleScale so reflected lane lines sway as
// broad, continuous bands instead of breaking into scribbled high-frequency specks.
float3 N = normalize(lerp(float3(0.0, 0.0, 1.0), normalize(Norm), TirRippleScale));
float3 R = D - 2.0 * dot(D, N) * N;
float rz = min(R.z, -0.04);
float tFloor = max((FloorZ - WPos.z) / rz, 0.0);
float2 hit = WPos.xy + R.xy * tFloor;
// Screen-space footprint of the reflected floor point: softens band edges and fades lines smoothly
// to their average duty (26/250) when thinner than a pixel so grazing angles never crawl or flicker.
float fwX = max(fwidth(hit.x), 1.0);
float fwY = max(fwidth(hit.y), 1.0);
// Distance to nearest of the pool's lane-line centres (Y = PoolBounds.y + LaneMargin + LaneW*(k+0.5), X in [MinX+200, MaxX-200])
float laneW = max(LaneParams.x, 10.0);
float laneMargin = LaneParams.y;
float laneCount = max(LaneParams.z, 1.0);
float ly = hit.y - PoolBounds.y - laneMargin;
float laneLocal = abs(frac(ly / laneW) - 0.5) * laneW;
float laneSoft = max(16.0, fwY * 1.35);
float laneRaw = 1.0 - smoothstep(max(0.0, 14.0 - laneSoft * 0.35), 14.0 + laneSoft, laneLocal);
float laneFade = 1.0 - smoothstep(55.0, 185.0, fwY);
float inLaneX = smoothstep(PoolBounds.x + 185.0 - fwX, PoolBounds.x + 215.0 + fwX, hit.x)
              * (1.0 - smoothstep(PoolBounds.z - 215.0 - fwX, PoolBounds.z - 185.0 + fwX, hit.x));
float inLaneY = smoothstep(-5.0, 5.0, ly) * (1.0 - smoothstep(laneCount * laneW - 5.0, laneCount * laneW + 5.0, ly));
float laneMask = lerp(0.104, laneRaw, laneFade) * inLaneX * inLaneY;
// Subtle UWH court boundary (CourtBounds), also fwidth-softened
float courtMidX = 0.5 * (CourtBounds.x + CourtBounds.z);
float dxCourt = min(abs(hit.x - CourtBounds.x), min(abs(hit.x - CourtBounds.z), abs(hit.x - courtMidX)));
float dyCourt = min(abs(hit.y - CourtBounds.y), abs(hit.y - CourtBounds.w));
float inCourtX = smoothstep(CourtBounds.x - 15.0, CourtBounds.x + 5.0, hit.x)
               * (1.0 - smoothstep(CourtBounds.z - 5.0, CourtBounds.z + 15.0, hit.x));
float inCourtY = smoothstep(CourtBounds.y - 15.0, CourtBounds.y + 5.0, hit.y)
               * (1.0 - smoothstep(CourtBounds.w - 5.0, CourtBounds.w + 15.0, hit.y));
float cSoftX = max(8.0, fwX * 1.35);
float cSoftY = max(8.0, fwY * 1.35);
float courtFade = 1.0 - smoothstep(25.0, 95.0, max(fwX, fwY));
float courtMask = max((1.0 - smoothstep(0.0, 6.0 + cSoftX, dxCourt)) * inCourtY,
                      (1.0 - smoothstep(0.0, 6.0 + cSoftY, dyCourt)) * inCourtX) * 0.30 * courtFade;
// Check whether the reflected ray hits the pool floor or a side/end wall
float inPool = smoothstep(PoolBounds.x - 35.0, PoolBounds.x + 35.0, hit.x)
             * (1.0 - smoothstep(PoolBounds.z - 35.0, PoolBounds.z + 35.0, hit.x))
             * smoothstep(PoolBounds.y - 35.0, PoolBounds.y + 35.0, hit.y)
             * (1.0 - smoothstep(PoolBounds.w - 35.0, PoolBounds.w + 35.0, hit.y));
float3 floorCol = lerp(FloorColor.rgb, LaneColor.rgb, laneMask);
floorCol = lerp(floorCol, float3(0.42, 0.46, 0.18), courtMask * (1.0 - laneMask));
// Very gentle tile modulation, faded out with fwidth so it never flickers in motion
float tileFade = 1.0 - smoothstep(12.0, 50.0, max(fwX, fwY));
float tileRipple = 1.0 + 0.03 * tileFade * sin(hit.x * 0.08) * sin(hit.y * 0.08);
floorCol *= tileRipple;
float3 hitCol = lerp(DeepColor.rgb * 1.10, floorCol, inPool);
float atten = exp(-tFloor / max(FadeDist, 100.0));
float3 col = lerp(DeepColor.rgb, hitCol, atten);
return col * TirStrength;
"""

# M_CausticLight, the sun's light function. P is the lit pixel relative to the pool centre. Follow the
# refracted sun ray from P back up to the surface and read the animated caustic pattern there (the
# same two panned layers PP_Underwater used to paint on in screen space), so the pattern lands on the
# floor, the walls and the swimmers alike, is seen from above the water as well as below it, and is
# shadowed wherever the sun is. Mean brightness stays ~1: the light is focused, not added.
_CAUSTIC_LF_HLSL = r"""
float3 W = P + PoolCentre;
float h = max(WaterZ - W.z, 0.0);
float3 S = normalize(SunDirWater);
float2 q = W.xy + S.xy * (h / max(S.z, 0.25));
// Two rotated prime-ratio caustic layers so the cellular network never repeats across the 50 m pool.
float2 uv1 = q / CausticScale + Time * float2(0.032, 0.019);
float2 qr = float2(q.x * 0.7986 - q.y * 0.6018, q.x * 0.6018 + q.y * 0.7986);
float2 uv2 = qr / (CausticScale * 0.73) + Time * float2(-0.023, 0.028);
// Real focal-depth sharpening: soft just under the surface, razor-sharp around 1-2.2 m, gently softer at 3 m.
float mip = lerp(1.3, 0.0, smoothstep(0.0, 75.0, h)) + 0.35 * smoothstep(200.0, 320.0, h);
float c1 = Tex.SampleLevel(TexSampler, uv1, mip).r;
float c2 = Tex.SampleLevel(TexSampler, uv2, mip).r;
float web = 0.52 * c1 + 0.48 * c2 + 0.85 * (c1 * c2);
float lf = CausticBase + CausticGain * pow(max(web, 0.0), CausticSharpness);
float inPool = (W.x > PoolBounds.x - 5.0 && W.x < PoolBounds.z + 5.0
             && W.y > PoolBounds.y - 5.0 && W.y < PoolBounds.w + 5.0) ? 1.0 : 0.0;
float below = saturate((WaterZ - W.z) / 15.0) * inPool;
float focus = smoothstep(0.0, 45.0, h) * lerp(1.0, DeepContrast, saturate(h / 300.0));
float k = focus * below;
// the sun has crossed h / S.z of water to get here (grey Beer-Lambert: the atlas is greyscale)
float absorb = lerp(1.0, exp(-h / max(S.z, 0.25) / SunAbsorbDistance), below);
return max(1.0 + (lf - 1.0) * k, 0.0) * absorb;
"""

_UW_DISP_HLSL = r"""
// Subtle prism chromatic dispersion along bright caustic filament edges (desktop only, zero net luminance).
float h = max(WaterZ - WPos.z, 0.0);
float3 S = normalize(SunDirWater);
float2 q = WPos.xy + S.xy * (h / max(S.z, 0.25));
float2 uv = q / 240.0 + Time * float2(0.032, 0.019);
float2 d = S.xy * 0.0032;
float cr = Tex.SampleLevel(TexSampler, uv + d, 0.2).r;
float cg = Tex.SampleLevel(TexSampler, uv, 0.2).r;
float cb = Tex.SampleLevel(TexSampler, uv - d, 0.2).r;
float3 rgb = float3(cr, cg, cb);
float avg = (cr + cg + cb) * 0.333333;
float3 chroma = (rgb - avg);
float dist = length(V);
float fade = exp(-dist / 750.0) * smoothstep(0.0, 45.0, h);
return Scene * chroma * (Mask * Dispersion * fade);
"""

_UW_MOBILE_CAUSTIC_HLSL = r"""
// ES3.1 screen-space caustics: two rotated prime-ratio FFT T_Caustics layers projected along the
// refracted sun ray (so walls get diagonal caustic waves instead of vertical stripes), combined
// additively + multiplicatively so the thin FFT filaments stay a connected luminous web.
float pz = CamZ + V.z;
float h = max(WaterZ - pz, 0.0);
float3 S = normalize(SunDirWater);
float2 q = CamXY + V.xy + S.xy * (h / max(S.z, 0.25));
float2 uv1 = q / CausticScale + Time * float2(0.032, 0.019);
float2 qr = float2(q.x * 0.7986 - q.y * 0.6018, q.x * 0.6018 + q.y * 0.7986);
float2 uv2 = qr / (CausticScale * 0.73) + Time * float2(-0.023, 0.028);
float c1 = Tex.SampleBias(TexSampler, uv1, 0.35).r;
float c2 = Tex.SampleBias(TexSampler, uv2, 0.35).r;
float web = 0.52 * c1 + 0.48 * c2 + 0.85 * (c1 * c2);
float pat = pow(saturate(web), 0.85);
return Scene * (pat * CausticStrength * Mask);
"""


def custom_node(mat, x, y, code, inputs, out_type="CMOT_FLOAT3", desc="Custom"):
    """A MaterialExpressionCustom with named inputs; returns the node. `inputs` is a list of names,
    wired afterwards with connect(src, out, node, name)."""
    n = node(mat, unreal.MaterialExpressionCustom, x, y)
    n.set_editor_property("code", code)
    n.set_editor_property("output_type", getattr(unreal.CustomMaterialOutputType, out_type))
    n.set_editor_property("description", desc)
    ins = []
    for name in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        ins.append(ci)
    n.set_editor_property("inputs", ins)
    return n


_UW_MASK_OPTICS_HLSL = r"""
float2 d = UV - float2(0.5, 0.5);
float r = length(d) * 2.0;
float edge = smoothstep(0.50, 1.25, r);
float2 dir = d / max(length(d), 1e-4);
float3 dC = ddx(Col) * dir.x + ddy(Col) * dir.y;
float shift = edge * OpticsStrength * 2.4;
float3 outCol = float3(Col.r + dC.r * shift, Col.g, Col.b - dC.b * shift);
float vig = 1.0 - smoothstep(0.75, 1.45, r) * 0.24 * OpticsStrength;
float3 glassTint = lerp(float3(1.0, 1.0, 1.0), float3(0.91, 0.99, 1.04), edge * 0.50 * OpticsStrength);
return max(outCol * glassTint * vig, float3(0.0, 0.0, 0.0));
"""


def build_quality_mpc():
    """MPC_Quality: runtime graphics quality scalar parameters read by M_Water and PP_Underwater.

    Defaults are full quality (WaterQuality=1.0, LightShaftSamples=16.0) so the editor and any run
    that never applies settings (PC Auto passthrough, -SimSpec=) stay identical to main.
    """
    path = MAT_PATH + "/MPC_Quality"
    mpc = None
    if EAL.does_asset_exist(path):
        mpc = unreal.load_asset(path)
    if mpc is None:
        mpc = AT.create_asset(
            "MPC_Quality",
            MAT_PATH,
            unreal.MaterialParameterCollection,
            unreal.MaterialParameterCollectionFactoryNew(),
        )
    if mpc is None:
        warn("could not create MPC_Quality at " + path)
        return None

    desired = [
        ("WaterQuality", 1.0),
        ("LightShaftSamples", 16.0),
    ]
    existing = list(mpc.get_editor_property("scalar_parameters") or [])
    by_name = {}
    for p in existing:
        try:
            by_name[str(p.get_editor_property("parameter_name"))] = p
        except Exception:
            pass

    params = []
    for pname, default_val in desired:
        p = by_name.get(pname)
        if p is None:
            p = unreal.CollectionScalarParameter()
            p.set_editor_property("parameter_name", pname)
        p.set_editor_property("default_value", float(default_val))
        params.append(p)
    mpc.set_editor_property("scalar_parameters", params)
    EAL.save_loaded_asset(mpc)
    log("MPC built: " + mpc.get_path_name())
    return mpc


def mpc_param(mat, mpc, param_name, x, y, fallback_value):
    """Create a MaterialExpressionCollectionParameter bound to mpc/param_name, or a Constant fallback."""
    if mpc is None:
        return node(mat, unreal.MaterialExpressionConstant, x, y, r=float(fallback_value))
    n = MEL.create_material_expression(mat, unreal.MaterialExpressionCollectionParameter, x, y)
    n.set_editor_property("collection", mpc)
    n.set_editor_property("parameter_name", param_name)
    return n


def mpc_vec_param(mat, mpc, param_name, x, y, fallback_rgba):
    """Create a MaterialExpressionCollectionParameter for a vector parameter, or a Constant4Vector fallback."""
    if mpc is None:
        return node(mat, unreal.MaterialExpressionConstant4Vector, x, y,
                    constant=unreal.LinearColor(*[float(v) for v in fallback_rgba]))
    n = MEL.create_material_expression(mat, unreal.MaterialExpressionCollectionParameter, x, y)
    n.set_editor_property("collection", mpc)
    n.set_editor_property("parameter_name", param_name)
    return n


def build_pool_bounds_mpc():
    """MPC_PoolBounds: runtime pool, court and lane geometry read by M_Water, M_CausticLight and M_Deck.

    Defaults match the shipped 50x25 m pool, 25x15 m standard court and 10 x 2.5 m lanes verbatim.
    """
    path = MAT_PATH + "/MPC_PoolBounds"
    mpc = None
    if EAL.does_asset_exist(path):
        mpc = unreal.load_asset(path)
    if mpc is None:
        mpc = AT.create_asset(
            "MPC_PoolBounds",
            MAT_PATH,
            unreal.MaterialParameterCollection,
            unreal.MaterialParameterCollectionFactoryNew(),
        )
    if mpc is None:
        warn("could not create MPC_PoolBounds at " + path)
        return None

    desired = [
        ("PoolBounds",  (0.0, 0.0, POOL_L, POOL_W)),
        ("CourtBounds", (COURT_X0, 500.0, COURT_X1, 2000.0)),
        ("LaneParams",  (250.0, 0.0, 10.0, 0.0)),
    ]
    existing = list(mpc.get_editor_property("vector_parameters") or [])
    by_name = {}
    for p in existing:
        try:
            by_name[str(p.get_editor_property("parameter_name"))] = p
        except Exception:
            pass

    params = []
    for pname, rgba in desired:
        p = by_name.get(pname)
        if p is None:
            p = unreal.CollectionVectorParameter()
            p.set_editor_property("parameter_name", pname)
        p.set_editor_property("default_value", unreal.LinearColor(*rgba))
        params.append(p)
    mpc.set_editor_property("vector_parameters", params)
    EAL.save_loaded_asset(mpc)
    log("MPC built: " + mpc.get_path_name())
    return mpc


def build_underwater_pp(tex, quality_mpc=None):
    """The water column seen from under the surface: per-channel absorption over the in-water path,
    directional in-scatter, caustics on up-facing surfaces and (desktop) light shafts.

    Applied After Tonemapping on the pawn / coach / rig cameras whenever the lens is under the plane
    (see ASnorkelerCharacter::ConfigureCameraPostProcess). See the _UW_*_HLSL notes above for the
    maths. Every tunable is a parameter:
      Tint            residual colour of the first metre (was a strong cyan multiply on everything)
      AbsorbDistance  per-channel 1/e distance in cm (red goes first)
      FogUp/FogDeep   in-scattered colour looking at the surface / into the deep, GradientPower between
      SunGlow(Power)  forward-scattering lobe toward SunDirWater (the sun refracted into the water)
      CausticStrength / CausticFade   floor caustics
      Shaft*          light shafts (desktop only; ES3.1 gets none)
    """
    mat = new_material("PP_Underwater")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    set_blendable_location(mat, True)
    use_full_precision(mat, "PP_Underwater")

    scene = node(mat, unreal.MaterialExpressionSceneTexture, -1400, -200,
                 scene_texture_id=unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    # SceneTexture.Color is float4; mask to RGB before any float3 maths.
    scene_rgb = node(mat, unreal.MaterialExpressionComponentMask, -1250, -200, r=True, g=True, b=True, a=False)
    connect(scene, "Color", scene_rgb, "Input")

    # --- view ray: V = pixel world position (reconstructed from scene depth) - camera position.
    # The subtraction happens in a graph node so large-world-coordinate types are resolved before
    # anything reaches HLSL; the Custom nodes only ever see camera-relative float3s.
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -1400, 600)
    campos = node(mat, unreal.MaterialExpressionCameraPositionWS, -1400, 450)
    vray = node(mat, unreal.MaterialExpressionSubtract, -1250, 500)
    connect(wpos, "", vray, "A")
    connect(campos, "", vray, "B")
    camz = node(mat, unreal.MaterialExpressionComponentMask, -1250, 380, r=False, g=False, b=True, a=False)
    connect(campos, "", camz, "Input")
    camxy = node(mat, unreal.MaterialExpressionComponentMask, -1250, 300, r=True, g=True, b=False, a=False)
    connect(campos, "", camxy, "Input")
    waterz = node(mat, unreal.MaterialExpressionScalarParameter, -1250, 1150, parameter_name="WaterZ", default_value=WATER_Z)

    path = custom_node(mat, -1050, 450, _UW_PATH_HLSL, ["V", "CamZ", "WaterZ"], "CMOT_FLOAT1", "InWaterPath")
    connect(vray, "", path, "V")
    connect(camz, "", path, "CamZ")
    connect(waterz, "", path, "WaterZ")

    tint = node(mat, unreal.MaterialExpressionVectorParameter, -1250, -350, parameter_name="Tint",
                default_value=unreal.LinearColor(0.93, 0.98, 1.0, 1.0))

    # --- caustics mask (shared: desktop disp uses up-facing * below-water; ES3.1 uses below-water)
    strength = node(mat, unreal.MaterialExpressionScalarParameter, -650, 860, parameter_name="CausticStrength", default_value=0.80)
    cscale = node(mat, unreal.MaterialExpressionScalarParameter, -650, 780, parameter_name="CausticScale", default_value=240.0)

    # up-facing mask from the GBuffer normal.
    #
    # MOBILE: PostProcessInput0, SceneDepth, CustomDepth and CustomStencil are the SceneTexture IDs
    # the mobile renderer supports in a post-process material (and only with r.MobileHDR=1, which is
    # also what the After-Tonemapping blendable location above needs). WorldNormal is a GBuffer
    # lookup and the mobile forward path has no GBuffer, so on ES3.1 this whole branch would read
    # back black and the caustics would vanish. Swap it for a constant 1 there: the below-water
    # world-position mask still keeps the caustics under the surface, they just also land on the
    # walls instead of only on up-facing floor. Cheaper, and the alternative is no caustics at all.
    wn = node(mat, unreal.MaterialExpressionSceneTexture, -1400, 900, scene_texture_id=unreal.SceneTextureId.PPI_WORLD_NORMAL)
    nz = node(mat, unreal.MaterialExpressionComponentMask, -1250, 900, r=False, g=False, b=True, a=False)
    connect(wn, "Color", nz, "Input")
    nz_desktop = node(mat, unreal.MaterialExpressionSaturate, -1100, 900)
    connect(nz, "", nz_desktop, "Input")
    nz_mobile = node(mat, unreal.MaterialExpressionConstant, -1100, 1000, r=1.0)
    nzs = mobile_switch(mat, -960, 900, nz_desktop, nz_mobile, "PP_Underwater up-facing mask")
    # below-water mask: saturate((WaterZ - worldZ) / 60)
    wz = node(mat, unreal.MaterialExpressionComponentMask, -1250, 1050, r=False, g=False, b=True, a=False)
    connect(wpos, "", wz, "Input")
    sub = node(mat, unreal.MaterialExpressionSubtract, -1100, 1080)
    connect(waterz, "", sub, "A")
    connect(wz, "", sub, "B")
    subm = node(mat, unreal.MaterialExpressionMultiply, -950, 1080, const_b=1.0 / 60.0)
    connect(sub, "", subm, "A")
    below = node(mat, unreal.MaterialExpressionSaturate, -800, 1080)
    connect(subm, "", below, "Input")
    mask = node(mat, unreal.MaterialExpressionMultiply, -650, 950)
    connect(nzs, "", mask, "A")
    connect(below, "", mask, "B")


    # --- the sun under water: SunDir of M_Water (pitch -48, yaw 35: 48 deg elevation) refracted by
    # Snell (sin 42 / 1.333 -> 30 deg off vertical), pointing TOWARD the sun.
    sundirw = node(mat, unreal.MaterialExpressionVectorParameter, -500, 1250, parameter_name="SunDirWater",
                   default_value=unreal.LinearColor(-0.411, -0.288, 0.865, 1))
    sundir3 = node(mat, unreal.MaterialExpressionComponentMask, -350, 1250, r=True, g=True, b=True, a=False)
    connect(sundirw, "", sundir3, "Input")

    # --- light shafts (desktop only)
    caus_tex = node(mat, unreal.MaterialExpressionTextureObject, -500, 1400, texture=tex["caustics"])
    ttime = node(mat, unreal.MaterialExpressionTime, -500, 1500)
    shafts = custom_node(mat, -200, 1300, _UW_SHAFT_HLSL,
                         ["V", "Path", "CamZ", "CamXY", "WaterZ", "SunDirWater", "Tex", "Time", "ShaftScale",
                          "ShaftMip", "ShaftMaxDistance", "ShaftFade", "ShaftDepthFade", "ShaftStrength", "ShaftColor",
                          "ShaftSamples"],
                         "CMOT_FLOAT3", "LightShafts")
    shaft_samples = mpc_param(mat, quality_mpc, "LightShaftSamples", -500, 1980, 16.0)
    connect(shaft_samples, "", shafts, "ShaftSamples")
    for name, default in [("ShaftScale", 1.0 / 380.0), ("ShaftMip", 2.4), ("ShaftMaxDistance", 1900.0),
                          ("ShaftFade", 1200.0), ("ShaftDepthFade", 280.0), ("ShaftStrength", 0.42)]:
        p = node(mat, unreal.MaterialExpressionScalarParameter, -500, 1600 + len(name), parameter_name=name,
                 default_value=default)
        connect(p, "", shafts, name)
    shaftcol = node(mat, unreal.MaterialExpressionVectorParameter, -500, 1900, parameter_name="ShaftColor",
                    default_value=unreal.LinearColor(0.70, 0.93, 1.0, 1))
    shaftcol3 = node(mat, unreal.MaterialExpressionComponentMask, -350, 1900, r=True, g=True, b=True, a=False)
    connect(shaftcol, "", shaftcol3, "Input")
    connect(shaftcol3, "", shafts, "ShaftColor")
    for src, pin in [(vray, "V"), (path, "Path"), (camz, "CamZ"), (camxy, "CamXY"), (waterz, "WaterZ"),
                     (sundir3, "SunDirWater"), (caus_tex, "Tex"), (ttime, "Time")]:
        connect(src, "", shafts, pin)
    # MOBILE: a 16-tap loop per pixel over the whole screen is exactly the kind of cost a phone GPU
    # cannot pay; ES3.1 gets no shafts (the switch compiles the branch out).
    no_shafts = node(mat, unreal.MaterialExpressionConstant3Vector, -200, 1500, constant=unreal.LinearColor(0, 0, 0, 1))
    shafts_sw = mobile_switch(mat, 0, 1300, shafts, no_shafts, "PP_Underwater light shafts")

    # --- water column: absorption + in-scatter over the in-water path
    fog = custom_node(mat, 150, 0, _UW_FOG_HLSL,
                      ["Scene", "Tint", "Caustic", "V", "Path", "AbsorbDistance", "FogUp", "FogDeep", "GradientPower",
                       "SunDirWater", "SunGlow", "SunGlowPower", "CausticFade", "Shafts"],
                      "CMOT_FLOAT3", "WaterColumn")
    tint3 = node(mat, unreal.MaterialExpressionComponentMask, -1100, -350, r=True, g=True, b=True, a=False)
    connect(tint, "", tint3, "Input")
    for pname, col in [("AbsorbDistance", (600.0, 1800.0, 2700.0)),
                       ("FogUp", (0.24, 0.62, 0.74)),
                       ("FogDeep", (0.02, 0.17, 0.28))]:
        v = node(mat, unreal.MaterialExpressionVectorParameter, -200, 200 + 120 * len(pname), parameter_name=pname,
                 default_value=unreal.LinearColor(col[0], col[1], col[2], 1))
        m3 = node(mat, unreal.MaterialExpressionComponentMask, -50, 200 + 120 * len(pname), r=True, g=True, b=True, a=False)
        connect(v, "", m3, "Input")
        connect(m3, "", fog, pname)
    for pname, default in [("GradientPower", 1.3), ("SunGlow", 0.9), ("SunGlowPower", 6.0), ("CausticFade", 1400.0)]:
        p = node(mat, unreal.MaterialExpressionScalarParameter, -50, 700 + 10 * len(pname), parameter_name=pname,
                 default_value=default)
        connect(p, "", fog, pname)
    # Desktop: the caustics now come from the sun's light function (M_CausticLight), so they are already
    # in the scene colour - lit only where the sun reaches and visible from above the water too. Adding
    # them here as well would double them. ES3.1 keeps this screen-space version (the light function's
    # mobile branch is a constant 1).
    disp_str = node(mat, unreal.MaterialExpressionScalarParameter, -350, 520,
                    parameter_name="CausticDispersion", default_value=0.10)
    disp = custom_node(mat, -200, 560, _UW_DISP_HLSL,
                       ["Scene", "WPos", "V", "WaterZ", "SunDirWater", "Tex", "Time", "Mask", "Dispersion"],
                       "CMOT_FLOAT3", "CausticDispersion")
    for src_n, pin in [(scene_rgb, "Scene"), (wpos, "WPos"), (vray, "V"), (waterz, "WaterZ"),
                       (sundir3, "SunDirWater"), (caus_tex, "Tex"), (ttime, "Time"),
                       (mask, "Mask"), (disp_str, "Dispersion")]:
        connect(src_n, "", disp, pin)
    caus_col = custom_node(mat, -200, 720, _UW_MOBILE_CAUSTIC_HLSL,
                           ["Scene", "V", "CamZ", "CamXY", "WaterZ", "SunDirWater",
                            "Tex", "Time", "CausticScale", "CausticStrength", "Mask"],
                           "CMOT_FLOAT3", "MobileCaustics")
    for src_n, pin in [(scene_rgb, "Scene"), (vray, "V"), (camz, "CamZ"), (camxy, "CamXY"),
                       (waterz, "WaterZ"), (sundir3, "SunDirWater"), (caus_tex, "Tex"),
                       (ttime, "Time"), (cscale, "CausticScale"), (strength, "CausticStrength"),
                       (mask, "Mask")]:
        connect(src_n, "", caus_col, pin)
    caus_sw = mobile_switch(mat, -50, 650, disp, caus_col, "PP_Underwater caustics")
    for src, pin in [(scene_rgb, "Scene"), (tint3, "Tint"), (caus_sw, "Caustic"), (vray, "V"), (path, "Path"),
                     (sundir3, "SunDirWater"), (shafts_sw, "Shafts")]:
        connect(src, "", fog, pin)
    scr_pos = node(mat, unreal.MaterialExpressionScreenPosition, 150, 260)
    opt_str = node(mat, unreal.MaterialExpressionScalarParameter, 150, 360,
                   parameter_name="MaskOpticsStrength", default_value=1.0)
    mask_opt = custom_node(mat, 380, 120, _UW_MASK_OPTICS_HLSL,
                           ["Col", "UV", "OpticsStrength"], "CMOT_FLOAT3", "MaskOptics")
    connect(fog, "", mask_opt, "Col")
    connect(scr_pos, "ViewportUV", mask_opt, "UV")
    connect(opt_str, "", mask_opt, "OpticsStrength")
    final_uw = mobile_switch(mat, 580, 60, mask_opt, fog, "PP_Underwater mask optics")
    connect_prop(final_uw, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, instanced=False)
    return mat


def build_caustic_light_function(tex, pool_bounds_mpc=None):
    """M_CausticLight: the Sun's light function - pool caustics as focused sunlight.

    Caustics used to be a screen-space term in PP_Underwater, so they existed only while the camera
    was under the surface: from the deck, the waterline or any above-water shot the floor was evenly
    lit, which is the single most obvious thing a sunny outdoor pool is never. As a light function on
    the directional light they modulate the sun itself below the water plane - the floor, the walls,
    the court lines and the swimmers - from every camera, and they drop out in shadow exactly like
    real caustics. See _CAUSTIC_LF_HLSL for the maths. Tunables:
      CausticBase / CausticGain / CausticSharpness
                                  lf = Base + Gain * (c1 * c2)^Sharpness. This runs BEFORE the
                                  tonemapper, whose shoulder squashes bright peaks while dim troughs
                                  stay visible, so a plain product reads as dark cloud blotches. Raised
                                  to 2.5 the product averages ~0.010 with its median near 0.05x that
                                  and its 99th percentile ~15x: most of the floor sits flat at Base
                                  and the light gathers into thin bright lines. 0.65 + 45 * c^2.5
                                  averages ~1.1.
      CausticScale                world size (cm) of the first caustic layer; the second is 0.73x
      DeepContrast                contrast left at the 3 m floor relative to just under the surface
      SunAbsorbDistance           grey 1/e distance for sunlight along its refracted path, so the
                                  3 m floor gets ~0.75 of the sun (the floor was near white from above)
    ES3.1 gets a constant 1 (and keeps PP_Underwater's screen-space caustics instead).
    """
    mat = new_material("M_CausticLight")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_LIGHT_FUNCTION)
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -900, 0)
    # Subtract the pool centre in the graph so large-world-coordinate types resolve before the HLSL.
    centre = node(mat, unreal.MaterialExpressionConstant3Vector, -900, 120,
                  constant=unreal.LinearColor(POOL_L * 0.5, POOL_W * 0.5, 0.0, 1))
    rel = node(mat, unreal.MaterialExpressionSubtract, -700, 40)
    connect(wpos, "", rel, "A")
    connect(centre, "", rel, "B")
    lf = custom_node(mat, -300, 0, _CAUSTIC_LF_HLSL,
                     ["P", "PoolCentre", "PoolBounds", "WaterZ", "SunDirWater", "Tex", "Time",
                      "CausticBase", "CausticGain", "CausticSharpness", "CausticScale", "DeepContrast",
                      "SunAbsorbDistance"],
                     "CMOT_FLOAT1", "PoolCaustics")
    connect(rel, "", lf, "P")
    connect(centre, "", lf, "PoolCentre")
    pbounds = mpc_vec_param(mat, pool_bounds_mpc, "PoolBounds", -700, 200, (0.0, 0.0, POOL_L, POOL_W))
    connect(pbounds, "", lf, "PoolBounds")
    sunw = node(mat, unreal.MaterialExpressionVectorParameter, -900, 300, parameter_name="SunDirWater",
                default_value=unreal.LinearColor(-0.411, -0.288, 0.865, 1))
    sunw3 = node(mat, unreal.MaterialExpressionComponentMask, -700, 300, r=True, g=True, b=True, a=False)
    connect(sunw, "", sunw3, "Input")
    connect(sunw3, "", lf, "SunDirWater")
    ctex = node(mat, unreal.MaterialExpressionTextureObject, -700, 420, texture=tex["caustics"])
    connect(ctex, "", lf, "Tex")
    connect(node(mat, unreal.MaterialExpressionTime, -700, 540), "", lf, "Time")
    for i, (pname, default) in enumerate([("WaterZ", WATER_Z), ("CausticBase", 0.66), ("CausticGain", 2.65),
                                          ("CausticSharpness", 1.35),
                                          ("CausticScale", 240.0), ("DeepContrast", 0.90),
                                          ("SunAbsorbDistance", 1200.0)]):
        p = node(mat, unreal.MaterialExpressionScalarParameter, -700, 640 + 100 * i, parameter_name=pname,
                 default_value=default)
        connect(p, "", lf, pname)
    one = node(mat, unreal.MaterialExpressionConstant, -300, 200, r=1.0)
    out = mobile_switch(mat, -100, 0, lf, one, "M_CausticLight")
    connect_prop(out, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, instanced=False)
    return mat


def build_water_material(tex, quality_mpc=None, pool_bounds_mpc=None):
    """M_Water: translucent, two-sided pool surface that reads like real water from every angle.

    FRONT FACE (desktop): FRESNEL + CLARITY. What you see on a pool from above is two things added:
    the sky reflected with the fresnel weight F, and the floor seen through (1 - F) of the surface and
    through T = exp(-d / ClarityDistance) of water, the rest of that light being the water's own
    colour (WaterColor, lit like any surface so it follows the venue). d is scene depth - pixel depth,
    the water the view ray crosses behind the plane. The translucent blend has a single opacity, so
    the graph solves for it: A = 1 - (1 - F) T, with the sky/glitter emissive and the water body base
    colour each divided by A (_WATER_*_HLSL).
        c = saturate(abs(dot(CameraVectorWS, N)))            # cos of the incidence on the ripple facet
        F = FresnelF0 + (1 - FresnelF0) (1 - c)^5             # 0.02 looking down, 0.13 at 20 deg, 0.9 at 2 deg
    So from the deck (20-40 deg down) the tiles, the lane lines and the court read through the surface
    and turn to water colour with distance, while at a swimmer's grazing angle F takes over and the far
    water is sky - which is also why a swimmer at the surface cannot read the far floor: rays from an
    eye 15 cm up meet the water at a few degrees, where nearly all of the light is reflected. (An
    earlier version faked this with an opacity curve of its own, 0.83 at 20 deg, which turned the whole
    pool into a flat milky sheet from every above-water camera.)

    REFLECTION. Not left to SSR / Lumen (translucency reflections are unreliable and would make the
    look depend on scalability settings). The sky is emissive: the reflection vector's Z through a
    horizon->zenith gradient (SkyStrength; the venues set these), weighted by F. A very tight specular
    lobe on SunDir (GlitterSharpness 300) adds the rippled sun glitter - it only shows when you look
    up-sun, which is correct. SSR / HQ forward reflections stay enabled on top.

    MOBILE (ES3.1) shares the same Schlick Fresnel + Beer-Lambert front face and sun glitter via an
    analytic water-column transmittance estimate (MobileWaterDepth = 290 cm, zero extra texture reads
    and no SceneDepth resolve; the Beach sea plane uses the same nominal depth). The floor caustics
    seen through the surface come from the sun's light function (M_CausticLight) on desktop and
    PP_Underwater on ES3.1, not from this material.

    BACK FACE (seen from below). TwoSidedSign branches the graph. Outside Snell's window the underside
    is an analytic wavy total-internal-reflection mirror of the pool floor and lane lines driven by
    the large 4.30 m swell octave (TirFloorColor / TirLaneColor / TirDeepColor / TirStrength, zero
    extra texture reads); inside it sits the brighter overhead Snell's window (SnellColor *
    SnellStrength * pow(c, SnellPower)). Opacity runs UnderOpacityUp (through the window) to
    UnderOpacityGrazing (TIR). The water column tint is still PP_Underwater's job.

    Every value is a Scalar/VectorParameter. There is no Python setter for a *base* material's
    parameter defaults (unreal.MaterialEditingLibrary only exposes the getters plus the
    set_material_instance_* family), so tune by editing the defaults here and calling
    claude_dev_tools rebuild_level - it is ~9 s - or by hand in the material editor.
    """
    mat = new_material("M_Water")
    use_full_precision(mat, "M_Water")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("two_sided", True)
    # Mobile: this plane never takes part in a lightmap bake (it is a runtime-lit translucent
    # surface over a fully dynamic scene), and leaving the flag on costs a whole extra shader
    # permutation per platform. See docs/ios_rendering.md.
    set_props(mat, [("used_with_static_lighting", False)], "M_Water")
    for prop, val in [("translucency_lighting_mode", "TLM_SURFACE_PER_PIXEL_LIGHTING"),
                      ("refraction_method", "RM_INDEX_OF_REFRACTION")]:
        try:
            enum = unreal.TranslucencyLightingMode if prop.startswith("translucency") else unreal.RefractionMode
            mat.set_editor_property(prop, getattr(enum, val))
        except Exception as e:
            warn("%s: %r" % (prop, e))
    # Reflection-quality switches. Names differ between engine versions / renderers, so probe each
    # one and log what actually took. On UE 5.8.2 all three below exist; there is NO per-material
    # Lumen translucency-reflection flag (that lives on the post-process volume and the
    # r.Lumen.TranslucencyReflections.* cvars), which is exactly why the sky and sun terms are
    # emissive fallbacks rather than relying on real reflections.
    for prop, val in [("screen_space_reflections", True),
                      ("use_hq_forward_reflections", True),
                      ("forward_blends_sky_light_cubemaps", True)]:
        try:
            mat.set_editor_property(prop, val)
            log("M_Water: %s = %r" % (prop, val))
        except Exception as e:
            warn("M_Water: no property '%s' (%r)" % (prop, e))

    # ----------------------------------------------------------------- ripple normal
    # Three rotated, prime-ratio octaves on world XY (4.30 m swell @ 0 deg, 1.93 m chop @ 37 deg,
    # 0.89 m capillary sparkle @ -29 deg) so no periodic checkerboard/waffle grid appears across the 50 m pool.
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -1950, 0)
    wxy = node(mat, unreal.MaterialExpressionComponentMask, -1800, 0, r=True, g=True, b=False, a=False)
    connect(wpos, "", wxy, "Input")
    wtime = node(mat, unreal.MaterialExpressionTime, -1800, 160)
    layer_specs = [
        (430.0,  0.0,    0.055,  0.036, 0.50, -140),
        (193.0,  0.646, -0.016,  0.019, 0.38,   60),
        ( 89.0, -0.506,  0.023, -0.018, 0.24,  260),
    ]
    weighted_xy = []
    for idx, (sc, ang, sx, sy, wt, yp) in enumerate(layer_specs):
        uvn = custom_node(mat, -1620, yp, _WATER_ROT_UV_HLSL,
                          ["WXY", "T", "Scale", "Angle", "SpeedX", "SpeedY"],
                          "CMOT_FLOAT2", "WaterRotUV%d" % idx)
        connect(wxy, "", uvn, "WXY")
        connect(wtime, "", uvn, "T")
        connect(node(mat, unreal.MaterialExpressionConstant, -1760, yp - 20, r=sc), "", uvn, "Scale")
        connect(node(mat, unreal.MaterialExpressionConstant, -1760, yp + 10, r=ang), "", uvn, "Angle")
        connect(node(mat, unreal.MaterialExpressionConstant, -1760, yp + 40, r=sx), "", uvn, "SpeedX")
        connect(node(mat, unreal.MaterialExpressionConstant, -1760, yp + 70, r=sy), "", uvn, "SpeedY")
        ns = node(mat, unreal.MaterialExpressionTextureSample, -1420, yp, texture=tex["water_n"])
        ns.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        connect(uvn, "", ns, "UVs")
        # Rotate the sampled tangent-space XY slope back by -Angle into world XY so each wave octave
        # perturbs the surface along its own rotated wave crests, then weight by octave amplitude.
        ns_xy = node(mat, unreal.MaterialExpressionComponentMask, -1260, yp, r=True, g=True, b=False, a=False)
        connect(ns, "RGB", ns_xy, "Input")
        ns_w = node(mat, unreal.MaterialExpressionMultiply, -1120, yp, const_b=wt)
        connect(ns_xy, "", ns_w, "A")
        weighted_xy.append(ns_w)
    nadd0 = node(mat, unreal.MaterialExpressionAdd, -1020, -40)
    connect(weighted_xy[0], "", nadd0, "A")
    connect(weighted_xy[1], "", nadd0, "B")
    nxy = node(mat, unreal.MaterialExpressionAdd, -940, 40)
    connect(nadd0, "", nxy, "A")
    connect(weighted_xy[2], "", nxy, "B")
    # T_Water_N is a gentle FFT wave map (slope std ~0.014); 2.2 across 3 octaves gives crisp ~7-11 deg facets.
    nstr = node(mat, unreal.MaterialExpressionScalarParameter, -950, 150, parameter_name="RippleStrength", default_value=3.2)
    nmul = node(mat, unreal.MaterialExpressionMultiply, -800, 0)
    connect(nxy, "", nmul, "A")
    connect(nstr, "", nmul, "B")
    none = node(mat, unreal.MaterialExpressionConstant, -800, 150, r=1.0)
    nfinal = node(mat, unreal.MaterialExpressionAppendVector, -650, 0)
    connect(nmul, "", nfinal, "A")
    connect(none, "", nfinal, "B")
    nnorm = node(mat, unreal.MaterialExpressionNormalize, -500, 0)
    connect(nfinal, "", nnorm, "VectorInput")
    connect_prop(nnorm, "", unreal.MaterialProperty.MP_NORMAL)

    # --- ripple magnitude, 0..1: |dx| + |dy| of the perturbation. Drives roughness break-up and the
    # extra refraction bend on wave crests. The plane is flat, horizontal and unrotated, so its
    # tangent basis is world-aligned and the tangent-space normal above doubles as the world normal
    # for the vector maths below.
    rabs = node(mat, unreal.MaterialExpressionAbs, -500, 300)
    connect(nmul, "", rabs, "Input")
    rmx = node(mat, unreal.MaterialExpressionComponentMask, -350, 260, r=True, g=False, b=False, a=False)
    rmy = node(mat, unreal.MaterialExpressionComponentMask, -350, 360, r=False, g=True, b=False, a=False)
    connect(rabs, "", rmx, "Input")
    connect(rabs, "", rmy, "Input")
    rsum = node(mat, unreal.MaterialExpressionAdd, -200, 300)
    connect(rmx, "", rsum, "A")
    connect(rmy, "", rsum, "B")
    rgain = node(mat, unreal.MaterialExpressionMultiply, -60, 300, const_b=2.5)
    connect(rsum, "", rgain, "A")
    rmag = node(mat, unreal.MaterialExpressionSaturate, 80, 300)
    connect(rgain, "", rmag, "Input")

    # ----------------------------------------------------------------- view falloff (the whole trick)
    # c = |dot(V, N)| = sin(elevation of the eye above the local wave facet). abs() rather than
    # saturate() so the back face works from the same node: UE flips the shading normal there, but
    # this maths uses our own unflipped world normal.
    camv = node(mat, unreal.MaterialExpressionCameraVectorWS, -650, 750)
    dotvn = node(mat, unreal.MaterialExpressionDotProduct, -500, 780)
    connect(camv, "", dotvn, "A")
    connect(nnorm, "", dotvn, "B")
    cabs = node(mat, unreal.MaterialExpressionAbs, -360, 780)
    connect(dotvn, "", cabs, "Input")
    cview = node(mat, unreal.MaterialExpressionSaturate, -230, 780)
    connect(cabs, "", cview, "Input")
    vfall = node(mat, unreal.MaterialExpressionScalarParameter, -230, 900, parameter_name="ViewFalloff", default_value=1.2)
    vcurve = node(mat, unreal.MaterialExpressionPower, -90, 800, const_exponent=1.2)
    connect(cview, "", vcurve, "Base")
    connect(vfall, "", vcurve, "Exp")
    graze = node(mat, unreal.MaterialExpressionOneMinus, 60, 800)
    connect(vcurve, "", graze, "Input")

    # ----------------------------------------------------------------- reflection vector
    # R = reflect(-V, N) = N*2(V.N) - V
    dot2 = node(mat, unreal.MaterialExpressionMultiply, -360, 660, const_b=2.0)
    connect(dotvn, "", dot2, "A")
    nscl = node(mat, unreal.MaterialExpressionMultiply, -200, 640)
    connect(nnorm, "", nscl, "A")
    connect(dot2, "", nscl, "B")
    refl = node(mat, unreal.MaterialExpressionSubtract, -50, 620)
    connect(nscl, "", refl, "A")
    connect(camv, "", refl, "B")

    # --- sky gradient: R.z 0 (horizon, pale) -> 1 (zenith, deep), gated by the reflection weight
    rz = node(mat, unreal.MaterialExpressionComponentMask, 100, 620, r=False, g=False, b=True, a=False)
    connect(refl, "", rz, "Input")
    rzs = node(mat, unreal.MaterialExpressionSaturate, 240, 620)
    connect(rz, "", rzs, "Input")
    skycurve = node(mat, unreal.MaterialExpressionPower, 380, 620, const_exponent=0.55)
    connect(rzs, "", skycurve, "Base")
    skyh = node(mat, unreal.MaterialExpressionVectorParameter, 240, 1080, parameter_name="SkyHorizonColor",
                default_value=unreal.LinearColor(0.58, 0.74, 0.90, 1))
    skyz = node(mat, unreal.MaterialExpressionVectorParameter, 240, 1200, parameter_name="SkyZenithColor",
                default_value=unreal.LinearColor(0.13, 0.30, 0.66, 1))
    skylerp = node(mat, unreal.MaterialExpressionLinearInterpolate, 520, 1080)
    connect(skyh, "", skylerp, "A")
    connect(skyz, "", skylerp, "B")
    connect(skycurve, "", skylerp, "Alpha")
    skystr = node(mat, unreal.MaterialExpressionScalarParameter, 520, 1230, parameter_name="SkyStrength", default_value=1.6)
    skymul = node(mat, unreal.MaterialExpressionMultiply, 660, 1100)
    connect(skylerp, "", skymul, "A")
    connect(skystr, "", skymul, "B")

    # --- sun glitter: pow(saturate(dot(R, SunDir)), GlitterSharpness) * GlitterStrength * SunColor.
    # SunDir points *at* the sun: -forward of the level's DirectionalLight (pitch -48, yaw 35), so
    # the glitter path only appears when the camera looks up-sun (yaw ~215 deg here).
    water_q = mpc_param(mat, quality_mpc, "WaterQuality", 1100, 1340, 1.0)
    sundir = node(mat, unreal.MaterialExpressionVectorParameter, 240, 1400, parameter_name="SunDir",
                  default_value=unreal.LinearColor(-0.548, -0.384, 0.743, 1))
    sundir3 = node(mat, unreal.MaterialExpressionComponentMask, 400, 1400, r=True, g=True, b=True, a=False)
    connect(sundir, "", sundir3, "Input")
    gsharp = node(mat, unreal.MaterialExpressionScalarParameter, 680, 1520, parameter_name="GlitterSharpness", default_value=380.0)
    gstr = node(mat, unreal.MaterialExpressionScalarParameter, 820, 1540, parameter_name="GlitterStrength", default_value=3.8)
    suncol = node(mat, unreal.MaterialExpressionVectorParameter, 1100, 1580, parameter_name="SunColor",
                  default_value=unreal.LinearColor(1.0, 0.96, 0.88, 1))
    suncol3 = node(mat, unreal.MaterialExpressionComponentMask, 1180, 1580, r=True, g=True, b=True, a=False)
    connect(suncol, "", suncol3, "Input")
    gcol_desk = custom_node(mat, 1240, 1470, _WATER_GLITTER_HLSL,
                            ["WaterQuality", "Refl", "SunDir", "GlitterSharpness", "GlitterStrength", "Graze", "SunColor"],
                            "CMOT_FLOAT3", "WaterGlitter")
    connect(water_q, "", gcol_desk, "WaterQuality")
    connect(refl, "", gcol_desk, "Refl")
    connect(sundir3, "", gcol_desk, "SunDir")
    connect(gsharp, "", gcol_desk, "GlitterSharpness")
    connect(gstr, "", gcol_desk, "GlitterStrength")
    connect(graze, "", gcol_desk, "Graze")
    connect(suncol3, "", gcol_desk, "SunColor")
    gcol_mob = custom_node(mat, 1240, 1580, _WATER_GLITTER_MOBILE_HLSL,
                           ["Refl", "SunDir", "GlitterSharpness", "GlitterStrength", "Graze", "SunColor"],
                           "CMOT_FLOAT3", "WaterGlitterMobile")
    connect(refl, "", gcol_mob, "Refl")
    connect(sundir3, "", gcol_mob, "SunDir")
    connect(gsharp, "", gcol_mob, "GlitterSharpness")
    connect(gstr, "", gcol_mob, "GlitterStrength")
    connect(graze, "", gcol_mob, "Graze")
    connect(suncol3, "", gcol_mob, "SunColor")
    gcol = mobile_switch(mat, 1340, 1490, gcol_desk, gcol_mob, "M_Water front glitter")

    # ----------------------------------------------------------------- front face, desktop: fresnel + clarity
    # Reflection and transmission from the physics (see _WATER_*_HLSL): Schlick fresnel of the rippled
    # facet for how much sky comes back, and Beer-Lambert over the water behind the plane for how much
    # floor gets through. Seen from the deck (20-40 deg down, F ~0.02-0.15) the tiles, lane lines and
    # court read through the surface and dim into WaterColor with distance; at a swimmer's grazing
    # angle F climbs to 0.6-0.9 and the far water is sky, as it should be.
    f0 = node(mat, unreal.MaterialExpressionScalarParameter, 1240, 1000, parameter_name="FresnelF0", default_value=0.02)
    fres = custom_node(mat, 1400, 1000, _WATER_FRESNEL_HLSL, ["C", "F0"], "CMOT_FLOAT1", "WaterFresnel")
    connect(cview, "", fres, "C")
    connect(f0, "", fres, "F0")
    sdepth = node(mat, unreal.MaterialExpressionSceneDepth, 1240, 1100)
    pdepth = node(mat, unreal.MaterialExpressionPixelDepth, 1240, 1180)
    clarity = node(mat, unreal.MaterialExpressionScalarParameter, 1240, 1260, parameter_name="ClarityDistance", default_value=1800.0)
    mdepth = node(mat, unreal.MaterialExpressionScalarParameter, 1240, 1340, parameter_name="MobileWaterDepth", default_value=290.0)
    # Desktop branches at runtime on MPC_Quality.WaterQuality: Full reads SceneDepth, Simple uses
    # the analytic phone depth path (same Schlick Fresnel + Beer-Lambert blend, no pale sheet).
    trans = custom_node(mat, 1400, 1120, _WATER_DESKTOP_TRANSMIT_HLSL,
                        ["WaterQuality", "SceneZ", "PixelZ", "C", "Depth", "Clarity"],
                        "CMOT_FLOAT1", "WaterTransmittance")
    connect(water_q, "", trans, "WaterQuality")
    connect(sdepth, "", trans, "SceneZ")
    connect(pdepth, "", trans, "PixelZ")
    connect(cview, "", trans, "C")
    connect(mdepth, "", trans, "Depth")
    connect(clarity, "", trans, "Clarity")
    # ES3.1 always uses analytic pool-depth transmittance (0 extra texture reads, no SceneDepth resolve).
    mtrans = custom_node(mat, 1400, 1220, _WATER_MOBILE_TRANSMIT_HLSL, ["C", "Depth", "Clarity"], "CMOT_FLOAT1", "WaterMobileTransmittance")
    connect(cview, "", mtrans, "C")
    connect(mdepth, "", mtrans, "Depth")
    connect(clarity, "", mtrans, "Clarity")
    front_trans = mobile_switch(mat, 1480, 1140, trans, mtrans, "M_Water front transmittance")

    fopac = custom_node(mat, 1560, 1060, _WATER_OPACITY_HLSL, ["F", "T"], "CMOT_FLOAT1", "WaterOpacity")
    connect(fres, "", fopac, "F")
    connect(front_trans, "", fopac, "T")
    femis = custom_node(mat, 1720, 1150, _WATER_EMISSIVE_HLSL, ["Sky", "Glitter", "F", "A"], "CMOT_FLOAT3", "WaterReflection")
    connect(skymul, "", femis, "Sky")
    connect(gcol, "", femis, "Glitter")
    connect(fres, "", femis, "F")
    connect(fopac, "", femis, "A")
    wcol = node(mat, unreal.MaterialExpressionVectorParameter, 1400, 1300, parameter_name="WaterColor",
                default_value=unreal.LinearColor(0.02, 0.30, 0.44, 1))
    fbase = custom_node(mat, 1720, 1300, _WATER_BASE_HLSL, ["Water", "F", "T", "A"], "CMOT_FLOAT3", "WaterBody")
    connect(wcol, "", fbase, "Water")
    connect(fres, "", fbase, "F")
    connect(front_trans, "", fbase, "T")
    connect(fopac, "", fbase, "A")

    emis_front = femis

    # ----------------------------------------------------------------- back face: TIR + Snell window
    # From below, light from the whole sky is squeezed into a cone of half-angle 48.6 deg (the
    # critical angle): inside it you look OUT through the surface, outside it the surface is a
    # total-internal-reflection mirror. c is cos(angle from the local wave normal), so the window is
    # c > cos(48.6) = 0.66 - a hard rim that the ripple normal wobbles, which is what makes the
    # window read as a shimmering disc instead of a vague bright patch. Inside the rim a little
    # SnellColor lifts the (see-through) sky; outside it the TIR colour takes over.
    # Large-swell-only normal from octave 0 (4.30 m swell, 0 extra texture reads): drives Snell's
    # window edge and the TIR floor mirror so the rim undulates softly on large waves and mirrored
    # lane lines sway as broad bands instead of ragged capillary cut-outs or scribbled specks.
    uswell_str = node(mat, unreal.MaterialExpressionScalarParameter, 260, 1640, parameter_name="UnderSwellStrength", default_value=4.0)
    uswell_mul = node(mat, unreal.MaterialExpressionMultiply, 360, 1640)
    connect(weighted_xy[0], "", uswell_mul, "A")
    connect(uswell_str, "", uswell_mul, "B")
    uswell_app = node(mat, unreal.MaterialExpressionAppendVector, 440, 1640)
    connect(uswell_mul, "", uswell_app, "A")
    connect(none, "", uswell_app, "B")
    nnorm_swell = node(mat, unreal.MaterialExpressionNormalize, 510, 1640)
    connect(uswell_app, "", nnorm_swell, "VectorInput")
    dotvn_u = node(mat, unreal.MaterialExpressionDotProduct, 360, 1740)
    connect(camv, "", dotvn_u, "A")
    connect(nnorm_swell, "", dotvn_u, "B")
    cabs_u = node(mat, unreal.MaterialExpressionAbs, 440, 1740)
    connect(dotvn_u, "", cabs_u, "Input")
    cview_u = node(mat, unreal.MaterialExpressionSaturate, 510, 1740)
    connect(cabs_u, "", cview_u, "Input")

    # cos(48.6 deg) = 0.661; 0.64 with 0.095 smoothstep softness gives a ~50 deg window with a
    # softly blended, large-wave-undulating rim rather than a ragged high-frequency cut-out.
    snelle = node(mat, unreal.MaterialExpressionScalarParameter, 540, 1640, parameter_name="SnellEdge", default_value=0.64)
    snells = node(mat, unreal.MaterialExpressionScalarParameter, 540, 1740, parameter_name="SnellEdgeSoftness", default_value=0.12)
    wmask = custom_node(mat, 720, 1680, "return smoothstep(Edge - Soft * 0.5, Edge + Soft * 0.5, C);",
                        ["C", "Edge", "Soft"], "CMOT_FLOAT1", "SnellWindowMask")
    connect(cview_u, "", wmask, "C")
    connect(snelle, "", wmask, "Edge")
    connect(snells, "", wmask, "Soft")
    # Low SnellPower (0.30) keeps the window bright all the way to its rim instead of darkening near 48.6 deg.
    snellp = node(mat, unreal.MaterialExpressionScalarParameter, 680, 1800, parameter_name="SnellPower", default_value=0.30)
    wshape = node(mat, unreal.MaterialExpressionPower, 820, 1780, const_exponent=0.30)
    connect(cview_u, "", wshape, "Base")
    connect(snellp, "", wshape, "Exp")
    window = node(mat, unreal.MaterialExpressionMultiply, 960, 1740)
    connect(wmask, "", window, "A")
    connect(wshape, "", window, "B")
    notwin = node(mat, unreal.MaterialExpressionOneMinus, 960, 1860)
    connect(wmask, "", notwin, "Input")
    # Analytical wavy TIR mirror of the pool floor and lane lines (0 extra texture reads): uses the
    # smooth large-swell normal + fwidth-softened lane bands, kept clearly darker than Snell's window
    # (inside/outside brightness >= 1.3x on both desktop and ES3.1 across all venues).
    tirfloorc = node(mat, unreal.MaterialExpressionVectorParameter, 820, 1930, parameter_name="TirFloorColor",
                     default_value=unreal.LinearColor(0.14, 0.34, 0.42, 1))
    tirlanec = node(mat, unreal.MaterialExpressionVectorParameter, 820, 2030, parameter_name="TirLaneColor",
                    default_value=unreal.LinearColor(0.015, 0.065, 0.15, 1))
    tirdeepc = node(mat, unreal.MaterialExpressionVectorParameter, 820, 2130, parameter_name="TirDeepColor",
                    default_value=unreal.LinearColor(0.025, 0.125, 0.195, 1))
    tirstr = node(mat, unreal.MaterialExpressionScalarParameter, 980, 1980, parameter_name="TirStrength", default_value=0.58)
    tirfade = node(mat, unreal.MaterialExpressionScalarParameter, 980, 2060, parameter_name="TirMirrorFade", default_value=1600.0)
    tirfz = node(mat, unreal.MaterialExpressionScalarParameter, 980, 2140, parameter_name="TirFloorZ", default_value=-300.0)
    tirrip = node(mat, unreal.MaterialExpressionScalarParameter, 980, 2220, parameter_name="TirRippleScale", default_value=0.45)
    tir_pbounds = mpc_vec_param(mat, pool_bounds_mpc, "PoolBounds", 820, 2240, (0.0, 0.0, POOL_L, POOL_W))
    tir_cbounds = mpc_vec_param(mat, pool_bounds_mpc, "CourtBounds", 820, 2340, (COURT_X0, 500.0, COURT_X1, 2000.0))
    tir_lanes = mpc_vec_param(mat, pool_bounds_mpc, "LaneParams", 820, 2440, (250.0, 0.0, 10.0, 0.0))
    tirmir = custom_node(mat, 1160, 1980, _WATER_TIR_MIRROR_HLSL,
                         ["WPos", "CamV", "Norm", "FloorZ", "FadeDist", "TirStrength", "TirRippleScale",
                          "FloorColor", "LaneColor", "DeepColor", "PoolBounds", "CourtBounds", "LaneParams"],
                         "CMOT_FLOAT3", "WaterTirMirror")
    connect(wpos, "", tirmir, "WPos")
    connect(camv, "", tirmir, "CamV")
    connect(nnorm_swell, "", tirmir, "Norm")
    connect(tirfz, "", tirmir, "FloorZ")
    connect(tirfade, "", tirmir, "FadeDist")
    connect(tirstr, "", tirmir, "TirStrength")
    connect(tirrip, "", tirmir, "TirRippleScale")
    connect(tirfloorc, "", tirmir, "FloorColor")
    connect(tirlanec, "", tirmir, "LaneColor")
    connect(tirdeepc, "", tirmir, "DeepColor")
    connect(tir_pbounds, "", tirmir, "PoolBounds")
    connect(tir_cbounds, "", tirmir, "CourtBounds")
    connect(tir_lanes, "", tirmir, "LaneParams")
    tirt = node(mat, unreal.MaterialExpressionMultiply, 1330, 1950)
    connect(tirmir, "", tirt, "A")
    connect(notwin, "", tirt, "B")
    # In BLEND_Translucent, Emissive is weighted by Opacity (UnderOpacityUp = 0.20 inside the window
    # vs UnderOpacityGrazing = 0.99 outside), so SnellStrength = 4.6 lifts the overhead sky window
    # cleanly above the TIR mirror on both desktop and ES3.1 without burning out the sun patch.
    snellcol = node(mat, unreal.MaterialExpressionVectorParameter, 980, 1600, parameter_name="SnellColor",
                    default_value=unreal.LinearColor(0.76, 0.92, 1.0, 1))
    snellstr = node(mat, unreal.MaterialExpressionScalarParameter, 980, 1820, parameter_name="SnellStrength", default_value=4.6)
    snellm = node(mat, unreal.MaterialExpressionMultiply, 1120, 1700)
    connect(window, "", snellm, "A")
    connect(snellcol, "", snellm, "B")
    snellt = node(mat, unreal.MaterialExpressionMultiply, 1260, 1700)
    connect(snellm, "", snellt, "A")
    connect(snellstr, "", snellt, "B")
    # the sun seen from under water: a hot, ripple-shaken blob along SunDirWater (the sun direction
    # refracted into the water, pointing up at it). D = -CameraVector is the view ray; the ripple
    # slope (N - up) jiggles it so the blob breaks into sparkles as the surface moves.
    sunw = node(mat, unreal.MaterialExpressionVectorParameter, 540, 2200, parameter_name="SunDirWater",
                default_value=unreal.LinearColor(-0.411, -0.288, 0.865, 1))
    sunw3 = node(mat, unreal.MaterialExpressionComponentMask, 680, 2200, r=True, g=True, b=True, a=False)
    connect(sunw, "", sunw3, "Input")
    sunwn = node(mat, unreal.MaterialExpressionNormalize, 800, 2200)
    connect(sunw3, "", sunwn, "VectorInput")
    viewd = node(mat, unreal.MaterialExpressionMultiply, 540, 2320, const_b=-1.0)
    connect(camv, "", viewd, "A")
    upv = node(mat, unreal.MaterialExpressionConstant3Vector, 540, 2440, constant=unreal.LinearColor(0, 0, 1, 1))
    slope = node(mat, unreal.MaterialExpressionSubtract, 680, 2420)
    connect(nnorm, "", slope, "A")
    connect(upv, "", slope, "B")
    wob = node(mat, unreal.MaterialExpressionScalarParameter, 680, 2540, parameter_name="SunUnderWobble", default_value=1.5)
    slopew = node(mat, unreal.MaterialExpressionMultiply, 800, 2440)
    connect(slope, "", slopew, "A")
    connect(wob, "", slopew, "B")
    dpert = node(mat, unreal.MaterialExpressionAdd, 920, 2340)
    connect(viewd, "", dpert, "A")
    connect(slopew, "", dpert, "B")
    dpn = node(mat, unreal.MaterialExpressionNormalize, 1040, 2340)
    connect(dpert, "", dpn, "VectorInput")
    sdu = node(mat, unreal.MaterialExpressionDotProduct, 1160, 2260)
    connect(dpn, "", sdu, "A")
    connect(sunwn, "", sdu, "B")
    sdus = node(mat, unreal.MaterialExpressionSaturate, 1280, 2260)
    connect(sdu, "", sdus, "Input")
    sush = node(mat, unreal.MaterialExpressionScalarParameter, 1280, 2380, parameter_name="SunUnderSharpness", default_value=180.0)
    supow = node(mat, unreal.MaterialExpressionPower, 1400, 2260, const_exponent=180.0)
    connect(sdus, "", supow, "Base")
    connect(sush, "", supow, "Exp")
    sustr = node(mat, unreal.MaterialExpressionScalarParameter, 1400, 2380, parameter_name="SunUnderStrength", default_value=5.2)
    sum1 = node(mat, unreal.MaterialExpressionMultiply, 1520, 2260)
    connect(supow, "", sum1, "A")
    connect(sustr, "", sum1, "B")
    suncol_u = node(mat, unreal.MaterialExpressionMultiply, 1640, 2260)
    connect(sum1, "", suncol_u, "A")
    connect(suncol, "", suncol_u, "B")
    emis_back0 = node(mat, unreal.MaterialExpressionAdd, 1400, 1820)
    connect(tirt, "", emis_back0, "A")
    connect(snellt, "", emis_back0, "B")
    emis_back = node(mat, unreal.MaterialExpressionAdd, 1540, 1900)
    connect(emis_back0, "", emis_back, "A")
    connect(suncol_u, "", emis_back, "B")

    # --- back-face mask: TwoSidedSign is +1 on the front, -1 on the back
    tss = node(mat, unreal.MaterialExpressionTwoSidedSign, 1240, 450)
    tssneg = node(mat, unreal.MaterialExpressionMultiply, 1380, 450, const_b=-1.0)
    connect(tss, "", tssneg, "A")
    backmask = node(mat, unreal.MaterialExpressionSaturate, 1520, 450)
    connect(tssneg, "", backmask, "Input")

    emis = node(mat, unreal.MaterialExpressionLinearInterpolate, 1700, 1500)
    connect(emis_front, "", emis, "A")
    connect(emis_back, "", emis, "B")
    connect(backmask, "", emis, "Alpha")
    connect_prop(emis, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    # ----------------------------------------------------------------- base colour
    underbase = node(mat, unreal.MaterialExpressionVectorParameter, -60, -280, parameter_name="UnderBaseColor",
                     default_value=unreal.LinearColor(0.06, 0.16, 0.20, 1))
    basefront = fbase
    basefinal = node(mat, unreal.MaterialExpressionLinearInterpolate, 180, -400)
    connect(basefront, "", basefinal, "A")
    connect(underbase, "", basefinal, "B")
    connect(backmask, "", basefinal, "Alpha")
    connect_prop(basefinal, "", unreal.MaterialProperty.MP_BASE_COLOR)

    # ----------------------------------------------------------------- opacity
    # Both desktop (SceneDepth) and ES3.1 (analytic MobileWaterDepth) share the Fresnel/clarity front opacity.
    opfront = fopac

    uopu = node(mat, unreal.MaterialExpressionScalarParameter, 1700, 600, parameter_name="UnderOpacityUp", default_value=0.20)
    uopg = node(mat, unreal.MaterialExpressionScalarParameter, 1700, 700, parameter_name="UnderOpacityGrazing", default_value=0.99)
    # see-through (UnderOpacityUp) inside the Snell window, mirror (UnderOpacityGrazing) outside it
    opback = node(mat, unreal.MaterialExpressionLinearInterpolate, 1860, 650)
    connect(uopg, "", opback, "A")
    connect(uopu, "", opback, "B")
    connect(wmask, "", opback, "Alpha")

    opac = node(mat, unreal.MaterialExpressionLinearInterpolate, 2140, 300)
    connect(opfront, "", opac, "A")
    connect(opback, "", opac, "B")
    connect(backmask, "", opac, "Alpha")
    connect_prop(opac, "", unreal.MaterialProperty.MP_OPACITY)

    # ----------------------------------------------------------------- roughness / specular / IOR
    rbase = node(mat, unreal.MaterialExpressionScalarParameter, 240, 300, parameter_name="RoughnessBase", default_value=0.02)
    rvar = node(mat, unreal.MaterialExpressionScalarParameter, 240, 400, parameter_name="RoughnessVariation", default_value=0.06)
    rvm = node(mat, unreal.MaterialExpressionMultiply, 400, 340)
    connect(rmag, "", rvm, "A")
    connect(rvar, "", rvm, "B")
    rough = node(mat, unreal.MaterialExpressionAdd, 540, 300)
    connect(rbase, "", rough, "A")
    connect(rvm, "", rough, "B")
    connect_prop(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    spec = node(mat, unreal.MaterialExpressionConstant, 540, 440, r=1.0)
    connect_prop(spec, "", unreal.MaterialProperty.MP_SPECULAR)

    iorb = node(mat, unreal.MaterialExpressionScalarParameter, 240, 480, parameter_name="IOR", default_value=1.33)
    rdist = node(mat, unreal.MaterialExpressionScalarParameter, 240, 560, parameter_name="RefractionDistortion", default_value=0.32)
    rdm = node(mat, unreal.MaterialExpressionMultiply, 400, 520)
    connect(rmag, "", rdm, "A")
    connect(rdist, "", rdm, "B")
    ior0 = node(mat, unreal.MaterialExpressionAdd, 540, 500)
    connect(iorb, "", ior0, "A")
    connect(rdm, "", ior0, "B")
    # Screen-space refraction is a UV offset, not a ray bend: at the full 1.33 the floor seen from the
    # deck tore into sawtooth fragments along every lane line. From above only AboveRefractionScale
    # of the bend is kept (1 + 0.33 x 0.2 ~ 1.07, still a clear wobble); from below the Snell-window
    # view keeps all of it.
    iorm1 = node(mat, unreal.MaterialExpressionSubtract, 680, 500, const_b=1.0)
    connect(ior0, "", iorm1, "A")
    # Above: 0.11 keeps lane lines gently wavy and unbroken from 6-15 m straight above.
    # Below: gate refraction by Snell's window mask (wmask) so the opaque TIR mirror outside the
    # window has zero screen-space refraction (eliminates ES3.1 sub-waterline grazing banding).
    arscale = node(mat, unreal.MaterialExpressionScalarParameter, 540, 620, parameter_name="AboveRefractionScale", default_value=0.11)
    arlerp = node(mat, unreal.MaterialExpressionLinearInterpolate, 680, 620)
    connect(arscale, "", arlerp, "A")
    connect(wmask, "", arlerp, "B")
    connect(backmask, "", arlerp, "Alpha")
    iors = node(mat, unreal.MaterialExpressionMultiply, 820, 540)
    connect(iorm1, "", iors, "A")
    connect(arlerp, "", iors, "B")
    ior = node(mat, unreal.MaterialExpressionAdd, 960, 520, const_b=1.0)
    connect(iors, "", ior, "A")
    try:
        connect_prop(ior, "", unreal.MaterialProperty.MP_REFRACTION)
    except Exception as e:
        warn("refraction pin: %r" % e)
    finish(mat, instanced=False)
    return mat


def build_sky_material():
    """M_SkySphere: the sky dome material the mobile renderer needs.

    On desktop, SkyAtmosphere paints the background by itself. The mobile renderer (iOS, Android)
    does not: it needs a mesh whose material has IsSky set, or the whole background renders black
    and the screen says "SkyAtmosphere needs a mesh with an IsSky material on mobile". This is the
    engine's own recipe: unlit, two-sided, emissive = SkyAtmosphereViewLuminance. On desktop the
    dome draws the same atmosphere, so both look alike.
    """
    mat = new_material("M_SkySphere")
    set_props(mat, [("shading_model", unreal.MaterialShadingModel.MSM_UNLIT),
                    ("two_sided", True),
                    ("is_sky", True),
                    ("used_with_static_lighting", False)], "M_SkySphere")
    lum = node(mat, unreal.MaterialExpressionSkyAtmosphereViewLuminance, -400, 0)
    connect_prop(lum, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    MEL.recompile_material(mat)
    return mat


def build_materials(tex):
    stage("materials")
    quality_mpc = build_quality_mpc()
    pool_bounds_mpc = build_pool_bounds_mpc()
    mats = {"quality_mpc": quality_mpc, "pool_bounds_mpc": pool_bounds_mpc}
    for name, fn in [("tile", lambda: build_tile_material(tex)),
                     ("deck", lambda: build_deck_material(tex, pool_bounds_mpc)),
                     ("grass", lambda: build_grass_material(tex)),
                     ("plastic", lambda: build_simple("M_Plastic", (0.8, 0.8, 0.8, 1), 0.45)),
                     ("puck", build_puck_material),
                     ("metal", lambda: build_simple("M_Metal", (0.88, 0.90, 0.92, 1), 0.18, metallic=1.0)),
                     ("courtline", build_courtline_material),
                     ("goal", build_goal_material),
                     ("kerb", lambda: build_simple("M_Kerb", (0.11, 0.13, 0.15, 1), 0.55, metallic=0.05)),
                     ("grate", build_grate_material),
                     ("skin", build_skin_material),
                     ("mask_glass", build_mask_glass_material),
                     ("bubble", build_bubble_material),
                     ("splash_ring", build_splash_ring_material),
                     ("soft_glow", build_soft_glow_material),
                     ("pp", lambda: build_underwater_pp(tex, quality_mpc)),
                     ("caustic_lf", lambda: build_caustic_light_function(tex, pool_bounds_mpc)),
                     ("water", lambda: build_water_material(tex, quality_mpc, pool_bounds_mpc)),
                     ("sky", build_sky_material)]:
        try:
            mats[name] = fn()
        except Exception as e:
            warn("material '%s' failed: %r" % (name, e))
            mats[name] = None
    return mats


# --------------------------------------------------------------------------- 3. level
def spawn(cls, loc=(0, 0, 0), rot=(0, 0, 0), label=None):
    """rot is (pitch, yaw, roll). NB: unreal.Rotator's positional order is (roll, pitch, yaw)."""
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    a = eas.spawn_actor_from_class(cls, unreal.Vector(*loc), unreal.Rotator(roll=rot[2], pitch=rot[0], yaw=rot[1]))
    if a and label:
        a.set_actor_label(label)
    return a


# --------------------------------------------------------------------------- 3b. UWH court
def build_uwh_court(mats):
    """CMAS underwater-hockey playing area, laid out on the pool floor.

    Numbers follow the CMAS International Rules for Underwater Hockey
    (Vol.1 - Tournament Regulations / Playing Area):
      * pitch 21-25 m long x 12-15 m wide (max size used here: 25 x 15 m),
        water depth 2.0-3.65 m (this pool: 2.9 m),
      * goal = 3 m trough centred on each goal line; goal volume is the box
        3000 mm long x 120 mm (trough front-to-back) x 180 mm high, with a
        ramp of the same 180 mm height in front of it (~300 mm total footprint),
      * 3 m solid goal arc and 6 m dashed penalty arc, both centred on the
        midpoint of the goal line, penalty spot on the apex of the 3 m arc,
      * 1 m corner arcs, centre line and centre spot.
    """
    import math
    stage("uwh court")

    COURT_L, COURT_W = 2500.0, 1500.0            # 25 m x 15 m (CMAS maximum)
    CX, CY = POOL_L * 0.5, POOL_W * 0.5          # 2500, 1250 - centred in the pool
    X0, X1 = CX - COURT_L * 0.5, CX + COURT_L * 0.5     # 1250 .. 3750
    Y0, Y1 = CY - COURT_W * 0.5, CY + COURT_W * 0.5     # 500 .. 2000

    LINE_W, LINE_T = 5.0, 1.0                    # 5 cm wide, 1 cm thick tape
    LINE_Z = FLOOR_Z + 0.5                       # line top at -299, clear of the floor
    SPOT_D = 30.0                                # centre / penalty spot diameter

    GOAL_LEN = 300.0                             # 3 m trough
    GOAL_H = 6.0                                 # ~2.35 in low-profile trough lip & back wall
    TROUGH_D = 12.0                              # 120 mm trough, front to back
    RAMP_RUN = 18.0                              # ~18 deg gentle ramp -> ~340 mm footprint
    PLATE_T = 2.0                                # slim stainless steel plate

    GOAL_ARC_R, PEN_ARC_R, CORNER_R = 300.0, 600.0, 100.0

    cube = unreal.load_asset("/Engine/BasicShapes/Cube")
    if cube is None:
        warn("/Engine/BasicShapes/Cube missing; skipping the UWH court")
        return 0
    cyl = unreal.load_asset("/Engine/BasicShapes/Cylinder") or cube
    line_mat = mats.get("courtline") or mats.get("plastic")
    goal_mat = mats.get("goal") or mats.get("metal")
    made = []

    def piece(name, mesh, loc, rot, size, mat, collide):
        a = spawn(unreal.StaticMeshActor, loc, rot, name)
        if a is None:
            warn("UWH: could not spawn " + name)
            return None
        c = a.get_component_by_class(unreal.StaticMeshComponent)
        c.set_mobility(unreal.ComponentMobility.STATIC)
        c.set_static_mesh(mesh)
        a.set_actor_scale3d(unreal.Vector(size[0] / 100.0, size[1] / 100.0, size[2] / 100.0))
        if mat:
            c.set_material(0, mat)
        if not collide:
            try:
                c.set_collision_profile_name("NoCollision")
            except Exception as e:
                warn("UWH: collision profile on %s: %r" % (name, e))
        a.set_folder_path("UWH")
        made.append(a)
        return a

    def line(name, lx, ly, length, yaw):
        piece(name, cube, (lx, ly, LINE_Z), (0, yaw, 0), (length, LINE_W, LINE_T), line_mat, False)

    def spot(name, sx, sy):
        piece(name, cyl, (sx, sy, LINE_Z), (0, 0, 0), (SPOT_D, SPOT_D, LINE_T), line_mat, False)

    def arc(name, ax, ay, r, a0, a1, segments, dashed=False):
        step = (a1 - a0) / float(segments)
        chord = 2.0 * r * math.sin(math.radians(abs(step)) * 0.5) + LINE_W
        for i in range(segments):
            if dashed and i % 2:
                continue
            th = math.radians(a0 + step * (i + 0.5))
            line("%s_%02d" % (name, i), ax + r * math.cos(th), ay + r * math.sin(th),
                 chord, math.degrees(th) + 90.0)

    # --- boundary, centre line and centre spot
    line("UWH_Line_S", CX, Y0, COURT_L, 0.0)
    line("UWH_Line_N", CX, Y1, COURT_L, 0.0)
    line("UWH_Line_W", X0, CY, COURT_W, 90.0)
    line("UWH_Line_E", X1, CY, COURT_W, 90.0)
    line("UWH_Line_Centre", CX, CY, COURT_W, 90.0)
    spot("UWH_Spot_Centre", CX, CY)

    # --- goal (3 m, solid) and penalty (6 m, dashed) arcs off each goal line
    for tag, gx, base, inward in (("W", X0, 0.0, 1.0), ("E", X1, 180.0, -1.0)):
        arc("UWH_Arc3m_" + tag, gx, CY, GOAL_ARC_R, base - 90.0, base + 90.0, 12)
        arc("UWH_Arc6m_" + tag, gx, CY, PEN_ARC_R, base - 90.0, base + 90.0, 18, dashed=True)
        spot("UWH_Spot_Penalty_" + tag, gx + inward * GOAL_ARC_R, CY)

    # --- 1 m corner arcs
    for tag, ax, ay, a0 in (("SW", X0, Y0, 0.0), ("NW", X0, Y1, -90.0),
                            ("SE", X1, Y0, 90.0), ("NE", X1, Y1, 180.0)):
        arc("UWH_Corner_" + tag, ax, ay, CORNER_R, a0, a0 + 90.0, 4)

    # --- the two goals: ramp up from the goal line, drop into the trough, back plate
    ramp_ang = math.degrees(math.atan2(GOAL_H, RAMP_RUN))       # 45 deg
    ramp_len = math.hypot(GOAL_H, RAMP_RUN)
    for tag, gx, s in (("West", X0, -1.0), ("East", X1, 1.0)):   # s = outward (away from centre)
        yaw = 0.0 if s > 0 else 180.0
        nx = -s * math.sin(math.radians(ramp_ang))               # ramp surface normal
        nz = math.cos(math.radians(ramp_ang))
        piece("UWH_Goal_%s_Ramp" % tag, cube,
              (gx + s * RAMP_RUN * 0.5 - nx * PLATE_T * 0.5, CY,
               FLOOR_Z + GOAL_H * 0.5 - nz * PLATE_T * 0.5),
              (ramp_ang, yaw, 0.0), (ramp_len, GOAL_LEN, PLATE_T), goal_mat, True)
        piece("UWH_Goal_%s_Lip" % tag, cube,
              (gx + s * (RAMP_RUN + PLATE_T * 0.5), CY, FLOOR_Z + GOAL_H * 0.5),
              (0.0, 0.0, 0.0), (PLATE_T, GOAL_LEN, GOAL_H), goal_mat, True)
        piece("UWH_Goal_%s_Trough" % tag, cube,
              (gx + s * (RAMP_RUN + PLATE_T + TROUGH_D * 0.5), CY, FLOOR_Z + PLATE_T * 0.5),
              (0.0, 0.0, 0.0), (TROUGH_D, GOAL_LEN, PLATE_T), goal_mat, True)
        piece("UWH_Goal_%s_Back" % tag, cube,
              (gx + s * (RAMP_RUN + PLATE_T + TROUGH_D + PLATE_T * 0.5), CY, FLOOR_Z + GOAL_H * 0.5),
              (0.0, 0.0, 0.0), (PLATE_T, GOAL_LEN, GOAL_H), goal_mat, True)
        for side, sy in (("L", -1.0), ("R", 1.0)):
            piece("UWH_Goal_%s_End%s" % (tag, side), cube,
                  (gx + s * (RAMP_RUN + PLATE_T + TROUGH_D * 0.5), CY + sy * (GOAL_LEN + PLATE_T) * 0.5,
                   FLOOR_Z + GOAL_H * 0.5),
                  (0.0, 0.0, 0.0), (TROUGH_D + PLATE_T * 2.0, PLATE_T, GOAL_H), goal_mat, True)

    # --- kerb barrier round the pitch. CMAS bounds the pitch on the sides by the pool walls OR a
    # barrier; this pool is 25 m wide, so a 40 cm kerb (BlockAll) runs along the two side lines and
    # across both ends just behind the goal troughs (the trough back plate sits at X0 - 36 / X1 + 36;
    # the kerb inner face is at 1214 / 3786). Swimmers on the bottom collide with it and have to
    # rise to cross; the puck is clamped to the same box by ASnorkelerGameMode::ArenaBounds.
    KERB_H, KERB_T = 40.0, 8.0
    kerb_mat = mats.get("kerb") or goal_mat
    KX0, KX1 = X0 - 36.0, X1 + 36.0                               # 1214 .. 3786 (inner faces)
    for tag, ky in (("South", Y0), ("North", Y1)):
        sgn = -1.0 if tag == "South" else 1.0
        piece("UWH_Kerb_%s" % tag, cube, ((KX0 + KX1) * 0.5, ky + sgn * KERB_T * 0.5, FLOOR_Z + KERB_H * 0.5),
              (0.0, 0.0, 0.0), (KX1 - KX0 + KERB_T * 2.0, KERB_T, KERB_H), kerb_mat, True)
    for tag, kx, sgn in (("West", KX0, -1.0), ("East", KX1, 1.0)):
        piece("UWH_Kerb_%s" % tag, cube, (kx + sgn * KERB_T * 0.5, CY, FLOOR_Z + KERB_H * 0.5),
              (0.0, 0.0, 0.0), (KERB_T, Y1 - Y0, KERB_H), kerb_mat, True)

    # --- scoring volumes inside the two goal troughs (C++ AUwhGoalActor)
    # The goal footprint runs 34.5 cm outward from each goal line (ramp + lip + trough + back
    # plate), so its centre is 17.25 cm outside the line: West 1232.75, East 3767.25.
    # TriggerExtent (17, 150, 12) = that depth, the 3 m width, and ~24 cm up off the floor.
    GOAL_TRIG_INSET = 17.25
    GOAL_TRIG_EXTENT = (17.0, 150.0, 12.0)
    if hasattr(unreal, "UwhGoalActor"):
        for tag, gx, s, team in (("West", X0, -1.0, "WHITE"), ("East", X1, 1.0, "BLACK")):
            g = spawn(unreal.UwhGoalActor,
                      (gx + s * GOAL_TRIG_INSET, CY, FLOOR_Z + GOAL_TRIG_EXTENT[2]),
                      (0, 0, 0), "UWH_GoalTrigger_" + tag)
            if g is None:
                warn("UWH: could not spawn the %s goal trigger" % tag)
                continue
            try:
                g.set_editor_property("trigger_extent", unreal.Vector(*GOAL_TRIG_EXTENT))
            except Exception as e:
                warn("UWH: trigger_extent on %s: %r" % (tag, e))
            try:
                # If UHT ever spells the enum differently, the warning below prints the real names.
                g.set_editor_property("defending_team", getattr(unreal.UwhTeam, team))
            except Exception as e:
                names = [n for n in dir(getattr(unreal, "UwhTeam", object)) if not n.startswith("_")]
                warn("UWH: defending_team on %s: %r (unreal.UwhTeam has %s)" % (tag, e, names))
            g.set_folder_path("UWH")
            made.append(g)
    else:
        warn("unreal.UwhGoalActor not available (C++ not compiled?); skipping the goal triggers")

    log("UWH court: %d actors; court X %.0f..%.0f  Y %.0f..%.0f  goals at X=%.0f / %.0f"
        % (len(made), X0, X1, Y0, Y1, X0, X1))
    return len(made)


def build_level(mats):
    stage("level")
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    full = MAP_PATH + "/" + MAP_NAME
    if EAL.does_asset_exist(full):
        # Reuse the existing map: deleting a map that is (or was) loaded fails silently in-editor and
        # new_level() then leaves the editor on a scratch Untitled world, so nothing gets saved.
        if not les.load_level(full):
            raise RuntimeError("could not load existing level " + full)
        eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        old_actors = [a for a in eas.get_all_level_actors() if a]
        for a in old_actors:
            eas.destroy_actor(a)
        log("cleared %d actors from existing %s" % (len(old_actors), full))
    else:
        if not les.new_level(full):
            raise RuntimeError("could not create level " + full)

    cx, cy = POOL_L * 0.5, POOL_W * 0.5

    # --- sky & light
    sun = spawn(unreal.DirectionalLight, (0, 0, 800), (-48, 35, 0), "Sun")
    lc = sun.get_component_by_class(unreal.DirectionalLightComponent)
    lc.set_editor_property("intensity", 10.0)
    lc.set_editor_property("light_color", unreal.Color(r=255, g=244, b=228, a=255))
    lc.set_editor_property("atmosphere_sun_light", True)
    lc.set_editor_property("cast_volumetric_shadow", True)
    try:
        lc.set_editor_property("light_source_angle", 0.6)
        lc.set_editor_property("dynamic_shadow_cascades", 4)
        lc.set_editor_property("dynamic_shadow_distance_movable_light", 12000.0)
    except Exception:
        pass
    # Pool caustics are focused sunlight: the sun's light function (M_CausticLight) patterns it under
    # the water plane, for every camera, above or below the surface.
    if mats.get("caustic_lf"):
        try:
            lc.set_editor_property("light_function_material", mats["caustic_lf"])
        except Exception as e:
            warn("sun light function: %r" % e)

    spawn(unreal.SkyAtmosphere, (0, 0, 0), label="SkyAtmosphere")
    # Sky dome with the IsSky material (see build_sky_material): without it mobile renders a
    # black background. 1 km across, centred on the pool, well outside the 200 m ground strips.
    if mats.get("sky"):
        dome = spawn(unreal.StaticMeshActor, (cx, cy, 0), label="SkySphere")
        dmc = dome.get_component_by_class(unreal.StaticMeshComponent)
        dmc.set_mobility(unreal.ComponentMobility.MOVABLE)
        dmc.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Sphere"))
        dmc.set_material(0, mats["sky"])
        # The profile, not set_collision_enabled: that alone is not saved with the level, and the sphere's
        # solid default collision then encloses the pool and pins every swimmer in place.
        dmc.set_collision_profile_name("NoCollision")
        set_props(dmc, [("cast_shadow", False), ("affect_distance_field_lighting", False)], "SkySphere")
        dome.set_actor_scale3d(unreal.Vector(1000.0, 1000.0, 1000.0))
    sky = spawn(unreal.SkyLight, (0, 0, 500), label="SkyLight")
    skc = sky.get_component_by_class(unreal.SkyLightComponent)
    skc.set_editor_property("real_time_capture", True)
    skc.set_editor_property("intensity", 1.0)
    spawn(unreal.VolumetricCloud, (0, 0, 0), label="VolumetricCloud")
    fog = spawn(unreal.ExponentialHeightFog, (0, 0, -200), label="HeightFog")
    fc = fog.get_component_by_class(unreal.ExponentialHeightFogComponent)
    fc.set_editor_property("fog_density", 0.009)
    fc.set_editor_property("fog_height_falloff", 0.22)
    fc.set_editor_property("start_distance", 2200.0)
    try:
        fc.set_editor_property("fog_inscattering_luminance", unreal.LinearColor(0.58, 0.72, 0.86, 1.0))
    except Exception:
        pass
    try:
        fc.set_editor_property("volumetric_fog", True)
        fc.set_editor_property("volumetric_fog_scattering_distribution", 0.4)
        fc.set_editor_property("volumetric_fog_extinction_scale", 0.6)
    except Exception:
        pass

    ppv = spawn(unreal.PostProcessVolume, (cx, cy, 0), label="GlobalPostProcess")
    ppv.set_editor_property("unbound", True)
    s = ppv.get_editor_property("settings")
    s.set_editor_property("override_auto_exposure_min_brightness", True)
    s.set_editor_property("auto_exposure_min_brightness", 0.8)
    s.set_editor_property("override_auto_exposure_max_brightness", True)
    s.set_editor_property("auto_exposure_max_brightness", 6.0)
    s.set_editor_property("override_bloom_intensity", True)
    s.set_editor_property("bloom_intensity", 0.35)
    try:
        s.set_editor_property("override_reflection_method", True)
        s.set_editor_property("reflection_method", unreal.ReflectionMethod.LUMEN)
        s.set_editor_property("override_dynamic_global_illumination_method", True)
        s.set_editor_property("dynamic_global_illumination_method", unreal.DynamicGlobalIlluminationMethod.LUMEN)
        s.set_editor_property("override_lumen_reflection_quality", True)
        s.set_editor_property("lumen_reflection_quality", 1.5)
    except Exception as e:
        warn("lumen pp settings: %r" % e)
    ppv.set_editor_property("settings", s)

    # --- ground: grass strips around the deck footprint (a single plane would cover the basin)
    build_near_ground(mats)
    build_horizon_ground(mats)

    # --- the pool itself
    pool = spawn(unreal.OlympicPoolActor, (0, 0, 0), label="OlympicPool")
    for prop, key in [("tile_material", "tile"), ("deck_material", "deck"), ("plastic_material", "plastic"),
                      ("metal_material", "metal"), ("grate_material", "grate")]:
        if mats.get(key):
            pool.set_editor_property(prop, mats[key])
    # No lane ropes over the underwater-hockey court (X 1250..3750): a real UWH pitch has them
    # pulled. The properties only exist once the C++ has been rebuilt, hence the try/except.
    for prop, value in (("lane_rope_gap_min_x", COURT_X0), ("lane_rope_gap_max_x", COURT_X1)):
        try:
            pool.set_editor_property(prop, value)
        except Exception as e:
            warn("%s: %r (rebuild the C++ with setup.bat)" % (prop, e))
    try:
        pool.rebuild()
    except Exception as e:
        warn("pool.rebuild(): %r" % e)

    # --- underwater-hockey puck, resting on the floor at mid-pool
    if hasattr(unreal, "PuckActor"):
        puck = spawn(unreal.PuckActor, (cx, cy, FLOOR_Z + 1.5), label="Puck")
        if puck and mats.get("puck"):
            try:
                puck.set_editor_property("puck_material", mats["puck"])
            except Exception as e:
                warn("puck material: %r" % e)
    else:
        warn("unreal.PuckActor not available (C++ not compiled?); skipping the puck")

    # --- CMAS underwater-hockey court on the pool floor
    try:
        build_uwh_court(mats)
    except Exception as e:
        warn("UWH court failed: %r" % e)

    # --- water
    water_ok = False
    if USE_WATER_PLUGIN:
        try:
            water_ok = build_water_plugin_lake(mats)
        except Exception as e:
            warn("Water plugin lake failed: %r" % e)
    if not water_ok:
        wp = spawn(unreal.StaticMeshActor, (cx, cy, WATER_Z), label="PoolWater")
        wmc = wp.get_component_by_class(unreal.StaticMeshComponent)
        wmc.set_mobility(unreal.ComponentMobility.STATIC)
        wmc.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Plane"))
        wp.set_actor_scale3d(unreal.Vector((POOL_L - 4.0) / 100.0, (POOL_W - 4.0) / 100.0, 1))
        # the swimmer's capsule must pass through the surface: kill collision every way the editor serialises it
        for fn in (lambda: wmc.set_collision_profile_name("NoCollision"),
                   lambda: wmc.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION),
                   lambda: wmc.set_collision_response_to_all_channels(unreal.CollisionResponseType.ECR_IGNORE),
                   lambda: wmc.set_editor_property("generate_overlap_events", False)):
            try:
                fn()
            except Exception as e:
                warn("water collision setup step failed: %r" % e)
        wmc.set_cast_shadow(False)
        if mats.get("water"):
            wmc.set_material(0, mats["water"])

    # --- player start: team White, in the water against the west end wall, facing the centre (+X).
    # Z = water surface (-10) - SurfaceFloatDepth (55); ASnorkelerCharacter::BeginPlay puts the
    # movement component straight into the Surface swim state when it spawns inside the basin.
    # X=140, matching ASnorkelerGameMode::WallInset: at X=60 the camera boom collapsed against
    # the end wall and the view ended up inside the swimmer's torso.
    # Y = cy + 125 (1375, the centre of lane 5), not cy: the pool centre line is exactly under
    # lane rope 5, which runs through the swimmer in the start shot. Matches
    # ASnorkelerGameMode::GetTeamStartLocation.
    # Against the arena end wall (kerb inner face 1214 + ArenaWallInset 150), inside the pitch.
    spawn(unreal.PlayerStart, (1364, cy + 125.0, -65), (0, 0, 0), "PlayerStart")

    if not les.save_current_level():
        raise RuntimeError("save_current_level() failed for " + full)
    log("level saved: " + full)
    return full


DECK_THICK = 20.0
DECK_W = 600.0   # must match AOlympicPoolActor::DeckWidth
GROUND_NEAR = 20000.0        # the grass strips framing the deck reach 200 m past it
GROUND_HORIZON = 1000000.0   # the outer ring reaches 10 km


def spawn_ground_plane(name, bx0, bx1, by0, by1, mats):
    """A grass plane covering X bx0..bx1, Y by0..by1 at the grass height (-DECK_THICK)."""
    ground = spawn(unreal.StaticMeshActor, ((bx0 + bx1) / 2, (by0 + by1) / 2, -DECK_THICK), label=name)
    gmc = ground.get_component_by_class(unreal.StaticMeshComponent)
    gmc.set_mobility(unreal.ComponentMobility.STATIC)
    gmc.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Plane"))
    ground.set_actor_scale3d(unreal.Vector((bx1 - bx0) / 100.0, (by1 - by0) / 100.0, 1))
    if mats.get("grass"):
        gmc.set_material(0, mats["grass"])
    ground.set_folder_path("Environment")
    return ground


def build_near_ground(mats):
    """Four grass strips framing the deck footprint, GROUND_NEAR wide."""
    E = GROUND_NEAR
    x0, x1 = -DECK_W - 30, POOL_L + DECK_W + 30
    y0, y1 = -DECK_W - 30, POOL_W + DECK_W + 30
    spawn_ground_plane("Ground_S", x0 - E, x1 + E, -E, y0, mats)
    spawn_ground_plane("Ground_N", x0 - E, x1 + E, y1, E, mats)
    spawn_ground_plane("Ground_W", x0 - E, x0, y0, y1, mats)
    spawn_ground_plane("Ground_E", x1, x1 + E, y0, y1, mats)


def build_horizon_ground(mats):
    """Four coarse grass strips from the near strips' outer edge out to GROUND_HORIZON.

    Wherever the ground stops above the horizon, the SkyAtmosphere draws its own dark planet ground
    in the gap, which reads as a dark wall standing on the horizon (the grass used to stop at 200 m).
    The edge drops below the horizon once it is further than h / sqrt(2 h / R): ~2.5 km at a 3 m eye
    height, ~10 km at 30 m. Separate strips rather than longer near strips because iOS fogs opaque
    surfaces per vertex (r.Mobile.DisableVertexFog=0 in Config/IOS/IOSEngine.ini): a corner
    kilometres away would fog the grass beside the deck, while out here it only reads as haze.
    ASnorkelerVenue captures these with the near strips and hides all eight indoors and at the beach.
    """
    E, H = GROUND_NEAR, GROUND_HORIZON
    x0, x1 = -DECK_W - 30 - E, POOL_L + DECK_W + 30 + E      # the near strips' outer X edges
    spawn_ground_plane("Ground_Far_S", -H, H, -H, -E, mats)
    spawn_ground_plane("Ground_Far_N", -H, H, E, H, mats)
    spawn_ground_plane("Ground_Far_W", -H, x0, -E, E, mats)
    spawn_ground_plane("Ground_Far_E", x1, H, -E, E, mats)
    return 4


def build_water_plugin_lake(mats):
    if not hasattr(unreal, "WaterBodyLake"):
        warn("Water plugin classes not available (plugin disabled?)")
        return False
    cx, cy = POOL_L * 0.5, POOL_W * 0.5

    zone = spawn(unreal.WaterZone, (cx, cy, WATER_Z), label="WaterZone")
    try:
        zone.set_editor_property("zone_extent", unreal.Vector2D(POOL_L + 4000, POOL_W + 4000))
    except Exception as e:
        warn("zone_extent: %r" % e)

    lake = spawn(unreal.WaterBodyLake, (cx, cy, WATER_Z), label="PoolWater")
    spline = None
    for getter in ("get_water_spline",):
        if hasattr(lake, getter):
            spline = getattr(lake, getter)()
            break
    if spline is None:
        spline = lake.get_component_by_class(unreal.WaterSplineComponent)
    if spline is None:
        warn("no water spline on the lake actor")
        return False

    hx, hy = POOL_L * 0.5 - 2.0, POOL_W * 0.5 - 2.0   # tuck 2 cm inside the tile walls
    pts = [(-hx, -hy), (hx, -hy), (hx, hy), (-hx, hy)]
    spline.clear_spline_points(False)
    for (x, y) in pts:
        spline.add_spline_point(unreal.Vector(x, y, 0), unreal.SplineCoordinateSpace.LOCAL, False)
    for i in range(len(pts)):
        try:
            spline.set_spline_point_type(i, unreal.SplinePointType.LINEAR, False)
        except Exception:
            pass
    spline.set_closed_loop(True, False)
    spline.update_spline()

    wbc = None
    if hasattr(lake, "get_water_body_component"):
        wbc = lake.get_water_body_component()
    if wbc is None:
        wbc = lake.get_component_by_class(unreal.WaterBodyComponent)
    if wbc:
        # we drive our own underwater look from the character camera
        try:
            wbc.set_editor_property("underwater_post_process_material", None)
        except Exception:
            pass
        try:
            wbc.set_editor_property("affects_landscape", False)
        except Exception:
            pass
        for fn in ("update_all", "on_water_body_changed"):
            if hasattr(wbc, fn):
                try:
                    getattr(wbc, fn)(True) if fn == "update_all" else getattr(wbc, fn)(True, False)
                except Exception:
                    try:
                        getattr(wbc, fn)()
                    except Exception:
                        pass
    # nudging the transform reliably triggers the water body to regenerate its mesh in-editor
    lake.set_actor_location(unreal.Vector(cx, cy, WATER_Z + 0.01), False, False)
    lake.set_actor_location(unreal.Vector(cx, cy, WATER_Z), False, False)
    log("Water plugin lake placed")
    return True


# --------------------------------------------------------------------------- 4. project defaults
def set_default_map(full):
    ini = os.path.join(PROJECT_DIR, "Config", "DefaultEngine.ini")
    try:
        txt = open(ini, "r", encoding="utf-8").read() if os.path.exists(ini) else ""
        lines = [l for l in txt.splitlines() if not (l.startswith("GameDefaultMap=") or l.startswith("EditorStartupMap=") or l.startswith("GlobalDefaultGameMode="))]
        block = "[/Script/EngineSettings.GameMapsSettings]"
        if block in lines:
            i = lines.index(block) + 1
            lines[i:i] = ["GameDefaultMap=%s.%s" % (full, MAP_NAME), "EditorStartupMap=%s.%s" % (full, MAP_NAME),
                          "GlobalDefaultGameMode=/Script/PoolSnorkeler.SnorkelerGameMode"]
        else:
            lines += ["", block, "GameDefaultMap=%s.%s" % (full, MAP_NAME), "EditorStartupMap=%s.%s" % (full, MAP_NAME),
                      "GlobalDefaultGameMode=/Script/PoolSnorkeler.SnorkelerGameMode"]
        open(ini, "w", encoding="utf-8").write("\n".join(lines) + "\n")
        log("DefaultEngine.ini updated with default map + game mode")
    except Exception as e:
        warn("could not update DefaultEngine.ini: %r" % e)


def _release_pool_level():
    """Switch to a blank map so nothing in /Game/Pool is held by the open PoolLevel. Otherwise the
    materials its actors use (M_Deck, M_Metal, M_Grate) cannot be deleted and re-created."""
    try:
        unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
        log("switched to a blank map before rebuilding assets")
    except Exception as e:  # noqa: BLE001
        warn("could not switch to a blank map: %r" % e)


def main():
    _release_pool_level()
    tex = import_all()
    # Low-poly stand-ins for the engine sphere / cylinder. Independent of everything else and
    # non-fatal: if the stage fails the C++ keeps using the engine primitives (docs/ios_rendering.md).
    build_low_poly_shapes()
    mats = build_materials(tex)
    full = build_level(mats)
    set_default_map(full)
    EAL.save_directory("/Game/Pool", only_if_is_dirty=False, recursive=True)
    stage("done - open %s and press Play" % full)


# Always runs when executed as a script (`py build_level.py`, rebuild_level). A caller that only wants
# the helpers (e.g. to add the horizon ground to a saved level) execs this file with BUILD_LEVEL_NO_MAIN.
if not globals().get("BUILD_LEVEL_NO_MAIN"):
    main()
