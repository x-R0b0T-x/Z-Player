import subprocess, os

DIR = os.path.dirname(os.path.abspath(__file__))
FXC = r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe"

def compile_group(hlsl_name, out_hdr_name, ns_name, targets):
    hlsl = os.path.join(DIR, hlsl_name)
    out = os.path.join(DIR, out_hdr_name)
    parts = [f"#pragma once\n#include <cstddef>\n\nnamespace {ns_name} {{\n"]
    for entry, profile in targets:
        cso = os.path.join(DIR, f"{entry}.cso")
        cmd = [FXC, "/nologo", "/O2", "/Qstrip_reflect", "/Qstrip_debug", "/Qstrip_priv", "/T", profile, "/E", entry, "/Fo", cso, hlsl]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            print(f"FAILED {entry}:\n{r.stdout}\n{r.stderr}")
            raise SystemExit(1)
        data = open(cso, "rb").read()
        os.remove(cso)
        parts.append(f"static const unsigned char k{entry}[] = {{\n")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i:i+16])
            parts.append(f"    {chunk},\n")
        parts.append(f"}};\nstatic const size_t k{entry}Size = sizeof(k{entry});\n\n")
        print(f"Compiled {entry} ({profile}): {len(data)} bytes")
    parts.append(f"}} // namespace {ns_name}\n")
    open(out, "w", encoding="utf-8").write("".join(parts))
    print(f"Wrote {out}")

compile_group("Shaders.hlsl", "ShadersBytecode.h", "ZPShaders", [
    ("CS_Downsample",     "cs_5_0"),
    ("CS_SceneDiff",      "cs_5_0"),
    ("CS_FlowCoarse",     "cs_5_0"),
    ("CS_FlowRefine",     "cs_5_0"),
    ("CS_FlowSmooth",     "cs_5_0"),
    ("CS_WarpY",          "cs_5_0"),
    ("CS_WarpUV",         "cs_5_0"),
    ("VS_FullscreenQuad", "vs_5_0"),
    ("PS_NV12ToRGB",      "ps_5_0"),
    ("PS_RGBBlit",        "ps_5_0"),
])

compile_group("RifeShaders.hlsl", "RifeShadersBytecode.h", "ZPRifeShaders", [
    ("CS_RifePrepInput",     "cs_5_0"),
    ("CS_RifePrepBlock0",    "cs_5_0"),
    ("CS_RifePrepBlockN",    "cs_5_0"),
    ("CS_RifeConv3x3",       "cs_5_0"),
    ("CS_RifeDeconv4x4_PS2", "cs_5_0"),
    ("CS_RifeAccumFlow",     "cs_5_0"),
    ("CS_RifeFinalRender",   "cs_5_0"),
])
