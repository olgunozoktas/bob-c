// Bob-C -> Unity 2022+/6 Native Plugin Bridge (Zero-IPC C# P/Invoke)
// Drop libbobc.so / libbobc.dylib / bobc.dll into Assets/Plugins/ and attach to any GameObject.

using System;
using System.Runtime.InteropServices;
using System.Text;
using UnityEngine;

namespace BobC
{
    [StructLayout(LayoutKind.Sequential)]
    public struct BobcMeshView
    {
        public IntPtr vx, vy, vz;
        public IntPtr tri_i0, tri_i1, tri_i2;
        public IntPtr uv_u, uv_v;
        public uint vert_count;
        public uint tri_count;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 4)]
        public float[] base_color;
        public float metallic;
        public float roughness;
    }

    public static class Native
    {
        private const string LIB = "bobc";

        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern IntPtr bobc_ctx_create(IntPtr alloc, IntPtr budget);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern void bobc_ctx_destroy(IntPtr ctx);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern IntPtr bobc_doc_create(IntPtr ctx);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern void bobc_doc_destroy(IntPtr doc);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern int bobc_doc_set_source(IntPtr doc, byte[] src, UIntPtr len);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern int bobc_doc_eval(IntPtr doc, IntPtr opts, IntPtr job);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern IntPtr bobc_doc_scene(IntPtr doc);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern UIntPtr bobc_scene_part_count(IntPtr scene);
        [DllImport(LIB, CallingConvention = CallingConvention.Cdecl)] public static extern int bobc_scene_part_mesh_view(IntPtr scene, UIntPtr idx, out BobcMeshView view);
    }

    public class BobcProceduralAsset : MonoBehaviour
    {
        [TextArea(4, 12)]
        public string pipeScript = "body = box(2, 2, 0.5) | cut(cyl(0.4, 1.0)) | mat(\"aluminum\")\n";

        public void Rebuild()
        {
            IntPtr ctx = Native.bobc_ctx_create(IntPtr.Zero, IntPtr.Zero);
            IntPtr doc = Native.bobc_doc_create(ctx);
            try
            {
                byte[] utf8 = Encoding.UTF8.GetBytes(pipeScript);
                if (Native.bobc_doc_set_source(doc, utf8, (UIntPtr)utf8.Length) != 0) return;
                if (Native.bobc_doc_eval(doc, IntPtr.Zero, IntPtr.Zero) != 0) return;

                IntPtr scene = Native.bobc_doc_scene(doc);
                ulong count = Native.bobc_scene_part_count(scene).ToUInt64();
                for (ulong i = 0; i < count; i++)
                {
                    if (Native.bobc_scene_part_mesh_view(scene, (UIntPtr)i, out var mv) != 0) continue;
                    var mesh = BuildUnityMesh(mv);
                    var go = new GameObject($"BobC_Part_{i}");
                    go.transform.SetParent(transform, false);
                    go.AddComponent<MeshFilter>().sharedMesh = mesh;
                    var mr = go.AddComponent<MeshRenderer>();
                    var mat = new Material(Shader.Find("Standard"));
                    mat.color = new Color(mv.base_color[0], mv.base_color[1], mv.base_color[2], mv.base_color[3]);
                    mat.SetFloat("_Metallic", mv.metallic);
                    mat.SetFloat("_Glossiness", 1.0f - mv.roughness);
                    mr.sharedMaterial = mat;
                }
            }
            finally
            {
                Native.bobc_doc_destroy(doc);
                Native.bobc_ctx_destroy(ctx);
            }
        }

        private static Mesh BuildUnityMesh(BobcMeshView mv)
        {
            int vc = (int)mv.vert_count;
            int tc = (int)mv.tri_count;
            if (vc <= 0 || tc <= 0 || mv.vx == IntPtr.Zero || mv.tri_i0 == IntPtr.Zero)
                return new Mesh();
            double[] vx = new double[vc], vy = new double[vc], vz = new double[vc];
            int[] i0 = new int[tc], i1 = new int[tc], i2 = new int[tc];
            Marshal.Copy(mv.vx, vx, 0, vc);
            Marshal.Copy(mv.vy, vy, 0, vc);
            Marshal.Copy(mv.vz, vz, 0, vc);
            Marshal.Copy(mv.tri_i0, i0, 0, tc);
            Marshal.Copy(mv.tri_i1, i1, 0, tc);
            Marshal.Copy(mv.tri_i2, i2, 0, tc);

            // Convert Bob-C right-handed Z-up -> Unity left-handed Y-up
            Vector3[] verts = new Vector3[vc];
            for (int v = 0; v < vc; v++)
                verts[v] = new Vector3((float)vx[v], (float)vz[v], (float)vy[v]);

            int[] tris = new int[tc * 3];
            for (int t = 0; t < tc; t++)
            {
                tris[t * 3 + 0] = i0[t];
                tris[t * 3 + 1] = i2[t];
                tris[t * 3 + 2] = i1[t];
            }

            Mesh mesh = new Mesh { indexFormat = vc > 65534 ? UnityEngine.Rendering.IndexFormat.UInt32 : UnityEngine.Rendering.IndexFormat.UInt16 };
            mesh.vertices = verts;
            mesh.triangles = tris;
            mesh.RecalculateNormals();
            mesh.RecalculateBounds();
            return mesh;
        }
    }
}
