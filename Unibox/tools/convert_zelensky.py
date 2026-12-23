#!/usr/bin/env python3
"""
Convert volodymyr-zelenskyy.zip (or an extracted folder with source/Zelensky.fbx + textures/)
into a self-contained Unibox runtime mesh package (zelensky.ubxm) for Zelensky Mode.

Usage:
  blender --background --python Unibox/tools/convert_zelensky.py -- \
      "C:/Users/laura/Downloads/volodymyr-zelenskyy.zip" \
      -o "C:/SteamLibrary/steamapps/common/Team Fortress 2/tf/unibox/zelensky.ubxm"
"""

import argparse
import os
import shutil
import struct
import sys
import tempfile
import zipfile
from collections import defaultdict

import bpy
import mathutils

MAGIC = b"UBXM"
VERSION = 1
MAX_PALETTE_BONES = 72
TARGET_HEIGHT_HU = 76.0

SKIP_MATERIALS = {
    "Std_Cornea_L",
    "Std_Cornea_R",
    "Std_Eye_Occlusion_L",
    "Std_Eye_Occlusion_R",
    "Std_Tearline_L",
    "Std_Tearline_R",
}

ALPHATEST_MATERIALS = {
    "Beard": 0.35,
    "Scalp": 0.35,
    "Std_Eyelash": 0.35,
}

# Material -> (diffuse_stem, normal_stem, opacity_stem, max_tex_dim, specular)
MATERIAL_TEXTURES = {
    "Std_Skin_Head": ("Std_Skin_Head_Diffuse", "Std_Skin_Head_Normal", None, 1024, 0.14),
    "Std_Skin_Body": ("Std_Skin_Body_Diffuse", "Std_Skin_Body_Normal", None, 1024, 0.10),
    "Std_Skin_Arm": ("Std_Skin_Arm_Diffuse", "Std_Skin_Arm_Normal", None, 1024, 0.12),
    "Std_Skin_Leg": ("Std_Skin_Leg_Diffuse", "Std_Skin_Leg_Normal", None, 512, 0.10),
    "Std_Nails": ("Std_Nails_Diffuse", "Std_Nails_Normal", None, 512, 0.22),
    "Std_Eyelash": ("Std_Eyelash_Diffuse", "Std_Eyelash_Normal", "Std_Eyelash_Opacity", 512, 0.05),
    "Std_Eye_L": ("Std_Eye_L_Diffuse", "Std_Eye_L_Normal", None, 512, 0.35),
    "Std_Eye_R": ("Std_Eye_R_Diffuse", "Std_Eye_R_Normal", None, 512, 0.35),
    "Std_Upper_Teeth": ("Std_Upper_Teeth_Diffuse", "Std_Upper_Teeth_Normal", None, 512, 0.25),
    "Std_Lower_Teeth": ("Std_Lower_Teeth_Diffuse", "Std_Lower_Teeth_Normal", None, 512, 0.25),
    "Std_Tongue": ("Std_Tongue_Diffuse", "Std_Tongue_Normal", None, 256, 0.18),
    "MilCap": ("MilCap_Diffuse", "MilCap_Normal", None, 1024, 0.08),
    "TshirtMat": ("TshirtMat_Diffuse", "TshirtMat_Normal", None, 1024, 0.06),
    "MainTrousers": ("MainTrousers_Diffuse", None, None, 1024, 0.07),
    "Buttons": ("Buttons_Diffuse", None, None, 512, 0.25),
    "MM_CombatBoots": ("MM_CombatBoots_Diffuse", None, None, 1024, 0.18),
    "Belt": ("Belt_Diffuse", "Belt_Normal", None, 512, 0.18),
    "Buckle": ("Buckle_Diffuse", "Buckle_Normal", None, 512, 0.40),
    "Scalp": ("Scalp_Diffuse", None, "Scalp_Opacity", 512, 0.06),
    "Beard": ("Beard_Diffuse", None, "Beard_Opacity", 1024, 0.06),
}

MAT_FLAG_ALPHATEST = 1 << 0
MAT_FLAG_TWOSIDED = 1 << 1
MAT_FLAG_HAS_NORMAL = 1 << 2


