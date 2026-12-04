"""Compile the engine and example shaders and verify their Vulkan interfaces."""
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


def descriptor_bindings(parameters):
    return {
        name: (p['binding'].get('space', 0), p['binding']['index'])
        for name, p in parameters.items() if p['binding']['kind'] == 'descriptorTableSlot'
    }


def varyings(parameter):
    layout = {}
    for field in parameter['type']['fields']:
        if 'binding' in field:
            data_type = field['type']
            scalar = data_type.get('elementType', data_type)['scalarType']
            layout[field['name']] = (field['binding']['index'], scalar,
                                     data_type.get('elementCount', 1))
    return layout


def check_examples(compiler, examples, work):
    bindings = {
        'triangle': {},
        'bindful': {'MVP': (0, 0), 'baseColorMap': (1, 0), 'baseColorSampler': (1, 1)},
        'direct': {'MVP': (0, 0), 'BindlessImage2D': (1, 0), 'BindlessSampler': (1, 1),
                   'vertexBuffer': (2, 0), 'indexBuffer': (2, 1), 'materials': (3, 0)},
        'indirect': {'MVP': (0, 0), 'BindlessImage2D': (1, 0), 'BindlessSampler': (2, 0),
                     'bindlessBuffers': (3, 0), 'drawTransforms': (3, 2)},
    }
    varyings_by_module = {
        'triangle': {'color': (0, 'float32', 4)},
        'bindful': {'uv': (0, 'float32', 2), 'normal': (1, 'float32', 2),
                    'tangent': (2, 'float32', 2)},
        'direct': {'uv': (0, 'float32', 2), 'objectPosition': (1, 'float32', 4),
                   'materialId': (2, 'int32', 1)},
        'indirect': {'uv': (0, 'float32', 2), 'meshId': (1, 'uint32', 1),
                     'materialId': (2, 'int32', 1)},
    }
    for module, expected_bindings in bindings.items():
        example = 'triangle' if module == 'triangle' else 'mesh'
        path = examples / example / 'resources' / 'shaders' / (module + '.slang')
        for name in ('vertexMain', 'fragmentMain'):
            parameters, entry, instructions = compile_shader(compiler, path, name, work)
            assert descriptor_bindings(parameters) == expected_bindings, (module, name)
            if 'MVP' in parameters:
                transforms = parameters['MVP']
                assert transforms['type']['elementVarLayout']['binding']['size'] == 320
                assert {k: v['binding']['offset'] for k, v in fields(transforms).items()} == {
                    'model': 0, 'view': 64, 'projection': 128, 'prevView': 192, 'jitterMat': 256,
                }
            if name == 'vertexMain':
                assert varyings(entry['result']) == varyings_by_module[module]
                if module == 'bindful':
                    assert varyings(entry['parameters'][0]) == {
                        'position': (0, 'float32', 3), 'normal': (1, 'float32', 3),
                        'tangent': (2, 'float32', 3), 'uv': (3, 'float32', 2),
                        'uv1': (4, 'float32', 2), 'material': (5, 'int32', 1),
                    }
                else:
                    semantics = {p['semanticName'] for p in entry['parameters']}
                    expected = {'SV_VERTEXID'}
                    if module in ('direct', 'indirect'):
                        expected.add('SV_STARTVERTEXLOCATION')
                    if module == 'indirect':
                        expected.add('SV_DRAWINDEX')
                    assert semantics == expected
            else:
                assert varyings(entry['parameters'][0]) == varyings_by_module[module]
                assert entry['result']['binding']['index'] == 0

            if module == 'bindful' and name == 'fragmentMain':
                no_textures = parameters['noTextures']
                assert no_textures['binding'] == {'kind': 'specializationConstant', 'index': 0}
                assert no_textures['type']['scalarType'] == 'uint32'
                # OpDecorate SpecId and OpSpecConstant (default zero).
                spec_ids = {args[0]: args[2] for op, args in instructions if op == 71 and args[1] == 1}
                spec_defaults = {args[1]: args[2] for op, args in instructions if op == 50}
                assert len(spec_ids) == 1 and {sid: spec_defaults[key] for key, sid in spec_ids.items()} == {0: 0}
            if module == 'direct':
                buffer = parameters['vertexBuffer' if name == 'vertexMain' else 'materials']
                assert buffer['type']['baseShape'] == 'structuredBuffer'
                offsets = {f['name']: f['binding']['offset']
                           for f in buffer['type']['resultType']['fields']}
                if name == 'vertexMain':
                    assert offsets == dict(zip((
                        'posX', 'posY', 'posZ', 'normalX', 'normalY', 'normalZ',
                        'tangentX', 'tangentY', 'tangentZ', 'tangentW', 'uvX', 'uvY',
                        'uvX1', 'uvY1', 'material', '_padding',
                    ), range(0, 64, 4)))
                else:
                    assert offsets == {
                        'basecolorIndex': 0, 'basecolorSamplerIndex': 4,
                        'metallicRoughnessIndex': 8, 'metallicRoughnessSamplerIndex': 12,
                        'normalIndex': 16, 'normalSamplerIndex': 20,
                        'emissiveIndex': 24, 'emissiveSamplerIndex': 28,
                        'metallicFactor': 32, 'roughnessFactor': 36, 'padding': 40, 'basecolor': 48,
                    }
                # OpDecorate ArrayStride.
                assert 64 in {args[2] for op, args in instructions if op == 71 and args[1] == 6}
            if module == 'indirect':
                buffers = parameters['bindlessBuffers']['type']
                assert buffers['elementCount'] == 4
                assert buffers['elementType']['baseShape'] == 'byteAddressBuffer'
                # Check byte address strides after lowering the shared Load<T> calls.
                constants = {args[1]: args[2] for op, args in instructions if op == 43 and len(args) == 3}
                strides = {constants.get(args[3]) for op, args in instructions if op == 132}
                strides.update(1 << constants[args[3]] for op, args in instructions
                               if op == 196 and args[3] in constants and constants[args[3]] < 32)
                assert ({64, 28} if name == 'vertexMain' else {64}) <= strides
            print('PASS:', module, name)


