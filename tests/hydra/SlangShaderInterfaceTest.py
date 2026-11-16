"""Compile the complete engine bundle and verify the native Vulkan ABI."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def fields(parameter):
    return {f['name']: f for f in parameter['type']['elementType']['fields']}


def check(compiler, directory):
    entries = {
        'gbuffer': ('vertexMain', 'fragmentMain'),
        'shadowPass': ('vertexMain', 'fragmentMain'),
        'fullscreen': ('vertexMain', 'fragmentMain'),
        'lines': ('vertexMain', 'fragmentMain'),
        'lighting': ('fragmentMain',), 'selection': ('fragmentMain',),
        'ssao': ('main',), 'culling': ('main',),
        'cullingCompact': ('compactMain',), 'hierarchicaldepthgen': ('main',),
    }
    with tempfile.TemporaryDirectory(prefix='wolfi-slang-') as work:
        for module, names in entries.items():
            for name in names:
                reflection, binary = Path(work)/'reflection.json', Path(work)/'shader.spv'
                subprocess.run([
                    compiler, str(Path(directory)/(module+'.slang')), '-entry', name,
                    '-target', 'spirv', '-profile', 'spirv_1_3',
                    '-matrix-layout-row-major', '-fvk-use-entrypoint-name',
                    '-reflection-json', str(reflection), '-o', str(binary),
                ], check=True)
                data = json.loads(reflection.read_text())
                parameters = {p['name']: p for p in data['parameters']}
                entry = data['entryPoints'][0]
                assert entry['name'] == name
                if 'frame' in parameters:
                    frame = parameters['frame']
                    assert frame['binding']['index'] == (8 if module == 'lighting' else 4 if module == 'ssao' else 7)
                    assert frame['type']['elementVarLayout']['binding']['size'] == 768
                    assert {k: v['binding']['offset'] for k, v in fields(frame).items()} == {
                        'vp': 0, 'inverseVp': 64, 'shadowVp': 128,
                        'camera': 192, 'viewport': 208, 'settings': 224,
                        'view': 240, 'projection': 304, 'prevView': 368,
                        'lightingCamera': 432, 'light': 624,
                    }
                if 'draw' in parameters:
                    assert parameters['draw']['type']['elementVarLayout']['binding']['size'] == 96
                if module == 'gbuffer':
                    assert parameters['surface']['type']['elementVarLayout']['binding']['size'] == 928
                    if name == 'fragmentMain':
                        assert [f['binding']['index'] for f in entry['result']['type']['fields']] == list(range(8))
                    else:
                        assert [f['binding']['index'] for f in entry['parameters'][0]['type']['fields']] == [0, 1, 2, 8]
                if module == 'lighting':
                    assert [parameters[p]['binding']['index'] for p in (
                        'gBufferWorldNormal', 'gBufferSpecular', 'gBufferBaseColor',
                        'gBufferDepth', 'gBufferPosition', 'ambientOcclusion',
                        'shadowMap', 'emissive')] == list(range(8))
                if 'threadGroupSize' in entry:
                    assert entry['threadGroupSize'] == ([256, 1, 1] if module.startswith('culling') else [16, 16, 1])
                if module == 'ssao':
                    assert parameters['pushConstant']['type']['elementVarLayout']['binding']['size'] == 80
                if module == 'hierarchicaldepthgen':
                    # Tail alignment rounds the block to 24; the last scalar ends
                    # at byte 20, matching the Vulkan push-constant range.
                    assert {k: v['binding']['offset'] for k, v in fields(parameters['mip']).items()} == {
                        'currMipDimensions': 0, 'prevMipDimensions': 8, 'mipLevelIndex': 16}
                # OpCapability DrawParameters = 4427. No engine entry point may
                # silently acquire a feature that borrowed host devices lack.
                words = struct.unpack('<'+'I'*(binary.stat().st_size//4), binary.read_bytes())
                i = 5
                while i < len(words):
                    count, opcode = words[i] >> 16, words[i] & 0xffff
                    assert count > 0
                    assert not (opcode == 17 and words[i+1] == 4427), (module, name)
                    i += count
                print('PASS:', module, name)


if __name__ == '__main__':
    check(*sys.argv[1:])
