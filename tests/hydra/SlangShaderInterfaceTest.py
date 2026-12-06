"""Compile the engine shaders and verify their Vulkan interfaces."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def fields(parameter):
    return {f['name']: f for f in parameter['type']['elementType']['fields']}


def compile_shader(compiler, path, name, work):
    reflection = work / 'reflection.json'
    binary = work / 'shader.spv'
    subprocess.run([
        compiler, str(path), '-entry', name, '-target', 'spirv', '-profile', 'spirv_1_3',
        '-emit-spirv-directly', '-O1', '-matrix-layout-row-major', '-fvk-use-entrypoint-name',
        '-reflection-json', str(reflection), '-o', str(binary),
    ], check=True)
    data = json.loads(reflection.read_text())
    parameters = {p['name']: p for p in data['parameters']}
    entry = data['entryPoints'][0]
    assert entry['name'] == name

    instructions = []
    words = [word for (word,) in struct.iter_unpack('<I', binary.read_bytes())]
    versions = (0x00010300,)
    if path.stem == 'gbuffer' and name.startswith('fragment'):
        # Slang can upgrade derivative-using G-buffer entries to SPIR-V 1.4.
        versions += (0x00010400,)
    assert words[0] == 0x07230203 and words[1] in versions, path
    i = 5
    while i < len(words):
        count, opcode = words[i] >> 16, words[i] & 0xffff
        assert 0 < count <= len(words) - i
        instructions.append((opcode, words[i + 1:i + count]))
        i += count
    return parameters, entry, instructions


def check(compiler, directory):
    shaders = Path(directory)
    entries = {
        'gbuffer': ('vertexMain', 'fragmentMain', 'fragmentWithPicking'),
        'shadowPass': ('vertexMain', 'vertexMasked', 'fragmentMain'),
        'fullscreen': ('vertexMain', 'fragmentMain'),
        'lines': ('vertexMain', 'fragmentMain'),
        'lighting': ('fragmentMain', 'fragmentDirect'), 'selection': ('markMain', 'outlineMain'),
        'display': ('fragmentMain',),
        'ssao': ('main',), 'culling': ('main',),
        'hierarchicaldepthgen': ('main',),
        'environment': ('equirectToCube', 'prefilterGGX'),
        'brdf_lut': ('main',),
    }
    with tempfile.TemporaryDirectory(prefix='wolfi-slang-') as work:
        work = Path(work)
        for module, names in entries.items():
            for name in names:
                parameters, entry, instructions = compile_shader(
                    compiler, shaders / (module + '.slang'), name, work)
                # Engine binding numbers are not checked here: pipelines build or
                # check their layouts from reflection and the renderer writes
                # descriptors by parameter name. Frame, DrawTransform and push
                # constant structs: ShaderReflectionTest.cpp and
                # Pipeline::requirePushConstants.
                if module in ('gbuffer', 'shadowPass'):
                    assert parameters['MVP']['type']['elementVarLayout']['binding']['size'] == 320
                    # Positions, indices, draws, materials, attributes.
                    assert parameters['bindlessBuffers']['type']['elementCount'] == 5
                if module == 'gbuffer':
                    # The fixed sampler table (SamplerTable.h).
                    assert parameters['BindlessSampler']['type']['elementCount'] == 32
                if module == 'gbuffer' and name == 'vertexMain':
                    # The bin's first command slot.
                    assert parameters['gbufferDraw']['type']['elementVarLayout']['binding']['size'] == 4
                if module == 'shadowPass' and name in ('vertexMain', 'vertexMasked'):
                    # The light's view-projection, then the range's first command slot
                    # (kShadowPushConstantBytes in DeferredShading.h).
                    size = parameters['shadowDraw']['type']['elementVarLayout']['binding']['size']
                    assert size == 80, size
                if module == 'gbuffer' and name.startswith('fragment'):
                    outputs = 8 if name == 'fragmentWithPicking' else 6
                    assert [f['binding']['index'] for f in entry['result']['type']['fields']] == list(range(outputs))
                    # RT4 is the packed integer target (gbuffer_pack.slang).
                    rt4 = entry['result']['type']['fields'][4]['type']
                    assert rt4['elementType']['scalarType'] == 'uint32' and rt4['elementCount'] == 4, rt4
                if module == 'lighting' and name == 'fragmentMain':
                    # OpExecutionMode, DepthReplacing
                    assert any(opcode == 16 and args[1] == 12 for opcode, args in instructions)
                if module == 'lighting' and name == 'fragmentDirect':
                    # Writes no depth.
                    assert not any(opcode == 16 and args[1] == 12 for opcode, args in instructions)
                if module in ('environment', 'brdf_lut'):
                    # 8x8 groups (EnvironmentPass.cpp, BrdfLut.cpp).
                    assert entry['threadGroupSize'] == [8, 8, 1]
                elif 'threadGroupSize' in entry:
                    assert entry['threadGroupSize'] == ([256, 1, 1] if module.startswith('culling') else [16, 16, 1])
                if module == 'culling':
                    buffers = ('meshBboxDatas', 'inputIndirectDraws', 'outputIndirectDraws',
                               'outputDrawCount', 'viewData')
                    assert set(parameters) == {*buffers, 'cullData'}
                    # SurfaceDrawCommand (MeshData.h) and {count, binCount}.
                    draw = parameters['inputIndirectDraws']['type']['resultType']
                    assert {f['name']: f['binding']['offset'] for f in draw['fields']} == dict(zip((
                        'indexCount', 'instanceCount', 'firstIndex', 'vertexOffset',
                        'firstInstance', 'meshId', 'materialIndex', 'bin'), range(0, 32, 4)))
                    assert parameters['cullData']['type']['elementVarLayout']['binding']['size'] == 8
                if module == 'hierarchicaldepthgen':
                    # Tail alignment rounds the block to 24; the last scalar ends
                    # at byte 20, matching the Vulkan push-constant range.
                    assert {k: v['binding']['offset'] for k, v in fields(parameters['mip']).items()} == {
                        'currMipDimensions': 0, 'prevMipDimensions': 8, 'mipLevelIndex': 16}
                # Require descriptor/draw features only from the bindless path.
                for opcode, args in instructions:
                    if opcode == 17 and args[0] in (4427, 5302):
                        assert module in ('gbuffer', 'shadowPass'), (module, name)
                print('PASS:', module, name)


if __name__ == '__main__':
    check(*sys.argv[1:])