def check(compiler, directory):
    shaders = Path(directory)
    examples = shaders.parents[1] / 'examples'
    example = examples / 'mesh' / 'resources' / 'shaders'
    # The engine's common.slang uses packed batch vertices and its culling.slang
    # 32-byte binned draws; the examples keep their 64-byte Vertex and 28-byte
    # draws with one bin.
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
                if 'frame' in parameters:
                    frame = parameters['frame']
                    assert frame['binding']['index'] == (8 if module == 'lighting' else 4 if module == 'ssao' else 7)
                    assert frame['type']['elementVarLayout']['binding']['size'] == 7856
                    assert {k: v['binding']['offset'] for k, v in fields(frame).items()} == {
                        'view': 0, 'camera': 64, 'settings': 80,
                        'ambientCount': 96, 'lights': 112, 'inverseViewRotationProjection': 7536,
                        'dome': 7600, 'noise': 7840,
                    }
                    dome = fields(frame)['dome']
                    assert dome['type']['name'] == 'Dome'
                    assert {f['name']: f['binding']['offset'] for f in dome['type']['fields']} == {
                        'rotation': 0, 'scaleMips': 64, 'flags': 80, 'irradiance': 96,
                    }
                if 'draw' in parameters:
                    assert parameters['draw']['type']['elementVarLayout']['binding']['size'] == 80
                if module in ('gbuffer', 'shadowPass'):
                    assert parameters['MVP']['type']['elementVarLayout']['binding']['size'] == 320
                    for index, param in enumerate(('MVP', 'BindlessImage2D',
                                                   'BindlessSampler', 'bindlessBuffers')):
                        binding = parameters[param]['binding']
                        assert (binding.get('space', 0), binding['index']) == (index, 0)
                    # Positions, indices, draws, materials, attributes.
                    assert parameters['bindlessBuffers']['type']['elementCount'] == 5
                    if name == 'vertexMain':
                        # Per-draw object-to-world transforms (DrawTransform, 144 bytes).
                        binding = parameters['drawTransforms']['binding']
                        assert (binding['space'], binding['index']) == (3, 2)
                        stride = parameters['drawTransforms']['type']['resultType']
                        assert stride['fields'][2]['name'] == 'handedness', stride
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
                if module == 'gbuffer' and name == 'fragmentWithPicking':
                    binding = parameters['pickingIds']['binding']
                    assert (binding['space'], binding['index']) == (3, 1)
                if module == 'lighting' and name == 'fragmentMain':
                    assert [parameters[p]['binding']['index'] for p in (
                        'gBufferNormals', 'gBufferMaterial', 'gBufferBaseColor',
                        'gBufferDepth', 'gBufferLayers', 'ambientOcclusion',
                        'shadowMap', 'gBufferEmission', 'frame', 'domeBackground',
                        'indirectDiffuse', 'directRadiance', 'worldProbe',
                        'shadowDepth', 'brdfLut')] == list(range(15))
                    # OpExecutionMode, DepthReplacing
                    assert any(opcode == 16 and args[1] == 12 for opcode, args in instructions)
                if module == 'lighting' and name == 'fragmentDirect':
                    # Shares the composite's layout but writes no depth.
                    assert parameters['shadowMap']['binding']['index'] == 6
                    assert parameters['shadowDepth']['binding']['index'] == 13
                    assert parameters['brdfLut']['binding']['index'] == 14
                    assert not any(opcode == 16 and args[1] == 12 for opcode, args in instructions)
                if module == 'display':
                    assert descriptor_bindings(parameters) == {'sceneColor': (0, 0)}
                    assert parameters['display']['type']['elementVarLayout']['binding']['size'] == 4
                if module == 'environment':
                    assert parameters['constants']['type']['elementVarLayout']['binding']['size'] == 16
                    used = {'equirectToCube': {'source': 0, 'outputCube': 2},
                            'prefilterGGX': {'environment': 1, 'outputCube': 2}}[name]
                    bindings = descriptor_bindings(parameters)
                    assert all(bindings[p] == (0, i) for p, i in used.items()), bindings
                    assert entry['threadGroupSize'] == [8, 8, 1]
                elif module == 'brdf_lut':
                    # BrdfLut.cpp: one storage image, 8x8 groups.
                    assert descriptor_bindings(parameters) == {'lut': (0, 0)}
                    assert entry['threadGroupSize'] == [8, 8, 1]
                elif 'threadGroupSize' in entry:
                    assert entry['threadGroupSize'] == ([256, 1, 1] if module.startswith('culling') else [16, 16, 1])
                if module == 'ssao':
                    assert parameters['pushConstant']['type']['elementVarLayout']['binding']['size'] == 80
                    assert {p: parameters[p]['binding']['index'] for p in (
                        'gBufferDepth', 'gBufferNormals', 'outputHorizon',
                        'frame', 'directRadiance', 'outputIndirect')} == {
                        'gBufferDepth': 0, 'gBufferNormals': 1, 'outputHorizon': 2,
                        'frame': 4, 'directRadiance': 5, 'outputIndirect': 6}
                if module == 'culling':
                    buffers = ('meshBboxDatas', 'inputIndirectDraws', 'outputIndirectDraws',
                               'outputDrawCount', 'viewData')
                    assert set(parameters) == {*buffers, 'cullData'}
                    for index, param in enumerate(buffers):
                        binding = parameters[param]['binding']
                        assert (binding.get('space', 0), binding['index']) == (index, 0)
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
        check_examples(compiler, examples, work)


if __name__ == '__main__':
    check(*sys.argv[1:])