def parse_args():
    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    else:
        argv = []
    parser = argparse.ArgumentParser(description="Convert Zelensky FBX/zip to zelensky.ubxm")
    parser.add_argument("input", help="Path to volodymyr-zelenskyy.zip, extracted folder, or Zelensky.fbx")
    parser.add_argument("-o", "--output", required=True, help="Output .ubxm file path")
    parser.add_argument("--height", type=float, default=TARGET_HEIGHT_HU, help="Target height in Hammer units")
    parser.add_argument("--tex-scale", type=float, default=1.0, help="Texture size multiplier (e.g. 0.5 for smaller file)")
    return parser.parse_args(argv)


def find_texture_file(tex_dir, stem):
    if not stem or not tex_dir or not os.path.isdir(tex_dir):
        return None
    for ext in (".png", ".jpeg", ".jpg", ".tga", ".bmp"):
        cand = os.path.join(tex_dir, stem + ext)
        if os.path.isfile(cand):
            return cand
    lower = stem.lower()
    for fn in os.listdir(tex_dir):
        base, _ = os.path.splitext(fn)
        if base.lower() == lower:
            return os.path.join(tex_dir, fn)
    return None


def encode_image_png(tex_dir, diffuse_stem, opacity_stem, max_dim, tmp_dir, tag):
    diff_path = find_texture_file(tex_dir, diffuse_stem)
    if not diff_path:
        return b""

    img = bpy.data.images.load(diff_path, check_existing=False)
    try:
        w, h = img.size[0], img.size[1]
        if w <= 0 or h <= 0:
            return b""
        scale = min(1.0, float(max_dim) / float(max(w, h)))
        tw = max(4, int(round(w * scale)))
        th = max(4, int(round(h * scale)))
        if tw != w or th != h:
            img.scale(tw, th)

        if opacity_stem:
            op_path = find_texture_file(tex_dir, opacity_stem)
            if op_path:
                op_img = bpy.data.images.load(op_path, check_existing=False)
                try:
                    if op_img.size[0] != tw or op_img.size[1] != th:
                        op_img.scale(tw, th)
                    diff_px = list(img.pixels[:])
                    op_px = list(op_img.pixels[:])
                    n = min(len(diff_px), len(op_px)) // 4
                    for i in range(n):
                        # Use luminance of opacity map as alpha channel
                        a = (op_px[i * 4] + op_px[i * 4 + 1] + op_px[i * 4 + 2]) / 3.0
                        diff_px[i * 4 + 3] = max(0.0, min(1.0, a))
                    img.pixels.foreach_set(diff_px)
                finally:
                    bpy.data.images.remove(op_img)

        out_path = os.path.join(tmp_dir, f"{tag}.png" if opacity_stem else f"{tag}.jpg")
        img.filepath_raw = out_path
        if opacity_stem:
            img.file_format = "PNG"
            bpy.context.scene.render.image_settings.file_format = "PNG"
            bpy.context.scene.render.image_settings.color_mode = "RGBA"
            bpy.context.scene.render.image_settings.compression = 85
        else:
            img.file_format = "JPEG"
            bpy.context.scene.render.image_settings.file_format = "JPEG"
            bpy.context.scene.render.image_settings.color_mode = "RGB"
            bpy.context.scene.render.image_settings.quality = 88
        img.save_render(out_path) if False else img.save()
        with open(out_path, "rb") as f:
            return f.read()
    finally:
        bpy.data.images.remove(img)


def encode_normal_png(tex_dir, normal_stem, max_dim, tmp_dir, tag):
    norm_path = find_texture_file(tex_dir, normal_stem)
    if not norm_path:
        return b""
    img = bpy.data.images.load(norm_path, check_existing=False)
    try:
        w, h = img.size[0], img.size[1]
        if w <= 0 or h <= 0:
            return b""
        scale = min(1.0, float(max_dim) / float(max(w, h)))
        tw = max(4, int(round(w * scale)))
        th = max(4, int(round(h * scale)))
        if tw != w or th != h:
            img.scale(tw, th)
        out_path = os.path.join(tmp_dir, f"{tag}_nrm.jpg")
        img.filepath_raw = out_path
        img.file_format = "JPEG"
        bpy.context.scene.render.image_settings.file_format = "JPEG"
        bpy.context.scene.render.image_settings.color_mode = "RGB"
        bpy.context.scene.render.image_settings.quality = 90
        img.save()
        with open(out_path, "rb") as f:
            return f.read()
    finally:
        bpy.data.images.remove(img)


