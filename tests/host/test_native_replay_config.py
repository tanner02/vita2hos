#!/usr/bin/env python3
"""Compile and exercise the native replay's actual config parser and GXM helpers."""
from __future__ import annotations

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "tests/native/shader_replay.cpp"


def c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main() -> None:
    source = FIXTURE.read_text(encoding="utf-8")
    start = source.index("static std::vector<char> input(")
    end = source.index("static int run(Resources &r)", start)
    # Redirect only this inline helper so the C++ harness can use the exact
    # production predicate compiled as C, without unrelated enum diagnostics.
    parser = source[start:end]
    for original, shim in {
        "gxm_base_format_is_paletted_format": "host_gxm_base_format_is_paletted",
        "gxm_texture_get_format": "host_gxm_texture_get_format",
        "gxm_texture_get_base_format": "host_gxm_texture_get_base_format",
        "gxm_texture_get_type": "host_gxm_texture_get_type",
        "gxm_texture_get_width": "host_gxm_texture_get_width",
        "gxm_texture_get_height": "host_gxm_texture_get_height",
    }.items():
        parser = parser.replace(original, shim)

    with tempfile.TemporaryDirectory(prefix="native-replay-config-") as temp:
        temp_path = Path(temp)
        root = temp_path / "root"
        (root / "native-replay").mkdir(parents=True)
        generated = temp_path / "native_replay_config.cpp"
        generated.write_text(
            """#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cassert>
#include <iostream>
#include <fstream>
extern \"C\" {
#include \"gxm/texture.h\"
#include \"gxm/texture_layout.h\"
int host_gxm_base_format_is_paletted(SceGxmTextureBaseFormat);
SceGxmTextureFormat host_gxm_texture_get_format(const SceGxmTextureInner*);
SceGxmTextureBaseFormat host_gxm_texture_get_base_format(SceGxmTextureFormat);
uint32_t host_gxm_texture_get_type(const SceGxmTextureInner*);
size_t host_gxm_texture_get_width(const SceGxmTextureInner*);
size_t host_gxm_texture_get_height(const SceGxmTextureInner*);
}
#include \"deko3d.h\"
#define VITA2HOS_ROOT_PATH """ + c_string(str(root)) + "\n" + parser + r'''
static std::string base = std::string(VITA2HOS_ROOT_PATH) + "/native-replay/";
static void put32(std::vector<unsigned char>& b,size_t o,uint32_t v) {
    for(unsigned i=0;i<4;i++) b[o+i]=(unsigned char)(v>>(i*8));
}
static uint32_t get32(const std::vector<unsigned char>& b,size_t o) {
    return (uint32_t)b[o]|((uint32_t)b[o+1]<<8)|((uint32_t)b[o+2]<<16)|((uint32_t)b[o+3]<<24);
}
static void write_file(const std::string& path,const std::vector<unsigned char>& data) {
    std::ofstream f(path,std::ios::binary|std::ios::trunc);f.write((const char*)data.data(),data.size());assert(f.good());
}
struct Entry { uint32_t slot; SceGxmTexture texture; uint32_t size; };
static Entry make_bc3() {
    Entry e{};e.slot=4;
    assert(!sceGxmTextureInitSwizzled(&e.texture,nullptr,SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,256,256,9));
    assert(!sceGxmTextureSetGammaMode(&e.texture,SCE_GXM_TEXTURE_GAMMA_BGR));
    auto *d=(SceGxmTextureInner*)&e.texture;d->uaddr_mode=d->vaddr_mode=SCE_GXM_TEXTURE_ADDR_CLAMP;
    d->min_filter=d->mag_filter=SCE_GXM_TEXTURE_FILTER_LINEAR;d->mip_filter=1;
    GxmTextureMipChain c{};assert(!gxm_texture_get_mip_chain(d,&c));if(c.count!=9||c.source_size!=87408)std::cerr<<"bc3 count="<<c.count<<" size="<<c.source_size<<"\n";assert(c.count==9&&c.source_size==87408);e.size=c.source_size;return e;
}
static Entry make_r8() {
    Entry e{};e.slot=15;
    assert(!sceGxmTextureInitLinear(&e.texture,nullptr,SCE_GXM_TEXTURE_FORMAT_R8,2,2,1));
    auto *d=(SceGxmTextureInner*)&e.texture;d->uaddr_mode=d->vaddr_mode=SCE_GXM_TEXTURE_ADDR_CLAMP;
    d->min_filter=d->mag_filter=SCE_GXM_TEXTURE_FILTER_LINEAR;d->swizzle_format=5;
    GxmTextureMipChain c{};assert(!gxm_texture_get_mip_chain(d,&c));e.size=c.source_size;return e;
}
static std::vector<unsigned char> config(const Entry& a,const Entry& b) {
    std::vector<unsigned char> out(80);memcpy(out.data(),"V2HRP001",8);
    put32(out,8,960);put32(out,12,544);put32(out,16,3840);put32(out,20,1);put32(out,24,2);put32(out,28,0);
    const Entry* entries[]={&a,&b};
    for(unsigned i=0;i<2;i++) { size_t off=32+i*24;put32(out,off,entries[i]->slot);
        uint32_t words[4];memcpy(words,&entries[i]->texture,16);
        for(unsigned j=0;j<4;j++)put32(out,off+4+j*4,words[j]);put32(out,off+20,entries[i]->size); }
    return out;
}
static void files(const Entry& a,const Entry& b,bool initial=true) {
    write_file(base+"texture-0.bin",std::vector<unsigned char>(a.size,0x33));
    write_file(base+"texture-1.bin",std::vector<unsigned char>(b.size,0x77));
    if(initial)write_file(base+"initial-color.bin",std::vector<unsigned char>(960U*544U*4U,0x5a));
}
static int parse(std::vector<unsigned char> cfg,bool present=true,bool initial=true) {
    const std::string cp=base+"replay-config.bin",ip=base+"initial-color.bin";
    if(present)write_file(cp,cfg);else std::remove(cp.c_str());
    if(!initial)std::remove(ip.c_str());
    ReplayConfig result{};std::vector<char> color;return replay_config(result,color);
}
static void reject(std::vector<unsigned char> cfg) { files(make_bc3(),make_r8());assert(parse(cfg)==-1); }
int main() {
    Entry bc=make_bc3(),r8=make_r8();auto good=config(bc,r8);
    assert(get32(good,32+20)==87408);
    files(bc,r8);assert(parse({},false)==0); // Missing config alone selects legacy.
    assert(parse(good)==1);
    ReplayConfig parsed{};std::vector<char> color;assert(replay_config(parsed,color)==1);
    assert(parsed.textures[0].chain.count==9&&parsed.textures[0].chain.source_size==87408);
    assert(parsed.textures[0].chain.levels[0].format==DkImageFormat_RGBA_BC3_sRGB);
    assert(parsed.textures[1].descriptor.swizzle_format==5&&color.size()==960U*544U*4U);

    auto bad=good;bad[0]='X';reject(bad);
    bad=good;bad.resize(79);reject(bad);
    bad=good;bad.push_back(0);reject(bad); // Exact 80-byte length is required.
    bad=good;put32(bad,32+24,4);reject(bad); // Duplicate slot.
    bad=good;put32(bad,32,16);reject(bad); // Out of range.
    bad=good;put32(bad,32+20,128*1024+1);reject(bad);
    bad=good;put32(bad,32+20,87407);reject(bad); // Descriptor chain size mismatch.
    bad=good;put32(bad,32+4,(get32(bad,32+4)&~(7U<<3))|(4U<<3));reject(bad); // Unsupported address mode 4.
    bad=good;put32(bad,32+4,(get32(bad,32+4)&~(3U<<10))|(3U<<10));reject(bad); // Invalid min filter.
    bad=good;put32(bad,20,2);reject(bad); // Unsupported framebuffer gamma.
    bad=good;put32(bad,24,1);reject(bad); // Wrong entry count.
    bad=good;put32(bad,28,1);reject(bad); // Nonzero reserved word.
    bad=good;put32(bad,16,3836);reject(bad); // Wrong row pitch.
    bad=good;put32(bad,8,959);reject(bad); // Wrong framebuffer width.
    bad=good;files(bc,r8);write_file(base+"texture-0.bin",std::vector<unsigned char>(bc.size-1,0));assert(parse(bad)==-1);
    bad=good;files(bc,r8);write_file(base+"texture-0.bin",std::vector<unsigned char>(bc.size+1,0));assert(parse(bad)==-1); // Texture trailing byte.
    bad=good;files(bc,r8,false);assert(parse(bad,true,false)==-1); // Missing initial framebuffer.
    bad.clear();reject(bad); // Present empty file is malformed, never legacy.

    Entry palette{};palette.slot=15;assert(!sceGxmTextureInitLinear(&palette.texture,nullptr,SCE_GXM_TEXTURE_FORMAT_P8_ABGR,2,2,1));
    palette.size=4;files(bc,palette);assert(parse(config(bc,palette))==-1); // Paletted textures need external palette data.
    Entry yuv{};yuv.slot=15;assert(!sceGxmTextureInitLinear(&yuv.texture,nullptr,SCE_GXM_TEXTURE_FORMAT_YUV420P2_CSC0,8,8,1));
    auto *yd=(SceGxmTextureInner*)&yuv.texture;yd->uaddr_mode=yd->vaddr_mode=SCE_GXM_TEXTURE_ADDR_CLAMP;
    GxmTextureMipChain yc{};assert(!gxm_texture_get_mip_chain(yd,&yc));yuv.size=yc.source_size;
    files(bc,yuv);assert(parse(config(bc,yuv))==-1); // YUV needs profile/external plane handling.

    SceGxmTexture strided{};assert(!sceGxmTextureInitLinearStrided(&strided,nullptr,SCE_GXM_TEXTURE_FORMAT_R8,3,2,32));
    auto *sd=(SceGxmTextureInner*)&strided;sd->uaddr_mode=sd->vaddr_mode=SCE_GXM_TEXTURE_ADDR_CLAMP;
    assert(sd->min_filter==3);GxmTextureMipChain sc{};assert(!gxm_texture_get_mip_chain(sd,&sc));assert(sc.source_size==64);
    Entry strided_entry{15,strided,sc.source_size};auto strided_cfg=config(bc,strided_entry);
    files(bc,strided_entry);assert(parse(strided_cfg)==1); // Strided min bits encode row stride, not filter.
    std::cout << "Native replay config parser and production texture layout checks passed.\n";
}
''', encoding="utf-8")

        palette_helper = temp_path / "palette_helper.c"
        palette_helper.write_text(
            '#include "gxm/util.h"\n'
            'int host_gxm_base_format_is_paletted(SceGxmTextureBaseFormat f) { '
            'return gxm_base_format_is_paletted_format(f); }\n'
            'SceGxmTextureFormat host_gxm_texture_get_format(const SceGxmTextureInner* t) { return gxm_texture_get_format(t); }\n'
            'SceGxmTextureBaseFormat host_gxm_texture_get_base_format(SceGxmTextureFormat f) { return gxm_texture_get_base_format(f); }\n'
            'uint32_t host_gxm_texture_get_type(const SceGxmTextureInner* t) { return gxm_texture_get_type(t); }\n'
            'size_t host_gxm_texture_get_width(const SceGxmTextureInner* t) { return gxm_texture_get_width(t); }\n'
            'size_t host_gxm_texture_get_height(const SceGxmTextureInner* t) { return gxm_texture_get_height(t); }\n', encoding="utf-8")

        env = os.environ.copy()
        cc = shlex.split(env.get("CC", "cc"))
        cxx = shlex.split(env.get("CXX", "c++"))
        flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
        includes = [f"-I{ROOT / 'tests/host/stubs'}", f"-I{ROOT / 'include'}", f"-I{ROOT / 'external/vita-headers/include'}"]
        layout_obj = temp_path / "gxm_texture_layout.o"
        texture_obj = temp_path / "gxm_texture.o"
        palette_obj = temp_path / "palette_helper.o"
        subprocess.run(cc + ["-std=gnu11", "-Wall", "-Wextra", "-Werror"] + flags + includes + ["-c", str(ROOT / "source/gxm_texture_layout.c"), "-o", str(layout_obj)], check=True)
        subprocess.run(cc + ["-std=gnu11", "-Wall", "-Wextra", "-Werror"] + flags + includes + ["-c", str(ROOT / "source/gxm_texture.c"), "-o", str(texture_obj)], check=True)
        subprocess.run(cc + ["-std=gnu11", "-Wall", "-Wextra", "-Werror"] + flags + includes + ["-c", str(palette_helper), "-o", str(palette_obj)], check=True)
        binary = temp_path / "native_replay_config"
        subprocess.run(cxx + ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-Wno-missing-field-initializers"] + flags + includes + [str(generated), str(layout_obj), str(texture_obj), str(palette_obj), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
