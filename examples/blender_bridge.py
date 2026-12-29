#!/usr/bin/env python3
"""
Bob-C -> Blender 3.6+/4.x Zero-IPC Bridge (via libbobc ctypes FFI).

Run inside Blender's Scripting tab or via:
    blender --background --python examples/blender_bridge.py

Can also be imported standalone in standard Python 3 to evaluate .pipe
scripts directly in-process with zero subprocess overhead (~0.2-0.5 ms).
"""
from __future__ import annotations

import ctypes
import os
import platform
import sys
from pathlib import Path


class BobcMeshView(ctypes.Structure):
    _fields_ = [
        ("vx", ctypes.POINTER(ctypes.c_double)),
        ("vy", ctypes.POINTER(ctypes.c_double)),
        ("vz", ctypes.POINTER(ctypes.c_double)),
        ("tri_i0", ctypes.POINTER(ctypes.c_uint32)),
        ("tri_i1", ctypes.POINTER(ctypes.c_uint32)),
        ("tri_i2", ctypes.POINTER(ctypes.c_uint32)),
        ("uv_u", ctypes.POINTER(ctypes.c_float)),
        ("uv_v", ctypes.POINTER(ctypes.c_float)),
        ("vert_count", ctypes.c_uint32),
        ("tri_count", ctypes.c_uint32),
        ("base_color", ctypes.c_float * 4),
        ("metallic", ctypes.c_float),
        ("roughness", ctypes.c_float),
    ]


def find_libbobc() -> Path:
    root = Path(__file__).resolve().parent.parent
    sys_name = platform.system()
    if sys_name == "Darwin":
        candidates = [root / "build/release/libbobc.dylib", root / "build/libbobc.dylib"]
    elif sys_name == "Windows":
        candidates = [root / "build/Release/bobc.dll", root / "build/release/bobc.dll", root / "build/bobc.dll"]
    else:
        candidates = [root / "build/release/libbobc.so", root / "build/libbobc.so"]
    for c in candidates:
        if c.is_file():
            return c
    raise FileNotFoundError(f"libbobc not found in {[str(c) for c in candidates]}")


class BobcEngine:
    """In-process wrapper around libbobc (zero IPC, shared warm LRU cache)."""

    def __init__(self, lib_path: str | Path | None = None):
        self.lib = ctypes.CDLL(str(lib_path or find_libbobc()))
        self.lib.bobc_ctx_create.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        self.lib.bobc_ctx_create.restype = ctypes.c_void_p
        self.lib.bobc_ctx_destroy.argtypes = [ctypes.c_void_p]
        self.lib.bobc_doc_create.argtypes = [ctypes.c_void_p]
        self.lib.bobc_doc_create.restype = ctypes.c_void_p
        self.lib.bobc_doc_destroy.argtypes = [ctypes.c_void_p]
        self.lib.bobc_doc_set_source.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
        self.lib.bobc_doc_set_source.restype = ctypes.c_int
        self.lib.bobc_doc_eval.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
        self.lib.bobc_doc_eval.restype = ctypes.c_int
        self.lib.bobc_doc_scene.argtypes = [ctypes.c_void_p]
        self.lib.bobc_doc_scene.restype = ctypes.c_void_p
        self.lib.bobc_scene_part_count.argtypes = [ctypes.c_void_p]
        self.lib.bobc_scene_part_count.restype = ctypes.c_size_t
        self.lib.bobc_scene_part_mesh_view.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(BobcMeshView)]
        self.lib.bobc_scene_part_mesh_view.restype = ctypes.c_int

        self.ctx = self.lib.bobc_ctx_create(None, None)
        self.doc = self.lib.bobc_doc_create(self.ctx)

    def eval_meshes(self, pipe_source: str) -> list[dict]:
        raw = pipe_source.encode("utf-8")
        st = self.lib.bobc_doc_set_source(self.doc, raw, len(raw))
        if st != 0:
            raise RuntimeError(f"bobc_doc_set_source failed: {st}")
        st = self.lib.bobc_doc_eval(self.doc, None, None)
        if st != 0:
            raise RuntimeError(f"bobc_doc_eval failed: {st}")
        sc = self.lib.bobc_doc_scene(self.doc)
        n = self.lib.bobc_scene_part_count(sc)
        out = []
        for i in range(n):
            mv = BobcMeshView()
            if self.lib.bobc_scene_part_mesh_view(sc, i, ctypes.byref(mv)) != 0:
                continue
            verts = [(mv.vx[v], mv.vy[v], mv.vz[v]) for v in range(mv.vert_count)]
            faces = [(mv.tri_i0[t], mv.tri_i1[t], mv.tri_i2[t]) for t in range(mv.tri_count)]
            uvs = [(mv.uv_u[v], mv.uv_v[v]) for v in range(mv.vert_count)] if mv.uv_u and mv.uv_v else []
            out.append({
                "index": i,
                "verts": verts,
                "faces": faces,
                "uvs": uvs,
                "base_color": tuple(mv.base_color),
                "metallic": float(mv.metallic),
                "roughness": float(mv.roughness),
            })
        return out

    def close(self) -> None:
        if getattr(self, "doc", None):
            self.lib.bobc_doc_destroy(self.doc)
            self.doc = None
        if getattr(self, "ctx", None):
            self.lib.bobc_ctx_destroy(self.ctx)
            self.ctx = None

    def __del__(self) -> None:
        self.close()


def spawn_in_blender(pipe_source: str, collection_name: str = "BobC") -> None:
    """Create native Blender mesh objects + Principled BSDF materials directly from libbobc."""
    import bpy  # type: ignore

    eng = BobcEngine()
    try:
        meshes = eng.eval_meshes(pipe_source)
    finally:
        eng.close()

    col = bpy.data.collections.get(collection_name) or bpy.data.collections.new(collection_name)
    if col.name not in bpy.context.scene.collection.children:
        bpy.context.scene.collection.children.link(col)

    for part in meshes:
        mesh = bpy.data.meshes.new(f"BobC_Part_{part['index']}")
        mesh.from_pydata(part["verts"], [], part["faces"])
        if part["uvs"]:
            uv_layer = mesh.uv_layers.new(name="UVMap")
            for poly in mesh.polygons:
                for li in poly.loop_indices:
                    vi = mesh.loops[li].vertex_index
                    uv_layer.data[li].uv = part["uvs"][vi]
        mesh.update()
        mat = bpy.data.materials.new(name=f"BobC_Mat_{part['index']}")
        mat.use_nodes = True
        bsdf = mat.node_tree.nodes.get("Principled BSDF")
        if bsdf:
            bsdf.inputs["Base Color"].default_value = part["base_color"]
            bsdf.inputs["Metallic"].default_value = part["metallic"]
            bsdf.inputs["Roughness"].default_value = part["roughness"]
        mesh.materials.append(mat)
        obj = bpy.data.objects.new(mesh.name, mesh)
        col.objects.link(obj)


if __name__ == "__main__":
    demo = (
        'plate = box(2, 2, 0.4) | cut(counterbore(0.18, 0.6, 0.32, 0.16)) | mat("aluminum")\n'
        'stiffener = rib(0.6, 0.4, 0.12, at=(0, 0, 0.2)) | mat("steel")\n'
    )
    if "bpy" in sys.modules:
        spawn_in_blender(demo)
    else:
        eng = BobcEngine()
        parts = eng.eval_meshes(demo)
        for p in parts:
            print(f"part[{p['index']}]: {len(p['verts'])} verts, {len(p['faces'])} tris, metallic={p['metallic']:.2f}")
        eng.close()