def mat4_to_3x4_floats(m):
    return [
        m[0][0], m[0][1], m[0][2], m[0][3],
        m[1][0], m[1][1], m[1][2], m[1][3],
        m[2][0], m[2][1], m[2][2], m[2][3],
    ]


def partition_triangles_by_palette(verts, tris, max_bones):
    """
    Partition a triangle list into one or more batches so each batch uses at most
    `max_bones` distinct skeleton bones, remapping each batch's vertices to local
    palette indices 0..(len(palette)-1).
    """
    # Collect unique bone set per triangle
    tri_bones = []
    for i0, i1, i2 in tris:
        bset = set()
        for vi in (i0, i1, i2):
            v = verts[vi]
            for b, w in zip(v[5], v[4]):
                if w > 0.0:
                    bset.add(b)
        tri_bones.append(bset)

    # Greedy batching (preserves locality & keeps batch count minimal)
    batches = []
    remaining = list(range(len(tris)))
    while remaining:
        cur_palette = set()
        cur_tris = []
        next_remaining = []
        for ti in remaining:
            bset = tri_bones[ti]
            union_size = len(cur_palette | bset)
            if union_size <= max_bones:
                cur_palette |= bset
                cur_tris.append(ti)
            else:
                next_remaining.append(ti)
        if not cur_tris:
            raise RuntimeError("Single triangle exceeded MAX_PALETTE_BONES")
        batches.append((sorted(cur_palette), cur_tris))
        remaining = next_remaining

    result = []
    for palette, tri_indices in batches:
        global_to_local = {gb: li for li, gb in enumerate(palette)}
        batch_verts = []
        batch_indices = []
        vert_remap = {}
        for ti in tri_indices:
            for vi in tris[ti]:
                local_vi = vert_remap.get(vi)
                if local_vi is None:
                    pos, nrm, tan, uv, weights, gbones = verts[vi]
                    lbones = tuple(global_to_local.get(gb, 0) if w > 0.0 else 0 for gb, w in zip(gbones, weights))
                    local_vi = len(batch_verts)
                    vert_remap[vi] = local_vi
                    batch_verts.append((pos, nrm, tan, uv, weights, lbones))
                batch_indices.append(local_vi)
        result.append((palette, batch_verts, batch_indices))
    return result


def resolve_input(input_path, tmp_dir):
    if os.path.isfile(input_path) and input_path.lower().endswith(".zip"):
        extract_dir = os.path.join(tmp_dir, "extracted")
        with zipfile.ZipFile(input_path, "r") as zf:
            zf.extractall(extract_dir)
        input_path = extract_dir

    if os.path.isfile(input_path) and input_path.lower().endswith(".fbx"):
        fbx_path = input_path
        parent = os.path.dirname(fbx_path)
        tex_candidates = [
            os.path.join(parent, "textures"),
            os.path.join(os.path.dirname(parent), "textures"),
            parent,
        ]
        tex_dir = next((d for d in tex_candidates if os.path.isdir(d)), parent)
        return fbx_path, tex_dir

    if os.path.isdir(input_path):
        fbx_path = None
        tex_dir = None
        for root, dirs, files in os.walk(input_path):
            for fn in files:
                if fn.lower().endswith(".fbx") and fbx_path is None:
                    fbx_path = os.path.join(root, fn)
            for dn in dirs:
                if dn.lower() == "textures" and tex_dir is None:
                    tex_dir = os.path.join(root, dn)
        if not fbx_path:
            raise RuntimeError(f"No .fbx found inside {input_path}")
        if not tex_dir:
            tex_dir = os.path.dirname(fbx_path)
        return fbx_path, tex_dir

    raise RuntimeError(f"Unsupported input path: {input_path}")


def main():
    args = parse_args()
    tmp_dir = tempfile.mkdtemp(prefix="ubxm_convert_")
    try:
        fbx_path, tex_dir = resolve_input(args.input, tmp_dir)
        print(f"[convert_zelensky] FBX: {fbx_path}")
        print(f"[convert_zelensky] Textures: {tex_dir}")

        bpy.ops.wm.read_factory_settings(use_empty=True)
        bpy.ops.import_scene.fbx(filepath=fbx_path)
        bpy.context.view_layer.update()

        arm = next((o for o in bpy.data.objects if o.type == "ARMATURE"), None)
        if not arm:
            raise RuntimeError("No armature found in FBX")

        # Measure overall world bounding box to normalize height & ground feet at Z=0
        z_min = 1e9
        z_max = -1e9
        mesh_objs = [o for o in bpy.data.objects if o.type == "MESH"]
        for obj in mesh_objs:
            for corner in obj.bound_box:
                wc = obj.matrix_world @ mathutils.Vector(corner)
                z_min = min(z_min, wc.z)
                z_max = max(z_max, wc.z)

        raw_height = max(0.01, z_max - z_min)
        scale = args.height / raw_height
        print(f"[convert_zelensky] Raw Z=[{z_min:.4f}, {z_max:.4f}] height={raw_height:.4f}m -> scale={scale:.4f} HU/m")

        # Blender world (+X left, -Y fwd, +Z up) -> Source (+X fwd, +Y left, +Z up)
        # Pure +90 deg rotation around +Z (det = +1, preserves winding!)
        rot_to_source = mathutils.Matrix((
            (0.0, -1.0, 0.0, 0.0),
            (1.0,  0.0, 0.0, 0.0),
            (0.0,  0.0, 1.0, 0.0),
            (0.0,  0.0, 0.0, 1.0),
        ))
        scale_mat = mathutils.Matrix.Scale(scale, 4)
        trans_ground = mathutils.Matrix.Translation((0.0, 0.0, -z_min))
        blender_to_source = scale_mat @ rot_to_source @ trans_ground
        blender_to_source_rot = rot_to_source.to_3x3()

        # Export bones in topological order (parent before child)
        arm_bones = list(arm.data.bones)
        bone_name_to_idx = {}
        ordered_bones = []
        visited = set()

        def visit_bone(b):
            if b.name in visited:
                return
            if b.parent is not None:
                visit_bone(b.parent)
            visited.add(b.name)
            bone_name_to_idx[b.name] = len(ordered_bones)
            ordered_bones.append(b)

        for b in arm_bones:
            visit_bone(b)

        bone_records = []
        for b in ordered_bones:
            parent_idx = bone_name_to_idx[b.parent.name] if b.parent else -1
            # Pure rigid world matrix of bone in Source coordinates:
            # Bone head position transformed by blender_to_source, orientation rotated by rot_to_source
            wmat_blender = arm.matrix_world @ b.matrix_local
            pos_src = blender_to_source @ wmat_blender.to_translation()
            rot_src = blender_to_source_rot @ wmat_blender.to_3x3().normalized()
            bind_world = rot_src.to_4x4()
            bind_world.translation = pos_src
            inv_bind = bind_world.inverted()
            bone_records.append((b.name, parent_idx, mat4_to_3x4_floats(bind_world), mat4_to_3x4_floats(inv_bind)))

        print(f"[convert_zelensky] Exported {len(bone_records)} bones in topological order")

        # Gather geometry grouped by material name
        mat_verts = defaultdict(list)
        mat_tris = defaultdict(list)
        mat_vcache = defaultdict(dict)

        for obj in mesh_objs:
            me = obj.data
            me.calc_loop_triangles()
            has_uv = len(me.uv_layers) > 0
            uv_layer = me.uv_layers.active.data if has_uv else None
            if has_uv:
                try:
                    me.calc_tangents()
                except Exception as exc:
                    print(f"[convert_zelensky] Warning: calc_tangents failed on {obj.name}: {exc}")

            vg_to_bone = {}
            for vg in obj.vertex_groups:
                if vg.name in bone_name_to_idx:
                    vg_to_bone[vg.index] = bone_name_to_idx[vg.name]

            obj_to_src = blender_to_source @ obj.matrix_world
            obj_rot_src = (blender_to_source_rot @ obj.matrix_world.to_3x3()).normalized()

            # Precompute vertex positions & top-4 normalized bone weights
            v_pos = []
            v_skin = []
            for v in me.vertices:
                p = obj_to_src @ v.co
                v_pos.append((float(p.x), float(p.y), float(p.z)))
                pairs = []
                for g in v.groups:
                    bi = vg_to_bone.get(g.group)
                    if bi is not None and g.weight > 1e-5:
                        pairs.append((bi, float(g.weight)))
                pairs.sort(key=lambda x: x[1], reverse=True)
                pairs = pairs[:4]
                total_w = sum(w for _, w in pairs)
                if total_w > 1e-6:
                    weights = [w / total_w for _, w in pairs]
                    bones = [bi for bi, _ in pairs]
                else:
                    # Fallback to head or root bone if unskinned
                    fallback = bone_name_to_idx.get("CC_Base_Head", 0)
                    weights = [1.0]
                    bones = [fallback]
                while len(weights) < 4:
                    weights.append(0.0)
                    bones.append(0)
                v_skin.append((tuple(weights), tuple(bones)))

            for tri in me.loop_triangles:
                mat_idx = tri.material_index
                mat = me.materials[mat_idx] if mat_idx < len(me.materials) else None
                mname = mat.name if mat else "Default"
                if mname in SKIP_MATERIALS:
                    continue

                tri_out = []
                vlist = mat_verts[mname]
                vcache = mat_vcache[mname]
                for li in tri.loops:
                    loop = me.loops[li]
                    vi = loop.vertex_index
                    pos = v_pos[vi]
                    n_vec = (obj_rot_src @ loop.normal).normalized()
                    if n_vec.length < 1e-5:
                        n_vec = mathutils.Vector((0.0, 0.0, 1.0))
                    nrm = (float(n_vec.x), float(n_vec.y), float(n_vec.z))
                    if has_uv:
                        t_vec = (obj_rot_src @ loop.tangent).normalized()
                        if t_vec.length < 1e-5:
                            t_vec = mathutils.Vector((1.0, 0.0, 0.0))
                        # D3D UV flips V, so flip bitangent sign accordingly
                        tan = (float(t_vec.x), float(t_vec.y), float(t_vec.z), float(-loop.bitangent_sign))
                        uv_raw = uv_layer[li].uv
                        uv = (float(uv_raw.x), float(1.0 - uv_raw.y))
                    else:
                        tan = (1.0, 0.0, 0.0, 1.0)
                        uv = (0.0, 0.0)
                    weights, bones = v_skin[vi]

                    key = (
                        obj.name, vi,
                        round(nrm[0], 4), round(nrm[1], 4), round(nrm[2], 4),
                        round(uv[0], 5), round(uv[1], 5),
                    )
                    out_vi = vcache.get(key)
                    if out_vi is None:
                        out_vi = len(vlist)
                        vcache[key] = out_vi
                        vlist.append((pos, nrm, tan, uv, weights, bones))
                    tri_out.append(out_vi)
                # Source/D3D9 uses CW front-facing or CCW depending on cull mode;
                # keep standard right-handed CCW winding (tri_out[0], tri_out[1], tri_out[2])
                mat_tris[mname].append((tri_out[0], tri_out[1], tri_out[2]))

        # Build material table (opaque first, alpha-tested last)
        mat_names = sorted(mat_tris.keys(), key=lambda n: (1 if n in ALPHATEST_MATERIALS else 0, n))
        material_records = []
        submesh_records = []
        all_vertices = []
        all_indices = []

        for mi, mname in enumerate(mat_names):
            diff_stem, norm_stem, op_stem, base_dim, spec = MATERIAL_TEXTURES.get(
                mname, (mname + "_Diffuse", mname + "_Normal", None, 512, 0.12)
            )
            max_dim = max(64, int(round(base_dim * args.tex_scale)))
            diff_bytes = encode_image_png(tex_dir, diff_stem, op_stem, max_dim, tmp_dir, f"mat_{mi}_diff")
            norm_bytes = encode_normal_png(tex_dir, norm_stem, max_dim, tmp_dir, f"mat_{mi}_nrm") if norm_stem else b""

            flags = 0
            alpha_cutoff = 0.0
            if mname in ALPHATEST_MATERIALS:
                flags |= MAT_FLAG_ALPHATEST | MAT_FLAG_TWOSIDED
                alpha_cutoff = ALPHATEST_MATERIALS[mname]
            if norm_bytes:
                flags |= MAT_FLAG_HAS_NORMAL

            material_records.append((mname, flags, alpha_cutoff, spec, diff_bytes, norm_bytes))

            batches = partition_triangles_by_palette(mat_verts[mname], mat_tris[mname], MAX_PALETTE_BONES)
            for palette, bverts, bindices in batches:
                base_vertex = len(all_vertices)
                index_offset = len(all_indices)
                all_vertices.extend(bverts)
                all_indices.extend(base_vertex + idx for idx in bindices)
                submesh_records.append((mi, index_offset, len(bindices), palette))

            print(
                f"  MAT[{mi:2d}] {mname:18s}: tris={len(mat_tris[mname]):5d} batches={len(batches)} "
                f"diff={len(diff_bytes)//1024:4d}KB nrm={len(norm_bytes)//1024:4d}KB flags=0x{flags:x}"
            )

        out_dir = os.path.dirname(os.path.abspath(args.output))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)

        with open(args.output, "wb") as f:
            f.write(struct.pack(
                "<4sIIIIIIf",
                MAGIC,
                VERSION,
                len(bone_records),
                len(material_records),
                len(submesh_records),
                len(all_vertices),
                len(all_indices),
                float(args.height),
            ))
            for bname, parent_idx, bind_w, inv_b in bone_records:
                bname_bytes = bname.encode("utf-8")[:63]
                bname_padded = bname_bytes + b"\x00" * (64 - len(bname_bytes))
                f.write(bname_padded)
                f.write(struct.pack("<i12f12f", parent_idx, *bind_w, *inv_b))

            for mname, flags, alpha_cutoff, spec, diff_bytes, norm_bytes in material_records:
                mname_bytes = mname.encode("utf-8")[:63]
                mname_padded = mname_bytes + b"\x00" * (64 - len(mname_bytes))
                f.write(mname_padded)
                f.write(struct.pack("<IffII", flags, alpha_cutoff, spec, len(diff_bytes), len(norm_bytes)))
                f.write(diff_bytes)
                f.write(norm_bytes)

            for mi, idx_off, idx_cnt, palette in submesh_records:
                f.write(struct.pack("<IIII", mi, idx_off, idx_cnt, len(palette)))
                f.write(struct.pack(f"<{len(palette)}H", *palette))

            for pos, nrm, tan, uv, weights, lbones in all_vertices:
                f.write(struct.pack(
                    "<3f3f4f2f4f4B",
                    pos[0], pos[1], pos[2],
                    nrm[0], nrm[1], nrm[2],
                    tan[0], tan[1], tan[2], tan[3],
                    uv[0], uv[1],
                    weights[0], weights[1], weights[2], weights[3],
                    lbones[0], lbones[1], lbones[2], lbones[3],
                ))

            f.write(struct.pack(f"<{len(all_indices)}I", *all_indices))

        size_mb = os.path.getsize(args.output) / (1024.0 * 1024.0)
        print(
            f"[convert_zelensky] Wrote {args.output} ({size_mb:.2f} MB): "
            f"{len(bone_records)} bones, {len(material_records)} materials, "
            f"{len(submesh_records)} submeshes, {len(all_vertices)} verts, {len(all_indices)//3} tris"
        )
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
